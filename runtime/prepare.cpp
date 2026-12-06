// --prepare: RecompLauncher's setup step (recomplauncher.json "prepare").
//
// Runs once after the player picks their disc image, with no window, and
// again after every update or a new pick. It checks the image the way the
// game will read it (the .cue, every track file it lists, the boot executable
// this build was recompiled from), reads the whole image once to catch a
// short or unreadable dump and to compare it with the known good one, and
// sets up the data folder (saves/, screenshots/, cache/). It finishes by
// writing cache/prepared.txt (the manifest's "done" file).
//
// What it prints is for the launcher: "progress <0-1> <text>" lines as it
// goes, and on a bad pick "wrong-input game <reason>" as the last line, with
// exit code 2 (can't read it) or 3 (not Gran Turismo (USA) Rev 1), the codes
// the game itself uses. Its own log goes to prepare.log, not gtrecomp.log.
#include "rt.h"
#include <cctype>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#include "gtversion.h"

namespace {

namespace fs = std::filesystem;

// The Redump dump of Gran Turismo (USA) (Rev 1), SCUS-94194: one MODE2 track.
constexpr uint64_t kGoodSize = 693668304ull;
constexpr uint32_t kGoodCrc = 0x2b3845aau;

void say(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 2) n = (int)sizeof buf - 2;
    buf[n++] = '\n';
#ifdef _WIN32
    // a GUI program: write to the handle the launcher gave us (or the console it was run from)
    static HANDLE out = [] {
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!h || h == INVALID_HANDLE_VALUE) {
            if (AttachConsole(ATTACH_PARENT_PROCESS)) h = GetStdHandle(STD_OUTPUT_HANDLE);
        }
        return h;
    }();
    DWORD w = 0;
    if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, buf, (DWORD)n, &w, nullptr);
#else
    fwrite(buf, 1, (size_t)n, stdout);
    fflush(stdout);
#endif
    buf[n - 1] = 0;
    rt_log(0, "%s", buf);
}

uint32_t crc32_update(uint32_t crc, const uint8_t* p, size_t n) {
    static uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// The track files a .cue lists, in order (paths beside the .cue).
bool cue_files(const fs::path& cue, std::vector<fs::path>& out, std::string& why) {
    std::ifstream in(cue);
    if (!in) { why = "That .cue file can't be opened."; return false; }
    std::string line;
    while (std::getline(in, line)) {
        std::string kw;
        std::istringstream(line) >> kw;
        for (char& c : kw) c = (char)toupper((unsigned char)c);
        if (kw != "FILE") continue;
        size_t q1 = line.find('"'), q2 = line.rfind('"');
        if (q1 == std::string::npos || q2 <= q1) { why = "That .cue file names a track without quotes, which this game can't read."; return false; }
        out.push_back(cue.parent_path() / line.substr(q1 + 1, q2 - q1 - 1));
    }
    if (out.empty()) { why = "That .cue file lists no tracks. Pick the .cue that came with your Gran Turismo (USA) dump."; return false; }
    return true;
}

[[noreturn]] void wrong(int code, const std::string& why) {
    say("%s", why.c_str());
    say("wrong-input game %s", why.c_str());
    exit(code);
}

std::string file_stamp(const fs::path& p) {
    std::error_code ec;
    auto t = fs::last_write_time(p, ec).time_since_epoch().count();
    return std::to_string(fs::file_size(p, ec)) + "@" + std::to_string((long long)t);
}

}  // namespace

int run_prepare(const std::string& disc) {
    std::error_code ec;
    rt_log_to("prepare.log");
    say("progress 0.01 Checking your disc image");
    if (disc.empty()) wrong(2, "No disc image was given. Pick your Gran Turismo (USA) .cue or .chd file.");
    fs::path cue(disc);
    std::string ext = cue.extension().string();
    for (char& c : ext) c = (char)tolower((unsigned char)c);
    if (!fs::is_regular_file(cue, ec)) wrong(2, "The disc image isn't there any more. Pick your Gran Turismo (USA) .cue or .chd file again.");
    const bool chd = disc_is_chd(cue.string());
    if (ext == ".chd" && !chd) wrong(2, "That .chd file isn't a CHD disc image (it may be damaged). Make it again with chdman createcd.");
    if (ext != ".cue" && !chd)
        wrong(2, "That's a " + (ext.empty() ? std::string("file without an extension") : ext + " file") +
                     ". Pick the disc image's .cue file (with its .bin beside it) or its .chd file.");
    std::vector<fs::path> tracks;
    std::string why;
    if (chd) tracks.push_back(cue);
    else if (!cue_files(cue, tracks, why)) wrong(2, why);
    uint64_t total = 0;
    for (const fs::path& t : tracks) {
        if (!fs::is_regular_file(t, ec))
            wrong(2, "The .cue lists " + t.filename().string() + ", which isn't beside it. Keep every .bin of the dump in the .cue's folder.");
        total += fs::file_size(t, ec);
    }

    // The marker from the last run: the same image and the same build need nothing more.
    const fs::path marker = fs::path("cache") / "prepared.txt";
    std::string want = std::string("build ") + GT_VERSION + "\ndisc " + fs::absolute(cue, ec).string() + "\n";
    for (const fs::path& t : tracks) want += "track " + t.filename().string() + " " + file_stamp(t) + "\n";
    {
        std::ifstream in(marker);
        std::stringstream had;
        had << in.rdbuf();
        if (in && had.str().compare(0, want.size(), want) == 0) {
            say("progress 1 Already built");
            return 0;
        }
    }
    fs::remove(marker, ec);   // written again only once this run has finished

    // the game's own check: the boot executable this build was recompiled from
    if (!g_disc.open(cue.string()))
        wrong(2, chd ? "That .chd can't be read as a CD image. Make it again with chdman createcd from your .cue."
                     : "That disc image can't be read. Pick your Gran Turismo (USA) .cue file again.");
    uint32_t entry = 0, gp = 0, size = 0;
    const char* mod = nullptr;
    if (const char* bad = load_boot_exe(entry, gp, size, mod)) {
        rt_log(0, "boot executable: %s", bad);
        wrong(3, "That disc image isn't Gran Turismo (USA), SCUS-94194, the only release this recompilation runs. "
                 "Pick that disc's .cue or .chd file.");
    }
    say("progress 0.05 Gran Turismo (USA), SCUS-94194");

    // Every byte once: a short or unreadable dump shows up here, not in a race.
    uint32_t crc = 0;
    uint64_t done = 0;
    std::vector<uint8_t> buf(4u << 20);
    int last_pct = -1;
    if (chd) {
        // A CHD is compressed: CRC the decoded 2352-byte sectors of every track,
        // which is the .bin's CRC when the CHD was made from the Redump dump.
        total = (uint64_t)g_disc.lead_out() * 2352;
        uint8_t sec[2352];
        for (uint32_t lba = 0; lba < g_disc.lead_out(); lba++) {
            if (!g_disc.read_sector(lba, sec))
                wrong(2, "The .chd couldn't be read to the end (sector " + std::to_string(lba) +
                             "). It may be damaged: make it again with chdman createcd.");
            crc = crc32_update(crc, sec, sizeof sec);
            done += sizeof sec;
            int pct = (int)(done * 100 / (total ? total : 1));
            if (pct / 5 != last_pct / 5) {
                last_pct = pct;
                say("progress %.2f Reading your disc image (%d%%)", 0.05 + 0.85 * done / (double)(total ? total : 1), pct);
            }
        }
    }
    for (const fs::path& t : tracks) {
        if (chd) break;
        FILE* f = _wfopen(t.wstring().c_str(), L"rb");
        if (!f) wrong(2, t.filename().string() + " can't be opened. Check it isn't in use, then pick the .cue again.");
        for (;;) {
            size_t n = fread(buf.data(), 1, buf.size(), f);
            if (n == 0) break;
            crc = crc32_update(crc, buf.data(), n);
            done += n;
            int pct = (int)(done * 100 / (total ? total : 1));
            if (pct / 5 != last_pct / 5) {
                last_pct = pct;
                say("progress %.2f Reading your disc image (%d%%)", 0.05 + 0.85 * done / (double)(total ? total : 1), pct);
            }
        }
        bool err = ferror(f) != 0;
        fclose(f);
        if (err) wrong(2, t.filename().string() + " couldn't be read to the end. The dump may be damaged: make it again from your disc.");
    }
    if (total % 2352 != 0)
        wrong(2, "The disc image's size isn't a whole number of 2352-byte sectors, so it isn't a raw .bin dump. Make a .cue / .bin dump of your disc.");
    bool redump = g_disc.track_count() == 1 && total == kGoodSize && crc == kGoodCrc;
    if (redump) {
        say("progress 0.92 Matches the verified Redump dump");
    } else {
        // the boot check passed, so it is the right game: a different dump still plays
        say("progress 0.92 Not the Redump dump (CRC32 %08x, %llu bytes); it should still play", crc, (unsigned long long)total);
    }

    say("progress 0.95 Setting up the data folder");
    for (const char* d : {"saves", "screenshots", "cache"}) {
        fs::create_directories(d, ec);
        if (ec) {
            say("The data folder can't be written (%s: %s).", d, ec.message().c_str());
            say("Check the game's folder isn't read-only, then press Set Up again.");
            return 1;
        }
    }
    {
        std::ofstream out(marker, std::ios::trunc);
        out << want << "crc32 " << std::hex << crc << std::dec << (redump ? " redump" : "") << "\n";
        if (!out) {
            say("cache/prepared.txt can't be written. Check the game's folder isn't read-only, then press Set Up again.");
            return 1;
        }
    }
    say("progress 1 Ready to play");
    return 0;
}
