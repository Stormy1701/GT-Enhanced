// Autosave: writes the game's save file (memory card slot 1, "BASCUS-94194GT")
// whenever the progress it holds changes, and shows a "saved" popup in the
// lower right.
//
// The save is one 27,560-byte block that every executable keeps in RAM (and
// hands to the next one through SPU RAM): GTOS (Arcade menus) 0x8007AC90,
// GTMENU (GT mode menus) 0x8009B8F0, GTMAIN (races, licences, pre-race menus)
// 0x800C4C70. The card file is a 512-byte header ("SC", icon, title) and the
// block, whose last word is the checksum of the rest (gtmenu 0x80040A20).
// GTMENU keeps its garage entries' u16 at +428 one lower than the file
// (0x800127A0 loads, 0x800127DC saves); GTOS / GTMAIN copy the block as is.
//
// Rather than hooking each place progress is made (race results, licence
// awards, buying / selling cars, parts, settings), the block is compared with
// what is on the card: once it has stopped changing for a moment, outside a
// race, a difference is written out. Fields that change on their own (cursor
// and screen state) are left out of the comparison (kVolatile) but still saved.
//
// Never before the save on the card has been loaded this session (the boot
// auto-load or a manual load), so a fresh game cannot replace a real save.
// Debug: GT_SAVELOG=1 logs every difference found (and what changed between
// stable snapshots), GT_SAVELOG=2 also logs without saving (dry run).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "rt.h"
#include "recomp.h"
#include "gameplay.h"
#include "gt_controls.h"

bool mc_host_busy();
bool mc_host_read(const std::string& name, std::vector<uint8_t>& out);
bool mc_host_write(const std::string& name, const uint8_t* data, size_t len);
bool mc_gt_file_synced();   // memcard.cpp: the game read or wrote the GT file this session
void ui_save_popup(const std::string& title, const std::string& detail);

namespace {

constexpr const char* kFile = "BASCUS-94194GT";
constexpr uint32_t kSize = 27560;       // block, checksum included
constexpr uint32_t kSum = kSize - 4;    // checksum offset
constexpr uint32_t kFileSize = 5 * 8192;
constexpr uint32_t kHeader = 512;
constexpr int kStableFrames = 40;       // block unchanged this long before it counts

struct Exe {
    const char* module;
    uint32_t block, icon;
    uint8_t icon_flag;     // 0x11 one frame, 0x13 three
    bool garage_offset;    // GTMENU's in-RAM garage counters
};
const Exe kExes[] = {
    {"gtos", 0x8007AC90u, 0x8004F784u, 0x11, false},
    {"gtmenu", 0x8009B8F0u, 0x80073A94u, 0x13, true},
    {"gtmain", 0x800C4C70u, 0x80099590u, 0x11, false},
};

// Offsets (in the block) that change without progress being made (still
// saved, but they alone never start a save). From GT_SAVELOG runs.
struct Range { uint32_t lo, hi; };
const Range kVolatile[] = {
    {0, 4},   // play time: the menus add to it as they hand the block to the next executable
    {8, 12},  // GT mode day: counts up as a race or test starts (saved with what it leads to)
};

// GTMENU's garage counters: 0 not known yet, 1 the menus' form (file - 1),
// 2 the file's form (converted back just before a race / licence test starts).
int g_gtmenu_form = 0;

int savelog() {
    static int v = dev_env("GT_SAVELOG") ? atoi(dev_env("GT_SAVELOG")) : 0;
    return v;
}

const char* module_name() {
    const char* name = nullptr;
    dispatch_lookup(0x80010000u, &name);
    return name ? name : "";
}

const Exe* current_exe() {
    const char* m = module_name();
    for (const Exe& e : kExes)
        if (strcmp(m, e.module) == 0) return &e;
    return nullptr;
}

uint32_t checksum(const uint8_t* p, uint32_t n) {
    uint32_t sum = 0xAAAA, crc = 14192;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t b = p[i];
        sum += b;
        sum ^= b << 8;
        for (int k = 0; k < 8; k++) {
            crc <<= 1;
            if (crc & 0x10000) crc ^= 0x11021;
            crc |= (b >> 7) & 1;
            b <<= 1;
        }
    }
    return (crc & 0xFFFF) | (sum << 16);
}

// The block as the card file holds it (checksum filled in).
std::vector<uint8_t> file_form(const Exe& e) {
    std::vector<uint8_t> b(kSize);
    for (uint32_t i = 0; i < kSize; i++) b[i] = mem_r8(e.block + i);
    if (e.garage_offset && g_gtmenu_form == 1) {
        int n = (int16_t)(b[26] | b[27] << 8);
        for (int i = 0; i < n && i < 100; i++) {
            uint32_t o = 428 + 96 * (uint32_t)i;
            if (o + 2 > kSum) break;
            uint16_t v = (uint16_t)(b[o] | b[o + 1] << 8);
            v++;
            b[o] = (uint8_t)v;
            b[o + 1] = (uint8_t)(v >> 8);
        }
    }
    uint32_t s = checksum(b.data(), kSum);
    memcpy(&b[kSum], &s, 4);
    return b;
}

bool is_volatile(uint32_t off) {
    if (off >= kSum) return true;   // the checksum follows the rest
    for (const Range& r : kVolatile)
        if (off >= r.lo && off < r.hi) return true;
    return false;
}

// First / last differing offsets that matter; false when only volatile ones differ.
bool differs(const std::vector<uint8_t>& a, const uint8_t* b, std::string* ranges) {
    bool any = false;
    uint32_t start = 0;
    int shown = 0;
    bool in = false;
    for (uint32_t i = 0; i <= kSize; i++) {
        bool d = i < kSize && a[i] != b[i] && !is_volatile(i);
        if (d) any = true;
        if (ranges) {
            if (d && !in) { start = i; in = true; }
            if (!d && in) {
                in = false;
                if (shown++ < 24) {
                    char t[48];
                    snprintf(t, sizeof t, " %X-%X", start, i);
                    *ranges += t;
                }
            }
        }
    }
    return any;
}

void header(const Exe& e, uint8_t* h) {
    memset(h, 0, kHeader);
    h[0] = 'S'; h[1] = 'C';
    h[2] = e.icon_flag;
    h[3] = kFileSize / 8192;
    // "ＧＴ　ｇａｍｅ　ｄａｔａ" (Shift-JIS, as the game writes it)
    static const uint8_t title[] = {0x82, 0x66, 0x82, 0x73, 0x81, 0x40, 0x82, 0x87, 0x82, 0x81, 0x82, 0x8D,
                                    0x82, 0x85, 0x81, 0x40, 0x82, 0x84, 0x82, 0x81, 0x82, 0x94, 0x82, 0x81};
    memcpy(h + 4, title, sizeof title);
    int frames = e.icon_flag == 0x13 ? 3 : 1;
    for (int i = 0; i < 32 + 128 * frames; i++) h[96 + i] = mem_r8(e.icon + (uint32_t)i);
}

const Exe* last_exe = nullptr;
std::vector<uint8_t> snap;     // last block seen
int stable = 0;                // frames it has stayed the same
bool checked = false;          // this stable snapshot was compared with the card
uint64_t exe_frames = 0;
std::vector<uint8_t> fresh;    // no save on the card: the block when first seen (a new game)

void log_changes(const std::vector<uint8_t>& now) {
    if (!savelog() || snap.size() != now.size()) return;
    std::string r;
    if (!differs(now, snap.data(), &r)) return;
    rt_log(0, "autosave: [%s] block changed:%s", module_name(), r.c_str());
    // first bytes that changed, old -> new
    std::string v;
    int n = 0;
    for (uint32_t i = 0; i < kSum && n < 12; i++)
        if (now[i] != snap[i]) {
            char t[40];
            snprintf(t, sizeof t, " %X:%02X>%02X", i, snap[i], now[i]);
            v += t;
            n++;
        }
    rt_log(0, "autosave:   %s", v.c_str());
}

}  // namespace

// GTMENU hooks (recomp.py): which form its garage counters are in.
extern "C" void hook_garage_in(CPU* c, RecompFunc orig) {
    orig(c);
    g_gtmenu_form = 1;
    if (savelog()) rt_log(0, "autosave: garage counters in menu form");
}
extern "C" void hook_garage_out(CPU* c, RecompFunc orig) {
    orig(c);
    g_gtmenu_form = 2;
    if (savelog()) rt_log(0, "autosave: garage counters in card form (handing over)");
}
extern "C" void hook_garage_dec(CPU* c, RecompFunc orig) {
    bool block = c->r[4] == kExes[1].block;
    orig(c);
    if (!block) return;
    g_gtmenu_form = 1;
    if (savelog()) rt_log(0, "autosave: garage counters in menu form (entry)");
}
extern "C" void hook_save_unpack(CPU* c, RecompFunc orig) {
    orig(c);
    g_gtmenu_form = 1;
    if (savelog()) rt_log(0, "autosave: save loaded into the menus");
}

int autosave_gtmenu_form() { return g_gtmenu_form; }
bool gt_testdrive_active();   // gt_garage.cpp
bool gt_dealer_parts_shop();  // gt_dealer.cpp: a tune shop page is up
bool gt_wash_screen();        // gt_screens.cpp: the car wash is up
bool gt_wash_take_skip();     // gt_screens.cpp: the car wash was left without a wash (once)

// Once per frame (headless_frame, which the windowed host also runs).
void autosave_tick() {
    void gt_garage_vblank();
    gt_garage_vblank();   // a test drive's way back (before the check below: it puts the block back)
    if (!g_cfg.autosave) return;
    const Exe* e = current_exe();
    if (e != last_exe) {
        // left the menus: their next run sets the form again (its hooks can run
        // before this tick sees the switch, so reset on the way out)
        if (last_exe && last_exe->garage_offset) g_gtmenu_form = 0;
        last_exe = e;
        snap.clear();
        stable = 0;
        exe_frames = 0;
    }
    if (!e) return;
    // A test drive: nothing it does is kept (gt_garage.cpp puts the block back).
    if (gt_testdrive_active()) { stable = 0; snap.clear(); return; }
    // GTMENU: only while its counters are in the menus' form (not mid hand-over).
    // With an empty garage both forms are the same (a new game from the Arcade
    // menus converts nothing).
    // Let a new executable settle (its block comes in from SPU RAM).
    if (++exe_frames < 90) return;
    if (e->garage_offset && g_gtmenu_form == 0 && exe_frames >= 120 && mem_r16(e->block + 26) == 0) g_gtmenu_form = 1;
    if (e->garage_offset && g_gtmenu_form != 1) { stable = 0; return; }
    // A tune shop: parts bought there are saved once, on the way out.
    if (e->garage_offset && gt_dealer_parts_shop()) { stable = 0; return; }
    // The car wash: nothing is saved while it is up, and on the way out only after a wash.
    if (e->garage_offset && gt_wash_screen()) { stable = 0; return; }
    if (e->garage_offset && gt_wash_take_skip()) {   // left without a wash: what it has now counts as saved
        snap = file_form(*e);
        stable = kStableFrames;
        checked = true;
        if (savelog()) rt_log(0, "autosave: car wash left without a wash, not saved");
        return;
    }
    // Racing: progress lands when the race is over.
    if (gt_car_telemetry().driving) { stable = 0; return; }
    // Every few frames is plenty (27 KB compare).
    if (exe_frames % 5) return;
    std::vector<uint8_t> now = file_form(*e);
    if (now.size() != snap.size() || memcmp(now.data(), snap.data(), kSum) != 0) {
        log_changes(now);
        snap = std::move(now);
        stable = 0;
        checked = false;
        return;
    }
    stable += 5;
    if (stable < kStableFrames || checked) return;
    if (mc_host_busy()) return;   // the game is using the card itself
    checked = true;
    std::vector<uint8_t> card;
    bool have = mc_host_read(kFile, card) && card.size() >= kHeader + kSize;
    if (have && !mc_gt_file_synced()) return;   // not loaded yet: never overwrite it
    // No save yet: start one once the new game has made progress.
    const uint8_t* base = have ? card.data() + kHeader : nullptr;
    if (!have) {
        if (fresh.empty()) { fresh = snap; return; }
        base = fresh.data();
    }
    std::string ranges;
    if (!differs(snap, base, savelog() ? &ranges : nullptr)) return;
    if (savelog()) rt_log(0, "autosave: [%s] differs from the %s:%s%s", module_name(), have ? "card" : "new game", ranges.c_str(),
                          savelog() >= 2 ? " (dry run)" : "");
    if (savelog() >= 2) return;

    std::vector<uint8_t> file(kFileSize, 0);
    if (have) memcpy(file.data(), card.data(), kHeader);
    else header(*e, file.data());
    memcpy(file.data() + kHeader, snap.data(), kSize);
    if (!mc_host_write(kFile, file.data(), file.size())) {
        rt_log(0, "autosave: card full or missing");
        ui_save_popup("Autosave failed", "Memory card slot 1 is full");
        return;
    }
    rt_log(0, "autosave: saved (%s) frame %llu", module_name(), (unsigned long long)(g_cpu.cycles / CYCLES_PER_FRAME));
    ui_save_popup("Progress saved", "Autosave  -  Memory Card 1");
}
