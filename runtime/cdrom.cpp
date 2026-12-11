// CD-ROM controller (register level), CD-DA playback position and data FIFO.
#include "rt.h"
#include "jukebox.h"
#include <algorithm>
#include <deque>

namespace {

constexpr uint64_t ACK_DELAY = 25000;
constexpr uint64_t SECOND_DELAY = 120000;

struct Response { uint8_t irq; std::vector<uint8_t> bytes; uint64_t delay; std::vector<uint8_t> data; };

uint8_t index_reg;
uint8_t ienable = 0x1F, iflag;
std::deque<uint8_t> params;
std::deque<uint8_t> resp;
std::deque<Response> pending;     // queued interrupts awaiting delivery
bool busy;

uint8_t mode;
uint8_t stat = 0x02;              // motor on
uint32_t setloc_lba, cur_lba;
bool setloc_pending;
bool reading, playing, seeking, muted;
uint8_t filter_file, filter_chan;

uint8_t sector[2352];
uint8_t last_header[8];
bool sector_ready;
std::vector<uint8_t> fifo;
size_t fifo_pos;

int report_count;
std::deque<int16_t> cdda;          // interleaved stereo samples awaiting the SPU
uint8_t atv_pending[4] = {0x80, 0, 0x80, 0}, atv[4] = {0x80, 0, 0x80, 0};   // L>L, L>R, R>R, R>L

// ---- XA-ADPCM (CD-ROM XA audio sectors, decoded into the CD audio stream) ----
struct XaState {
    int32_t old[2] = {0, 0}, older[2] = {0, 0};
    double phase = 0;
    int16_t last[2] = {0, 0};
} xa;
const int XA_K0[4] = {0, 60, 115, 98}, XA_K1[4] = {0, 0, -52, -55};

void xa_decode(const uint8_t* raw) {
    uint8_t ci = raw[19];
    bool stereo = ci & 1, half = ci & 4, eight = ci & 0x10;
    static std::vector<int16_t> l, r;
    l.clear(); r.clear();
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
                int32_t s;
                if (eight) s = (int16_t)(base[16 + i * 4 + blk] << 8) >> range;
                else {
                    uint8_t b = base[16 + i * 4 + blk / 2];
                    int nib = (blk & 1) ? (b >> 4) : (b & 15);
                    s = (int16_t)(nib << 12) >> range;
                }
                s += (xa.old[ch] * XA_K0[filt] + xa.older[ch] * XA_K1[filt] + 32) >> 6;
                s = std::clamp(s, -32768, 32767);
                xa.older[ch] = xa.old[ch];
                xa.old[ch] = s;
                dst.push_back((int16_t)s);
            }
        }
    }
    if (!stereo) r = l;
    double step = (half ? 18900.0 : 37800.0) / 44100.0;
    size_t n = std::min(l.size(), r.size());
    // Linear resample to 44.1 kHz, carrying the fractional phase across sectors.
    for (; xa.phase < (double)n; xa.phase += step) {
        size_t i = (size_t)xa.phase;
        double f = xa.phase - (double)i;
        int16_t l0 = i == 0 ? xa.last[0] : l[i - 1], r0 = i == 0 ? xa.last[1] : r[i - 1];
        cdda.push_back(muted ? 0 : (int16_t)(l0 + (l[i] - l0) * f));
        cdda.push_back(muted ? 0 : (int16_t)(r0 + (r[i] - r0) * f));
    }
    xa.phase -= (double)n;
    if (n) { xa.last[0] = l[n - 1]; xa.last[1] = r[n - 1]; }
    while (cdda.size() > 44100 * 2) cdda.pop_front();   // bound latency
}

// A data-track sector: the disc's, or past its end the jukebox's (jukebox.cpp).
bool read_sector(uint32_t lba, uint8_t* raw) { return jukebox_read(lba, raw) || g_disc.read_sector(lba, raw); }

uint8_t bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
int unbcd(uint8_t b) { return (b >> 4) * 10 + (b & 0xF); }

uint64_t sector_period() { return (mode & 0x80) ? CPU_HZ / 150 : CPU_HZ / 75; }

void queue(uint8_t irq, std::vector<uint8_t> bytes, uint64_t delay) {
    pending.push_back({irq, std::move(bytes), delay});
    if (pending.size() == 1 && iflag == 0) sched_in(EV_CDROM, delay);
}

void deliver_next() {
    if (pending.empty() || iflag != 0) return;
    Response r = pending.front();
    pending.pop_front();
    resp.assign(r.bytes.begin(), r.bytes.end());
    iflag = r.irq;
    if (r.irq == 1 && r.data.size() == 2352) {
        LOG(LOG_CD, "cd deliver int1 lba-frame=%u chunk=%u", r.data[24 + 8], r.data[24 + 4]);
        // Each data-ready interrupt carries the sector it announced.
        // Becomes the drive's current sector; a FIFO the CPU is still reading
        // is left alone and is reloaded on the next data request.
        memcpy(sector, r.data.data(), 2352);
        sector_ready = true;
    }
    busy = false;
    LOG(LOG_CD, "cd int%d resp[%d]=%02x", r.irq, (int)r.bytes.size(), r.bytes.empty() ? 0 : r.bytes[0]);
    if (iflag & ienable) irq_raise(IRQ_CDROM);
}

uint8_t get_stat() {
    uint8_t s = 0x02;
    if (reading) s |= 0x20;
    if (seeking) s |= 0x40;
    if (playing) s |= 0x80;
    return s;
}

// A seek homes in on the target by reading the headers ahead of it, so once
// it lands, GetlocL reports the sector just before the target rather than
// wherever the previous read ended. GT loops its XA music by polling
// GetlocL and restarting the stream when the position passes the track's
// end; a stale position past that end restarted it every frame.
void seek_header() {
    uint8_t raw[2352];
    if (cur_lba > 0 && read_sector(cur_lba - 1, raw)) memcpy(last_header, raw + 12, 8);
}

void start_reading() {
    if (setloc_pending) { cur_lba = setloc_lba; setloc_pending = false; }
    reading = true;
    playing = false;
    sector_ready = false;
    seek_header();
    xa = XaState{};
    sched_in(EV_CDROM_READ, sector_period() * 2);   // includes seek time
}

void start_playing(int track) {
    cdda.clear();
    if (track > 0) cur_lba = g_disc.track_start(track);
    else if (setloc_pending) cur_lba = setloc_lba;
    setloc_pending = false;
    playing = true;
    reading = false;
    report_count = 0;
    sched_in(EV_CDROM_READ, sector_period());
}

void command(uint8_t cmd) {
    std::vector<uint8_t> p(params.begin(), params.end());
    params.clear();
    busy = true;
    LOG(LOG_CD, "cd cmd %02x params=%d [%02x %02x %02x]", cmd, (int)p.size(),
        p.size() > 0 ? p[0] : 0, p.size() > 1 ? p[1] : 0, p.size() > 2 ? p[2] : 0);
    auto ok = [&](uint64_t d = ACK_DELAY) { queue(3, {get_stat()}, d); };
    switch (cmd) {
    case 0x01: ok(); break;                                            // Getstat
    case 0x02:                                                         // Setloc
        if (p.size() >= 3) {
            setloc_lba = (uint32_t)((unbcd(p[0]) * 60 + unbcd(p[1])) * 75 + unbcd(p[2]));
            setloc_lba = setloc_lba >= 150 ? setloc_lba - 150 : 0;
            setloc_pending = true;
        }
        ok();
        break;
    case 0x03: {                                                       // Play
        int trk = p.empty() ? 0 : unbcd(p[0]);
        start_playing(trk);
        ok();
        break;
    }
    case 0x04: case 0x05: ok(); break;                                 // Forward/Backward
    case 0x06: case 0x1B: start_reading(); ok(); break;                // ReadN/ReadS
    case 0x07: ok(); queue(2, {get_stat()}, SECOND_DELAY); break;     // MotorOn
    case 0x08:                                                         // Stop
        reading = playing = false; sched_cancel(EV_CDROM_READ);
        ok(); queue(2, {0x00}, SECOND_DELAY); break;
    case 0x09:                                                         // Pause
        ok();
        reading = playing = false;
        sched_cancel(EV_CDROM_READ);
        queue(2, {get_stat()}, (mode & 0x80) ? 70000 : 140000);
        break;
    case 0x0A:                                                         // Init
        mode = 0; reading = playing = false; sched_cancel(EV_CDROM_READ);
        ok(); queue(2, {get_stat()}, SECOND_DELAY); break;
    case 0x0B: muted = true; ok(); break;
    case 0x0C: muted = false; ok(); break;
    case 0x0D: if (p.size() >= 2) { filter_file = p[0]; filter_chan = p[1]; } ok(); break;
    case 0x0E: if (!p.empty()) mode = p[0]; ok(); break;
    case 0x0F: queue(3, {get_stat(), mode, 0, filter_file, filter_chan}, ACK_DELAY); break;
    case 0x10:                                                         // GetlocL
        queue(3, std::vector<uint8_t>(last_header, last_header + 8), ACK_DELAY);
        break;
    case 0x11: {                                                       // GetlocP
        uint32_t abs = cur_lba + 150;
        int trk = 1;
        for (int t = 1; t <= g_disc.track_count(); t++) if (cur_lba >= g_disc.track_start(t)) trk = t;
        uint32_t rel = cur_lba >= g_disc.track_start(trk) ? cur_lba - g_disc.track_start(trk) : 0;
        queue(3, {bcd(trk), 1, bcd(rel / 4500), bcd((rel / 75) % 60), bcd(rel % 75),
                  bcd(abs / 4500), bcd((abs / 75) % 60), bcd(abs % 75)}, ACK_DELAY);
        break;
    }
    case 0x12: ok(); queue(2, {get_stat()}, SECOND_DELAY); break;     // SetSession
    case 0x13: queue(3, {get_stat(), 1, bcd(g_disc.track_count())}, ACK_DELAY); break;
    case 0x14: {                                                       // GetTD
        int t = p.empty() ? 0 : unbcd(p[0]);
        uint32_t lba = (t == 0 ? g_disc.lead_out() : g_disc.track_start(t)) + 150;
        queue(3, {get_stat(), bcd(lba / 4500), bcd((lba / 75) % 60)}, ACK_DELAY);
        break;
    }
    case 0x15: case 0x16:                                              // SeekL/SeekP
        if (setloc_pending) { cur_lba = setloc_lba; setloc_pending = false; }
        seek_header();
        reading = playing = false; sched_cancel(EV_CDROM_READ);
        ok(); queue(2, {get_stat()}, SECOND_DELAY); break;
    case 0x19:                                                         // Test
        if (!p.empty() && p[0] == 0x20) queue(3, {0x94, 0x09, 0x19, 0xC0}, ACK_DELAY);
        else ok();
        break;
    case 0x1A:                                                         // GetID: licensed NTSC-U
        ok();
        queue(2, {0x02, 0x00, 0x20, 0x00, 'S', 'C', 'E', 'A'}, SECOND_DELAY);
        break;
    case 0x1C: mode = 0; reading = playing = false; ok(); break;      // Reset
    case 0x1E: ok(); queue(2, {get_stat()}, SECOND_DELAY * 4); break;  // ReadTOC
    default:
        rt_log(LOG_CD, "unhandled cd command %02x", cmd);
        queue(5, {0x03, 0x40}, ACK_DELAY);
        break;
    }
}

void load_fifo() {
    LOG(LOG_CD, "cd load_fifo ready=%d frame=%u chunk=%u", sector_ready, sector[24 + 8], sector[24 + 4]);
    if (!sector_ready) { fifo.clear(); fifo_pos = 0; return; }
    if (mode & 0x20) fifo.assign(sector + 12, sector + 12 + 2340);
    else fifo.assign(sector + 24, sector + 24 + 2048);
    fifo_pos = 0;
}

}  // namespace

void cdrom_init() {
    mode = 0;
    reading = playing = false;
    iflag = 0;
    pending.clear();
}

uint32_t cdrom_read(uint32_t off) {
    switch (off) {
    case 0: {
        uint8_t s = index_reg & 3;
        if (params.empty()) s |= 0x08;
        if (params.size() < 16) s |= 0x10;
        if (!resp.empty()) s |= 0x20;
        if (fifo_pos < fifo.size()) s |= 0x40;
        if (busy) s |= 0x80;
        return s;
    }
    case 1: {
        if (resp.empty()) return 0;
        uint8_t v = resp.front();
        resp.pop_front();
        return v;
    }
    case 2:
        return fifo_pos < fifo.size() ? fifo[fifo_pos++] : 0;
    case 3:
        if (index_reg & 1) return iflag | 0xE0;
        return ienable | 0xE0;
    }
    return 0;
}

void cdrom_write(uint32_t off, uint32_t v) {
    uint8_t b = (uint8_t)v;
    if (off == 0) { index_reg = b & 3; return; }
    switch ((off << 2) | index_reg) {
    case (1 << 2) | 0: command(b); break;
    case (2 << 2) | 0: if (params.size() < 16) params.push_back(b); break;
    case (2 << 2) | 1: ienable = b & 0x1F; break;
    case (3 << 2) | 0:                       // request register
        LOG(LOG_CD, "cd request %02x (fifo %zu/%zu)", b, fifo_pos, fifo.size());
        if (b & 0x80) { if (fifo_pos >= fifo.size()) load_fifo(); }
        else { fifo.clear(); fifo_pos = 0; }
        break;
    case (3 << 2) | 1:                       // interrupt flag ack
        iflag &= ~(b & 0x1F);
        if (b & 0x40) params.clear();
        if (iflag == 0) {
            resp.clear();
            if (!pending.empty()) sched_in(EV_CDROM, pending.front().delay / 4 + 1000);
        }
        break;
    case (2 << 2) | 2: atv_pending[0] = b; break;
    case (2 << 2) | 3: atv_pending[1] = b; break;
    case (1 << 2) | 3: atv_pending[2] = b; break;
    case (3 << 2) | 2: atv_pending[3] = b; break;
    case (3 << 2) | 3:
        if (b & 0x20) { memcpy(atv, atv_pending, 4); LOG(LOG_CD, "cd atv %02x %02x %02x %02x", atv[0], atv[1], atv[2], atv[3]); }
        break;
    default: break;
    }
}

void cdrom_event() { deliver_next(); }

// `due` is when the sector was due: the next one is timed from it, not from
// now, so a late event (events frozen while enhancement work draws, see
// events_freeze) catches up instead of the drive losing that time and the
// XA music stream running dry.
void cdrom_read_event(uint64_t due) {
    if (!reading && !playing) return;
    if (playing) {
        // CD-DA: queue this sector's 588 stereo frames for the SPU mixer.
        uint8_t raw[2352];
        if (g_disc.is_audio_at(cur_lba) && g_disc.read_sector(cur_lba, raw)) {
            const int16_t* smp = (const int16_t*)raw;
            for (int i = 0; i < 1176; i++) cdda.push_back(muted ? 0 : smp[i]);
            while (cdda.size() > 44100 * 2) cdda.pop_front();   // bound latency
        }
        cur_lba++;
        if ((mode & 0x04) && (++report_count % 10) == 0) {
            uint32_t abs = cur_lba + 150;
            int trk = 1;
            for (int t = 1; t <= g_disc.track_count(); t++) if (cur_lba >= g_disc.track_start(t)) trk = t;
            queue(1, {get_stat(), bcd(trk), 1, bcd(abs / 4500), bcd((abs / 75) % 60), bcd(abs % 75), 0, 0}, 0);
        }
        int trk_next = 0;
        for (int t = 1; t <= g_disc.track_count(); t++) if (cur_lba == g_disc.track_start(t)) trk_next = t;
        if (((mode & 0x02) && trk_next > 1) || cur_lba >= g_disc.lead_out()) {
            playing = false;
            queue(4, {get_stat()}, 0);       // DataEnd
            return;
        }
        sched_at(EV_CDROM_READ, due + CPU_HZ / 75);
        return;
    }
    if ((mode & 0x40) && jukebox_game_music_held()) {   // the menu's XA music waits where it is
        sched_at(EV_CDROM_READ, due + sector_period());
        return;
    }
    read_sector(cur_lba, sector);
    memcpy(last_header, sector + 12, 8);
    cur_lba++;
    sched_at(EV_CDROM_READ, due + sector_period());
    // XA-ADPCM audio sectors are consumed by the audio path when enabled.
    uint8_t submode = sector[18];
    if ((mode & 0x40) && (submode & 0x04) && (submode & 0x20)) {
        // XA-ADPCM on: audio sectors go to the decoder (those of the selected
        // file/channel when filtering), never to the CPU.
        LOG(LOG_CD, "cd xa lba=%u file=%u chan=%u ci=%02x filter=%u/%u mode=%02x", cur_lba - 1, sector[16], sector[17], sector[19], filter_file, filter_chan, mode);
        if (!(mode & 0x08) || (sector[16] == filter_file && sector[17] == filter_chan)) xa_decode(sector);
        return;
    }
    if (iflag != 0 && !pending.empty()) {
        // Previous INT1 not yet acknowledged: the real drive overwrites the buffer.
    }
    // Keep a few sectors buffered like the drive does; drop the oldest.
    int queued_data = 0;
    for (auto& r : pending) if (r.irq == 1 && !r.data.empty()) queued_data++;
    if (queued_data >= 8) {
        for (auto it = pending.begin(); it != pending.end(); ++it)
            if (it->irq == 1 && !it->data.empty()) { pending.erase(it); break; }
    }
    queue(1, {get_stat()}, 0);
    pending.back().data.assign(sector, sector + 2352);
    if (g_log_mask & LOG_CD) {
        uint16_t h[8]; memcpy(h, sector + 24, 16);
        rt_log(LOG_CD, "cd data lba=%u sub=%02x mode=%02x str=%04x frame=%u chunk=%u/%u queued=%d at vblank %llu", cur_lba - 1, sector[18], mode, h[0], h[4], h[2], h[3], queued_data, (unsigned long long)(now() / CYCLES_PER_FRAME));
    }
}

uint32_t cdrom_dma_read_word() {
    if (fifo_pos >= fifo.size()) {
        load_fifo();
        static int warned;
        if (fifo.empty() && warned++ < 20) LOG(LOG_CD, "cd dma read with empty fifo (sector_ready=%d)", sector_ready);
    }
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)(fifo_pos < fifo.size() ? fifo[fifo_pos++] : 0) << (8 * i);
    return v;
}

unsigned g_xa_underruns;   // debug: XA output samples that found the stream empty (GT_FRAMELOG)

void cdrom_audio_mix(int16_t* out, int frames) {
    if (jukebox_game_music_held() && reading) {   // its buffered sound waits too
        for (int i = 0; i < frames * 2; i++) out[i] = 0;
        return;
    }
    for (int i = 0; i < frames; i++) {
        if (cdda.size() < 2) { if (reading && (mode & 0x40)) g_xa_underruns++; out[i * 2] = out[i * 2 + 1] = 0; continue; }
        int32_t l = cdda.front(); cdda.pop_front();
        int32_t r = cdda.front(); cdda.pop_front();
        int32_t ol = (l * atv[0] + r * atv[3]) >> 7, orr = (r * atv[2] + l * atv[1]) >> 7;
        out[i * 2] = (int16_t)std::clamp(ol, -32768, 32767);
        out[i * 2 + 1] = (int16_t)std::clamp(orr, -32768, 32767);
    }
}
