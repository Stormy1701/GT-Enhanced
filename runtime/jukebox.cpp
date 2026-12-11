// The Jukebox: race and licence music from the European and Japanese discs,
// or a playlist across every installed disc.
//
// GT streams its music as XA-ADPCM from MUSIC.DAT: four songs interleaved
// sector by sector (XA file 1, channels 0-3, 1x speed, stereo 37.8 kHz).
// SYSTEM.DAT holds the music table, {start sector in MUSIC.DAT, length in
// sectors} per entry, channel = entry & 3; entries 0-9 are the songs (some
// repeated on another channel), 10 on jingles and menu tunes. The three
// releases have the same layout and different songs: USA 7, Europe 10,
// Japan 10.
//
// GTMAIN plays an entry with 0x80070034 (entry, volume): it reads the entry
// from the table (pointer at 0x800C0C58, MUSIC.DAT's LBA at 0x800994E8),
// streams from there and loops at the end by watching GetlocL. For a song
// entry the hook points the entry, for the call only, at a region past the
// end of the disc (LBA 300000 on, inside the 99-minute MSF range). The CD
// drive (cdrom.cpp) reads that region from here: every fourth sector is the
// playlist's next sector, from whichever disc it is on, its header and
// subheader rewritten so the game sees its own channel at the position it
// asked for; the other three are the same sector on other channels. The
// playlist runs on from song to song and the game's loop at the region's end
// (about 33 minutes) starts it again.
#include "rt.h"
#include "jukebox.h"
#include "gameplay.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <random>

std::string config_str(const char* key, const char* def);
bool iso_read_file_on(Disc& d, const std::string& name, std::vector<uint8_t>& out);
bool iso_find_on(Disc& d, const std::string& name, uint32_t* lba, uint32_t* size);

namespace {

constexpr uint32_t VBASE = 300000;    // the jukebox's region: past every GT disc's end
constexpr uint32_t VLEN = 148000;     // sectors (a multiple of 4); VBASE + VLEN + 150 < 99:59:74
constexpr uint32_t MAIN_TABLE_PTR = 0x800C0C58, MAIN_MUSIC_LBA = 0x800994E8;
constexpr int SONG_ENTRIES = 10;

struct Song { uint32_t lba = 0, own = 0; };   // absolute start on its disc, sectors of its own channel
struct MusicDisc {
    std::unique_ptr<Disc> disc;               // the extra discs (USA: g_disc)
    std::string status = "Not Added";
    std::vector<Song> songs;
    bool ok = false;
    Disc* d() { return disc ? disc.get() : &g_disc; }
};
MusicDisc g_md[MR_COUNT];
std::vector<JukeboxSong> g_list;

const char* const kNames[MR_COUNT] = {"USA", "Europe", "Japan"};
const char* const kKeys[MR_COUNT] = {"us", "eu", "jp"};

// The boot executable SYSTEM.CNF names: SCUS / SLUS USA, SCES / SLES Europe, SCPS / SLPS Japan.
int boot_region(Disc& d) {
    std::vector<uint8_t> cnf;
    if (!iso_read_file_on(d, "SYSTEM.CNF", cnf)) return -1;
    std::string s(cnf.begin(), cnf.end());
    size_t b = s.find("BOOT");
    if (b == std::string::npos) return -1;
    size_t p = s.find_first_of("\\:", b);
    while (p != std::string::npos && p + 1 < s.size() && (s[p + 1] == '\\' || s[p + 1] == ':')) p++;
    if (p == std::string::npos) return -1;
    std::string exe = s.substr(p + 1, 4);
    for (char& ch : exe) ch = (char)toupper((unsigned char)ch);
    if (exe == "SCUS" || exe == "SLUS") return MR_USA;
    if (exe == "SCES" || exe == "SLES") return MR_EUROPE;
    if (exe == "SCPS" || exe == "SLPS" || exe == "SCPM") return MR_JAPAN;
    return -1;
}

// The song entries of a disc's music table, repeats left out.
bool read_songs(Disc& d, std::vector<Song>& out) {
    out.clear();
    uint32_t mlba = 0, msize = 0;
    if (!iso_find_on(d, "MUSIC.DAT", &mlba, &msize)) return false;
    std::vector<uint8_t> sys;
    if (!iso_read_file_on(d, "SYSTEM.DAT", sys)) return false;
    const char tag[] = "GTENV";
    if (std::search(sys.begin(), sys.end(), tag, tag + 5) == sys.end()) return false;
    const uint32_t total = msize / 2048;
    for (size_t off = 0; off + 8 * SONG_ENTRIES <= sys.size(); off += 4) {
        uint32_t e[2 * SONG_ENTRIES];
        memcpy(e, &sys[off], sizeof e);
        bool ok = true;
        for (int i = 0; i < SONG_ENTRIES && ok; i++) {
            uint32_t s = e[2 * i], l = e[2 * i + 1];
            ok = (i >= 4 || s == (uint32_t)i) && s % 4 == (uint32_t)i % 4 && l >= 4000 && l % 4 == 0 && s + l <= total;
        }
        if (!ok) continue;
        // a song on two channels (the USA disc has three) is played once
        auto first_sectors = [&](uint32_t lba, uint8_t* buf) {
            uint8_t raw[2352];
            for (int k = 0; k < 2; k++) {
                if (!d.read_sector(lba + 400u * k, raw)) return false;
                memcpy(buf + 2304 * k, raw + 24, 2304);
            }
            return true;
        };
        std::vector<std::vector<uint8_t>> heads;
        std::vector<uint32_t> lens;
        for (int i = 0; i < SONG_ENTRIES; i++) {
            Song s{mlba + e[2 * i], e[2 * i + 1] / 4};
            std::vector<uint8_t> h(2304 * 2);
            if (!first_sectors(s.lba, h.data())) return false;
            bool dup = false;
            for (size_t j = 0; j < heads.size() && !dup; j++) dup = lens[j] == s.own && heads[j] == h;
            if (dup) continue;
            heads.push_back(std::move(h));
            lens.push_back(s.own);
            out.push_back(s);
        }
        return !out.empty();
    }
    return false;
}

void rebuild_list() {
    g_list.clear();
    for (int r = 0; r < MR_COUNT; r++) {
        if (!g_md[r].ok) continue;
        for (size_t i = 0; i < g_md[r].songs.size(); i++) {
            int n = (int)i + 1;
            g_list.push_back({r, n, kKeys[r] + std::to_string(n), std::string(kNames[r]) + " Track " + std::to_string(n)});
        }
    }
}

// ---- the stream the game is reading ----------------------------------------
struct Item { int region, song; };
struct Stream {
    bool on = false;
    std::vector<Item> seq;
    std::vector<uint32_t> cum;    // own sectors before each item
    uint32_t total = 0;
    uint32_t origin = VBASE;      // the disc LBA the game starts reading at
    int chan = 0;                 // the game's XA channel
    int shown = -1;               // the item last announced
} g_st;
uint32_t g_next[8];               // in order: the next race starts here (per mode)
Item g_last_first{-1, -1};

uint8_t bcd(uint32_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> o;
    size_t p = 0;
    while (p <= s.size()) {
        size_t e = s.find(',', p);
        std::string a = s.substr(p, e == std::string::npos ? std::string::npos : e - p);
        a.erase(0, a.find_first_not_of(" \t"));
        a.erase(a.find_last_not_of(" \t") + 1);
        if (!a.empty()) o.push_back(a);
        if (e == std::string::npos) break;
        p = e + 1;
    }
    return o;
}

// The songs for a race in this mode, or false for the game's own music.
bool start_stream(int chan) {
    std::string mode = config_str("jukebox.mode", "original");
    int mi = -1;
    std::vector<Item> pool;
    for (int r = 0; r < MR_COUNT; r++)
        if (mode == kKeys[r]) {
            mi = r;
            if (g_md[r].ok)
                for (int i = 0; i < (int)g_md[r].songs.size(); i++) pool.push_back({r, i});
        }
    if (mode == "all") {
        mi = 3;
        for (int r = 0; r < MR_COUNT; r++)
            if (g_md[r].ok)
                for (int i = 0; i < (int)g_md[r].songs.size(); i++) pool.push_back({r, i});
    } else if (mode == "playlist") {
        mi = 4;
        for (const std::string& id : split(config_str("jukebox.playlist", "")))
            for (const JukeboxSong& s : g_list)
                if (s.id == id) pool.push_back({s.region, s.number - 1});
    }
    if (mi < 0 || pool.empty()) return false;
    if (config_str("jukebox.order", "shuffle") == "inorder") {
        uint32_t at = g_next[mi] % pool.size();
        std::rotate(pool.begin(), pool.begin() + at, pool.end());
        g_next[mi] = at + 1;
    } else {
        static std::mt19937 rng((uint32_t)std::chrono::steady_clock::now().time_since_epoch().count());
        std::shuffle(pool.begin(), pool.end(), rng);
        if (pool.size() > 1 && pool[0].region == g_last_first.region && pool[0].song == g_last_first.song)
            std::swap(pool[0], pool[1]);
    }
    g_last_first = pool[0];
    g_st = Stream{};
    g_st.seq = pool;
    for (const Item& it : pool) {
        g_st.cum.push_back(g_st.total);
        g_st.total += g_md[it.region].songs[(size_t)it.song].own;
    }
    g_st.chan = chan;
    g_st.on = true;
    return true;
}

}  // namespace

const char* music_region_name(int r) { return r >= 0 && r < MR_COUNT ? kNames[r] : ""; }
const char* music_region_key(int r) { return r >= 0 && r < MR_COUNT ? kKeys[r] : ""; }
const char* music_disc_key(int r) { return r == MR_EUROPE ? "disc_eu" : r == MR_JAPAN ? "disc_jp" : "disc"; }

int music_disc_region(const std::string& path, std::string* why) {
    auto fail = [&](const char* w) { if (why) *why = w; return -1; };
    Disc d;
    if (path.empty() || !d.open(path)) return fail("The disc image can't be read.");
    int r = boot_region(d);
    std::vector<Song> songs;
    if (r < 0 || !read_songs(d, songs)) return fail("This is not a Gran Turismo disc.");
    return r;
}

void jukebox_load_discs() {
    g_st = Stream{};
    jukebox_preview_stop();
    for (int r = 0; r < MR_COUNT; r++) {
        MusicDisc& m = g_md[r];
        m.disc.reset();
        m.songs.clear();
        m.ok = false;
        if (r == MR_USA) {
            m.ok = read_songs(g_disc, m.songs);
            m.status = m.ok ? "Your Game Disc" : "No Music Table";
            continue;
        }
        std::string path = config_str((std::string("game.") + music_disc_key(r)).c_str(), "");
        if (path.size() >= 2 && path.front() == '"' && path.back() == '"') path = path.substr(1, path.size() - 2);
        if (path.empty()) { m.status = "Not Added"; continue; }
        m.disc = std::make_unique<Disc>();
        if (!m.disc->open(path)) { m.status = "Can't Be Read"; m.disc.reset(); continue; }
        if (boot_region(*m.disc) != r) { m.status = "Wrong Disc"; m.disc.reset(); continue; }
        m.ok = read_songs(*m.disc, m.songs);
        m.status = m.ok ? "Added" : "Can't Be Read";
        if (!m.ok) m.disc.reset();
    }
    rebuild_list();
    rt_log(0, "jukebox: USA %d songs, Europe %d (%s), Japan %d (%s)", (int)g_md[0].songs.size(), (int)g_md[1].songs.size(),
           g_md[1].status.c_str(), (int)g_md[2].songs.size(), g_md[2].status.c_str());
}

bool jukebox_region_installed(int r) { return r >= 0 && r < MR_COUNT && g_md[r].ok; }
std::string jukebox_disc_status(int r) { return r >= 0 && r < MR_COUNT ? g_md[r].status : std::string(); }
const std::vector<JukeboxSong>& jukebox_songs() { return g_list; }

bool jukebox_read(uint32_t lba, uint8_t* raw) {
    if (lba + 200 < VBASE) return false;
    int64_t k = (int64_t)lba - (int64_t)g_st.origin;
    int slot = (int)(((k % 4) + 4) % 4);
    bool got = false;
    if (g_st.on && g_st.total && k >= 0) {
        uint32_t g = (uint32_t)(k / 4) % g_st.total;
        size_t i = (size_t)(std::upper_bound(g_st.cum.begin(), g_st.cum.end(), g) - g_st.cum.begin()) - 1;
        const Item& it = g_st.seq[i];
        MusicDisc& m = g_md[it.region];
        const Song& s = m.songs[(size_t)it.song];
        got = m.ok && m.d()->read_sector(s.lba + 4 * (g - g_st.cum[i]), raw);
        if (slot == 0 && g % 200 == 0)
            LOG(LOG_CD, "jukebox read lba=%u -> %s song %d sector %u got=%d", lba, kNames[it.region], it.song + 1, s.lba + 4 * (g - g_st.cum[i]), got);
        if (got && slot == 0 && (int)i != g_st.shown) {   // a new song: its name, as the game's own tracks show none
            g_st.shown = (int)i;
            gameplay_notify(std::string("Now playing: ") + kNames[it.region] + " Track " + std::to_string(it.song + 1));
        }
    }
    if (!got) {   // silence
        memset(raw, 0, 2352);
        raw[19] = 1;
    }
    raw[0] = raw[11] = 0;
    memset(raw + 1, 0xFF, 10);
    uint32_t a = lba + 150;
    raw[12] = bcd(a / 4500), raw[13] = bcd(a / 75 % 60), raw[14] = bcd(a % 75), raw[15] = 2;
    raw[16] = 1;                                       // file 1, the game's
    raw[17] = (uint8_t)((g_st.chan + slot) & 3);       // its channel on every fourth sector
    raw[18] = (uint8_t)((raw[18] & 0x7E) | 0x24);      // form 2 audio, no end-of-record marks
    memcpy(raw + 20, raw + 16, 4);
    return true;
}

// ---- preview: a song decoded here and mixed into the output ------------------
namespace {
struct Preview {
    std::string id;
    int region = -1, song = -1;
    uint32_t next = 0;                       // its next own sector
    int32_t old[2] = {0, 0}, older[2] = {0, 0};
    double phase = 0;
    int16_t last[2] = {0, 0};
    std::vector<int16_t> pcm;                // 44.1 kHz stereo, waiting
    size_t pos = 0;
} g_pv;
const int K0[4] = {0, 60, 115, 98}, K1[4] = {0, 0, -52, -55};

// One XA sector (stereo or mono, 37.8 / 18.9 kHz) into g_pv.pcm at 44.1 kHz.
void preview_decode(const uint8_t* raw) {
    uint8_t ci = raw[19];
    bool stereo = ci & 1, half = ci & 4, eight = ci & 0x10;
    static std::vector<int16_t> l, r;
    l.clear(), r.clear();
    for (int g = 0; g < 18; g++) {
        const uint8_t* base = raw + 24 + g * 128;
        int blocks = eight ? 4 : 8;
        for (int blk = 0; blk < blocks; blk++) {
            uint8_t sf = base[4 + blk];
            int range = sf & 0x0F, filt = (sf >> 4) & 3;
            if (range > 12) range = 9;
            int ch = stereo ? (blk & 1) : 0;
            auto& dst = (stereo && (blk & 1)) ? r : l;
            for (int i = 0; i < 28; i++) {
                int32_t smp;
                if (eight) smp = (int16_t)(base[16 + i * 4 + blk] << 8) >> range;
                else {
                    uint8_t b = base[16 + i * 4 + blk / 2];
                    int nib = (blk & 1) ? (b >> 4) : (b & 15);
                    smp = (int16_t)(nib << 12) >> range;
                }
                smp += (g_pv.old[ch] * K0[filt] + g_pv.older[ch] * K1[filt] + 32) >> 6;
                smp = std::clamp(smp, -32768, 32767);
                g_pv.older[ch] = g_pv.old[ch];
                g_pv.old[ch] = smp;
                dst.push_back((int16_t)smp);
            }
        }
    }
    if (!stereo) r = l;
    double step = (half ? 18900.0 : 37800.0) / 44100.0;
    size_t n = std::min(l.size(), r.size());
    for (; g_pv.phase < (double)n; g_pv.phase += step) {
        size_t i = (size_t)g_pv.phase;
        double f = g_pv.phase - (double)i;
        int16_t l0 = i == 0 ? g_pv.last[0] : l[i - 1], r0 = i == 0 ? g_pv.last[1] : r[i - 1];
        g_pv.pcm.push_back((int16_t)(l0 + (l[i] - l0) * f));
        g_pv.pcm.push_back((int16_t)(r0 + (r[i] - r0) * f));
    }
    g_pv.phase -= (double)n;
    if (n) g_pv.last[0] = l[n - 1], g_pv.last[1] = r[n - 1];
}
}  // namespace

void jukebox_preview_stop() { g_pv = Preview{}; }
static bool g_hold;
void jukebox_hold_game_music(bool hold) {
    if (hold != g_hold) rt_log(0, "jukebox: menu music %s", hold ? "paused" : "resumed");
    g_hold = hold;
}
bool jukebox_game_music_held() { return g_hold; }
std::string jukebox_previewing() { return g_pv.id; }

void jukebox_preview(const std::string& id) {
    bool same = g_pv.id == id;
    jukebox_preview_stop();
    if (same) return;
    for (const JukeboxSong& s : g_list)
        if (s.id == id) g_pv.id = id, g_pv.region = s.region, g_pv.song = s.number - 1;
}

void jukebox_preview_mix(int16_t* out, int frames) {
    if (g_pv.id.empty()) return;
    MusicDisc& m = g_md[g_pv.region];
    if (!m.ok || g_pv.song >= (int)m.songs.size()) { jukebox_preview_stop(); return; }
    const Song& s = m.songs[(size_t)g_pv.song];
    while (g_pv.pcm.size() - g_pv.pos < (size_t)frames * 2) {
        if (g_pv.next >= s.own) break;   // the end: what is left plays out
        uint8_t raw[2352];
        if (!m.d()->read_sector(s.lba + 4 * g_pv.next++, raw)) break;
        if (g_pv.pos) g_pv.pcm.erase(g_pv.pcm.begin(), g_pv.pcm.begin() + (long)g_pv.pos), g_pv.pos = 0;
        preview_decode(raw);
    }
    for (int i = 0; i < frames * 2 && g_pv.pos < g_pv.pcm.size(); i++)
        out[i] = (int16_t)std::clamp(out[i] + g_pv.pcm[g_pv.pos++] * 4 / 5, -32768, 32767);
    if (g_pv.pos >= g_pv.pcm.size() && g_pv.next >= s.own) jukebox_preview_stop();
}

// 0x80070034 (entry, volume), GTMAIN: start a music table entry streaming.
extern "C" void hook_xa_play(CPU* c, RecompFunc orig) {
    uint32_t entry = c->r[4];
    uint32_t tab = mem_r32(MAIN_TABLE_PTR), base = mem_r32(MAIN_MUSIC_LBA);
    bool table = tab >= 0x80010000u && tab < 0x80200000u && base > 0 && base < VBASE;
    if (entry < (uint32_t)SONG_ENTRIES && table && start_stream((int)(entry & 3))) {
        // the stream starts where the game will seek: its MUSIC.DAT LBA (as it
        // keeps it) plus the entry's start, which we make VBASE - that LBA
        uint32_t e = tab + entry * 8, s0 = mem_r32(e), l0 = mem_r32(e + 4);
        g_st.origin = VBASE;
        mem_w32(e, VBASE - base);
        mem_w32(e + 4, VLEN);
        rt_log(LOG_CD, "jukebox: entry %u -> %d songs, channel %d", entry, (int)g_st.seq.size(), g_st.chan);
        orig(c);
        mem_w32(e, s0);
        mem_w32(e + 4, l0);
        return;
    }
    if (entry < (uint32_t)SONG_ENTRIES) g_st.on = false;
    orig(c);
}
