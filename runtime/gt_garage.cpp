// GT mode's garage, sorted; whether the car in use can enter an event (and a
// garage of only the cars that can); test drives at the dealers. See front_end.h.
//
// The garage (GTMENU save block): count u16 0x8009B90A, the car in use s16
// 0x8009B908 (-1 none), entries of 96 bytes from 0x8009BA9C whose u16 at +0 is
// the GTMENU car id (& 0xFFF, colour above it; one lower than the card file
// holds it, autosave.cpp), +4..+44 the tuning parts fitted (0x80012B68 tests
// them), +34 racing modification. The game adds a car at the end, so the
// index is the order the cars came in.
//
// Sorting: the GARAGE page's list is drawn here from the entries, in the chosen
// order, with a cursor of our own (the pad's up / down go to it, not the game's
// list). Picking a row goes through GTMENU 0x80011CF8 (row) -> 0x80016EB8
// (garage index, screen), so the hook on it hands the game the entry under our
// cursor. The garage car page reads its car from 0x800807AA. Which car was
// driven last is kept in saves/garage_recent.txt (by the entry's u16).
//
// Entering an event: GTMENU 0x80021778 takes the ENTRY link (CHAMP_xx,
// SPECIAL_xx, SPOT_xx, COURSEn) and checks the car in use with 0x80021038
// (cups: licences only), 0x80021188 (CHAMP_SN ST SL SFF SFR S4) and 0x800214BC
// (SPECIAL_400 ... SPECIAL_DS), through 0x80012CAC (entry, kind, value) on the
// car table record (424 bytes, gt_car in front_end.cpp): kind 0 country by the
// code's maker letter (0 Japan t n a m s h, 1 USA c d, 2 UK l v), kind 1
// drivetrain byte +138 (0 FR, 1 FF, 2 4WD, 3 MR), kind 2 race car byte +417,
// kind 3 the lightweight list (code strings, pointers from 0x80058314),
// kind 4 entry +34. Its NEED-xx pages say what was wrong. gt_entry_ok does the
// same tests on any garage car.
//
// Test drive: a time trial (GTMENU's COURSE links: 0x800246CC(1, 0, 0, 0,
// course index), return screen 0x8001272C, then 0x80056CF8 |= 0x80000002 to
// exec GTMAIN) in the car on a dealer's info page. The car goes into the
// garage as the car in use for the drive; the whole save block (garage, car in
// use, records, day) is put back once GTMENU is back, and autosave waits.
#include "rt.h"
#include "recomp.h"
#include "front_end.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int autosave_gtmenu_form();   // autosave.cpp: 1 when GTMENU's garage is in the menus' form

namespace {
constexpr uint32_t GARAGE = 0x8009BA9C, GARAGE_CUR = 0x8009B908, GARAGE_N = 0x8009B90A, SCR_ID = 0x800A7854,
                   BLOCK = 0x8009B8F0, BLOCK_SIZE = 27560, LIGHT_LIST = 0x80058314, GCAR_IDX = 0x800807AA,
                   EXEC_FLAGS = 0x80056CF8;
constexpr uint32_t SCR_GARAGE = 0x6E;

bool ram_ptr(uint32_t p) { return (p >= 0x80010000u && p < 0x80200000u) || (p >= 0x80800000u && p < 0x81000000u); }
uint64_t vbl() { return g_cpu.cycles / CYCLES_PER_FRAME; }
const char* module() {
    const char* m = nullptr;
    dispatch_lookup(0x80010000u, &m);
    return m ? m : "";
}
bool in_gtmenu() { return strcmp(module(), "gtmenu") == 0; }
bool starts(const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }

// The redrawn screens are up (headless: GT_GARAGE_TEST=1 drives the same logic).
bool redraw_on() {
    static const bool test = dev_env("GT_GARAGE_TEST") != nullptr;
    return fe_screen() == FE_GTSCR || (g_cfg.headless && test);
}
int garage_count() {
    int n = mem_r16(GARAGE_N);
    return n >= 0 && n <= 100 ? n : 0;
}
int car_in_use() { return (int16_t)mem_r16(GARAGE_CUR); }
uint32_t entry_at(int i) { return GARAGE + 96u * (uint32_t)i; }

// GTMENU's page now, once per frame.
const FeGtPage& page() {
    static FeGtPage p;
    static uint64_t at = ~0ull;
    if (at != vbl()) {
        at = vbl();
        p = FeGtPage();
        if (in_gtmenu() && !fe_gt_page(p)) { p.btn.clear(); p.sel = -1; }
    }
    return p;
}
const std::string* sel_link() {
    const FeGtPage& p = page();
    return p.sel >= 0 && p.sel < (int)p.links.size() ? &p.links[(size_t)p.sel].to : nullptr;
}
// An event page's ENTRY link (CHAMP_xx, SPECIAL_xx, SPOT_xx), "" when none.
std::string entry_link(const FeGtPage& p) {
    for (const FeGtLink& l : p.links)
        if (starts(l.to, "CHAMP_") || starts(l.to, "SPECIAL_") || starts(l.to, "SPOT_")) return l.to;
    return "";
}
// The event pages redrawn by gt_race.cpp.
bool event_page(const FeGtPage& p) {
    return (starts(p.name, "GTF-GT-") || starts(p.name, "GTF-SPECIAL-") || starts(p.name, "GTF-SPOT-")) && !entry_link(p).empty();
}

// ---- the cars --------------------------------------------------------------------------

const char* maker_name(char m) {
    switch (m) {
    case 't': return "Toyota";
    case 'n': return "Nissan";
    case 'h': return "Honda";
    case 'a': return "Mazda";
    case 's': return "Subaru";
    case 'm': return "Mitsubishi";
    case 'l': return "Aston Martin";
    case 'v': return "TVR";
    case 'c': return "Chevrolet";
    case 'd': return "Dodge";
    }
    return "";
}
int country_of(char m) { return m == 'c' || m == 'd' ? 1 : m == 'l' || m == 'v' ? 2 : 0; }   // the game's kind 0 values
const char* const kCountry[3] = {"Japan", "USA", "UK"};
const char* const kDrive[4] = {"FR", "FF", "4WD", "MR"};

struct GCar {
    int idx;          // garage index (the order the cars came in)
    uint16_t key;     // the entry's u16 (car id and colour)
    FeGtCar car;
    int recent;       // place in the recently used list, large = never
};

// ---- recently used: the entries' u16, the car driven last first --------------------------

std::vector<uint16_t> g_recent;
bool g_recent_loaded = false;
std::string recent_path() { return g_cfg.save_dir + "/garage_recent.txt"; }
void recent_load() {
    if (g_recent_loaded) return;
    g_recent_loaded = true;
    if (FILE* f = fopen(recent_path().c_str(), "r")) {
        unsigned v;
        while (fscanf(f, "%x", &v) == 1 && g_recent.size() < 400) g_recent.push_back((uint16_t)v);
        fclose(f);
    }
}
void recent_bump(uint16_t key) {
    recent_load();
    if (!g_recent.empty() && g_recent.front() == key) return;
    g_recent.erase(std::remove(g_recent.begin(), g_recent.end(), key), g_recent.end());
    g_recent.insert(g_recent.begin(), key);
    if (g_recent.size() > 200) g_recent.resize(200);
    if (FILE* f = fopen(recent_path().c_str(), "w")) {
        for (uint16_t k : g_recent) fprintf(f, "%04x\n", k);
        fclose(f);
    }
}
int recent_rank(uint16_t key) {
    recent_load();
    for (size_t i = 0; i < g_recent.size(); i++)
        if (g_recent[i] == key) return (int)i;
    return 1 << 20;
}

// Every garage car (cached per frame).
const std::vector<GCar>& garage() {
    static std::vector<GCar> v;
    static uint64_t at = ~0ull;
    if (at == vbl()) return v;
    at = vbl();
    v.clear();
    if (!in_gtmenu()) return v;
    int n = garage_count();
    for (int i = 0; i < n; i++) {
        uint16_t key = mem_r16(entry_at(i));
        FeGtCar car = fe_gt_car(key & 0xFFF);
        if (!car.ok) continue;
        v.push_back({i, key, car, recent_rank(key)});
    }
    return v;
}

// ---- sorting -----------------------------------------------------------------------------

enum { S_RECENT, S_ACQUIRED, S_MAKER, S_COUNTRY, S_POWER, S_DRIVE, S_WEIGHT, S_COUNT };
const char* const kSortName[S_COUNT] = {"RECENTLY USED", "LAST ACQUIRED", "MANUFACTURER", "COUNTRY", "POWER", "POWERTRAIN", "WEIGHT"};
int g_sort = S_RECENT;

std::vector<GCar> sorted(int sort, const std::string* rule) {
    std::vector<GCar> v;
    for (const GCar& g : garage())
        if (!rule || gt_entry_ok(*rule, g.idx)) v.push_back(g);
    int use = car_in_use();
    auto maker = [](const GCar& g) { return std::string(maker_name(g.car.code.empty() ? 0 : g.car.code[0])); };
    auto by_name = [&](const GCar& a, const GCar& b) {
        std::string ma = maker(a), mb = maker(b);
        if (ma != mb) return ma < mb;
        if (a.car.name != b.car.name) return a.car.name < b.car.name;
        return a.idx > b.idx;
    };
    auto drive_rank = [](int d) { return d == 1 ? 0 : d == 0 ? 1 : d == 3 ? 2 : 3; };   // FF FR MR 4WD
    std::stable_sort(v.begin(), v.end(), [&](const GCar& a, const GCar& b) {
        switch (sort) {
        case S_RECENT:
            if ((a.idx == use) != (b.idx == use)) return a.idx == use;
            if (a.recent != b.recent) return a.recent < b.recent;
            return a.idx > b.idx;
        case S_ACQUIRED: return a.idx > b.idx;
        case S_MAKER: return by_name(a, b);
        case S_COUNTRY: {
            int ca = country_of(a.car.code[0]), cb = country_of(b.car.code[0]);
            static const int kOrder[3] = {0, 2, 1};   // Japan, UK, USA
            if (ca != cb) return kOrder[ca] < kOrder[cb];
            return by_name(a, b);
        }
        case S_POWER:
            if (a.car.ps != b.car.ps) return a.car.ps > b.car.ps;
            return by_name(a, b);
        case S_DRIVE:
            if (drive_rank(a.car.drive) != drive_rank(b.car.drive)) return drive_rank(a.car.drive) < drive_rank(b.car.drive);
            if (a.car.ps != b.car.ps) return a.car.ps > b.car.ps;
            return by_name(a, b);
        case S_WEIGHT:
            if (a.car.kg != b.car.kg) return a.car.kg < b.car.kg;
            return by_name(a, b);
        }
        return false;
    });
    return v;
}

// ---- the list state (the GARAGE page, and the garage for an event) ------------------------

struct List {
    int cur = 0, first = 0;
    uint16_t held = 0;
    uint64_t held_since = 0, last_rep = 0;
};
List g_glist;              // the GARAGE page
uint64_t g_glist_seen = ~0ull;
int g_glist_pick = -1;     // the garage index under its cursor

struct Pick {              // an event's "change car": the cars that can enter it
    bool open = false;
    std::string entry, event;
    List l;
} g_pick;

bool g_swallow = false;    // a button that opened / closed something, until let go

// Up / down with repeat: -1, +1 or 0 this poll.
int list_step(List& l, uint16_t down) {
    uint16_t d = down & 0x50;
    uint64_t now = vbl();
    bool press = false;
    if (d != l.held) {
        l.held = d;
        l.held_since = now;
        press = d != 0;
    } else if (d && now - l.held_since >= 20 && now != l.last_rep && (now - l.held_since) % 4 == 0) {
        press = true;
    }
    if (!press) return 0;
    l.last_rep = now;
    return d & 0x10 ? -1 : 1;
}

// ---- test drive --------------------------------------------------------------------------

// A link followed from the town map to the page now: the page, the link (and the row of
// a list link: its widget *(0x800584E0), row +20, is what the pick takes).
struct Step { std::string page, to; int row; };
constexpr uint32_t LIST_WIDGET = 0x800584E0;

struct TestDrive {
    enum State { IDLE, CHOOSE, LAUNCH, AWAY, REPLAY } state = IDLE;
    int course = 0;              // 0 Grand Valley East, 1 Test Course
    uint16_t entry = 0;          // the car
    std::vector<uint8_t> snap;   // the save block before the drive (menus' form)
    uint32_t back_to = 4;        // GTMENU's start code (0x80023520): 4 the town map
    bool left = false;           // GTMAIN reached
    uint64_t back_at = 0;        // settled in GTMENU again since
    std::vector<Step> path;      // back to the car's page: the links from the town map
    size_t k = 0;                // the step being replayed
    bool pressed = false;
    uint64_t page_since = 0, press_until = 0, replay_from = 0;
    std::string page_now;
} g_td;
constexpr int kTdCourse[2] = {2, 20};   // the COURSE links' indexes: COURSE3 (Grand Valley East), COURSE8 (Test Course)
const char* const kTdName[2] = {"GRAND VALLEY EAST", "TEST COURSE"};
const char* const kTdFile[2] = {"short", "speed"};

// A GTMENU function called from a hook (registers kept): a0..a3 and the fifth argument at sp+16.
uint32_t guest(CPU* c, uint32_t fn, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0, uint32_t a4 = 0) {
    uint32_t r[32];
    memcpy(r, c->r, sizeof r);
    uint32_t hi = c->hi, lo = c->lo;
    uint32_t sp = (c->r[29] - 0x200) & ~7u;
    c->r[29] = sp;
    c->r[4] = a0;
    c->r[5] = a1;
    c->r[6] = a2;
    c->r[7] = a3;
    mem_w32(sp + 16, a4);
    c->r[31] = 0;
    rt_call(c, fn);
    uint32_t v0 = c->r[2];
    memcpy(c->r, r, sizeof r);
    c->hi = hi;
    c->lo = lo;
    return v0;
}

bool td_log() {
    static const bool on = dev_env("GT_TDLOG") != nullptr;
    return on;
}

}  // namespace

// ---- the game's entry rules --------------------------------------------------------------

std::string gt_entry_rule(const std::string& entry) {
    std::string k = starts(entry, "CHAMP_") ? entry.substr(6) : starts(entry, "SPECIAL_") ? entry.substr(8) : std::string();
    if (k == "SN") return "Normal cars only: no tuning parts, no race cars";
    if (k == "ST" || k == "112") return "No racing-modified road cars";
    if (k == "SL") return "Lightweight cars only";
    if (k == "SFF") return "Front-engine, front-wheel drive (FF) cars only";
    if (k == "SFR") return "Front-engine, rear-wheel drive (FR) cars only";
    if (k == "S4") return "Four-wheel drive (4WD) cars only";
    if (k == "JA") return "Japanese and American cars only";
    if (k == "JB") return "Japanese and British cars only";
    if (k == "BA") return "British and American cars only";
    return "";
}

// The rule in a few words (the car card on an event page).
std::string entry_rule_short(const std::string& entry) {
    std::string k = starts(entry, "CHAMP_") ? entry.substr(6) : starts(entry, "SPECIAL_") ? entry.substr(8) : std::string();
    if (k == "SN") return "Stock cars only";
    if (k == "ST" || k == "112") return "No racing-modified cars";
    if (k == "SL") return "Lightweight cars only";
    if (k == "SFF") return "FF cars only";
    if (k == "SFR") return "FR cars only";
    if (k == "S4") return "4WD cars only";
    if (k == "JA") return "Japanese / American cars only";
    if (k == "JB") return "Japanese / British cars only";
    if (k == "BA") return "British / American cars only";
    return "";
}

bool gt_entry_ok(const std::string& entry, int idx, std::string* why) {
    if (idx < 0 || idx >= garage_count()) {
        if (why) *why = "No car in use";
        return false;
    }
    uint32_t e = entry_at(idx);
    FeGtCar car = fe_gt_car(mem_r16(e) & 0xFFF);
    if (!car.ok) return true;   // not readable: leave it to the game
    std::string k = starts(entry, "CHAMP_") ? entry.substr(6) : starts(entry, "SPECIAL_") ? entry.substr(8) : std::string();
    int country = country_of(car.code[0]);
    auto parts = [&] {
        static const int kOff[] = {34, 4, 6, 8, 10, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 44, 36, 38, 40, 42};
        for (int o : kOff)
            if (mem_r16(e + (uint32_t)o)) return true;
        return false;
    };
    auto light = [&] {
        for (uint32_t i = 0; i < 400; i++) {
            uint32_t p = mem_r32(LIGHT_LIST + 4 * i);
            if (!p || !ram_ptr(p)) break;
            int j = 0;
            while (j < 5 && mem_r8(p + (uint32_t)j) == (uint8_t)car.code[(size_t)j]) j++;
            if (j == 5 && mem_r8(p + 5) == 0) return true;
        }
        return false;
    };
    bool ok = true;
    if (k == "SN") ok = !parts() && !car.race;
    else if (k == "ST" || k == "112") ok = car.race || mem_r16(e + 34) == 0;
    else if (k == "SL") ok = light();
    else if (k == "SFF") ok = car.drive == 1;
    else if (k == "SFR") ok = car.drive == 0;
    else if (k == "S4") ok = car.drive == 2;
    else if (k == "JA") ok = country == 0 || country == 1;
    else if (k == "JB") ok = country == 0 || country == 2;
    else if (k == "BA") ok = country == 1 || country == 2;
    if (!ok && why) *why = gt_entry_rule(entry);
    return ok;
}

// ---- per frame ---------------------------------------------------------------------------

// The links followed from the town map to the page now (gt_garage_frame).
std::vector<Step> g_path;
std::string g_path_page, g_path_to;
int g_path_row = -1;

void track_path(const FeGtPage& p) {
    if (p.name != g_path_page) {
        size_t k = 0;
        while (k < g_path.size() && g_path[k].page != p.name) k++;
        if (k < g_path.size()) g_path.resize(k);   // back to a page on the way
        else if (!g_path_page.empty() && !g_path_to.empty()) g_path.push_back({g_path_page, g_path_to, g_path_row});
        if (p.name == "MAP") g_path.clear();
        g_path_page = p.name;
    }
    const std::string* to = p.sel >= 0 && p.sel < (int)p.links.size() ? &p.links[(size_t)p.sel].to : nullptr;
    g_path_to = to ? *to : std::string();
    g_path_row = -1;
    uint32_t w = mem_r32(LIST_WIDGET);
    if (to && starts(*to, "LIST_") && ram_ptr(w)) g_path_row = (int16_t)mem_r16(w + 20);
}

// After a test drive: back through the game's own pages from the town map to the car's,
// the pointer put on each link the player took and Cross pressed (gt_garage_pad).
void replay(const FeGtPage& p) {
    uint64_t now = vbl();
    auto stop = [&](const char* why) {
        if (td_log()) rt_log(0, "test drive: way back %s (step %d of %d, page %s)", why, (int)g_td.k, (int)g_td.path.size(), p.name.c_str());
        g_td = TestDrive();
    };
    if (now - g_td.replay_from > 900) return stop("given up");
    if (p.name != g_td.page_now) {
        if (g_td.pressed) { g_td.k++; g_td.pressed = false; }
        g_td.page_now = p.name;
        g_td.page_since = now;
    }
    if (g_td.k >= g_td.path.size()) return stop("done");
    const Step& st = g_td.path[g_td.k];
    if (p.name != st.page) {
        if (!g_td.pressed && now - g_td.page_since > 120) stop("lost");
        return;
    }
    if (g_td.pressed || now - g_td.page_since < 16) return;
    int b = -1;
    for (size_t i = 0; i < p.btn.size() && b < 0; i++)
        if (p.links[(size_t)p.btn[i]].to == st.to) b = (int)i;
    if (b < 0) return stop("link gone");
    gt_put_pointer(b);
    uint32_t w = mem_r32(LIST_WIDGET);
    if (st.row >= 0 && ram_ptr(w)) mem_w16(w + 20, (uint16_t)st.row);
    g_td.press_until = now + 4;
    g_td.pressed = true;
}

// GTMENU's page set-up, every frame: the car driven last (for "recently used").
void gt_garage_frame() {
    FeGtPage p;
    if (fe_gt_page(p)) {
        if (g_td.state == TestDrive::REPLAY) replay(p);
        else if (g_td.state == TestDrive::IDLE) track_path(p);
    }
    if (g_td.state != TestDrive::IDLE) return;   // the test car is not the player's
    if (autosave_gtmenu_form() != 1) return;
    static uint16_t last = 0xFFFF;
    int cur = car_in_use();
    if (cur < 0 || cur >= garage_count()) return;
    uint16_t key = mem_r16(entry_at(cur));
    if (key != last) {
        last = key;
        recent_bump(key);
    }
}

// Every frame: the test drive's way back (the save block as it was before it).
void gt_garage_vblank() {
    if (g_td.state != TestDrive::AWAY) return;
    if (!in_gtmenu()) {
        g_td.left = true;
        g_td.back_at = 0;
        return;
    }
    if (!g_td.left || autosave_gtmenu_form() != 1) return;
    // settled on a page again (its set-up done), for a moment
    FeGtPage p;
    if ((mem_r32(SCR_ID) & 0xFFFF) == 0 || !fe_gt_page(p)) { g_td.back_at = 0; return; }
    if (!g_td.back_at) g_td.back_at = vbl();
    if (vbl() - g_td.back_at < 10) return;
    // the block back (play time kept: it only counts up)
    for (uint32_t i = 4; i < BLOCK_SIZE && i < g_td.snap.size(); i++) mem_w8(BLOCK + i, g_td.snap[i]);
    if (td_log()) rt_log(0, "test drive: save block restored, on screen %x; way back: %d links", mem_r32(SCR_ID) & 0xFFFF, (int)g_td.path.size());
    std::vector<Step> path = std::move(g_td.path);
    g_td = TestDrive();
    if (!path.empty() && path[0].page == p.name) {   // from the town map back to the car's page
        g_td.state = TestDrive::REPLAY;
        g_td.path = std::move(path);
        g_td.replay_from = vbl();
    }
}

bool gt_testdrive_active() { return g_td.state == TestDrive::LAUNCH || g_td.state == TestDrive::AWAY; }

namespace {
int g_menu_se = -1;   // a menu sound to play (gt_menu_se)
}
void gt_menu_se(int id) { g_menu_se = id; }

// From GTMENU's per-frame input hook (a CPU to call the game with): a queued
// menu sound, a test drive to start.
void gt_garage_cpu(CPU* c) {
    if (g_menu_se >= 0) {
        if (in_gtmenu()) guest(c, 0x800123BC, (uint32_t)g_menu_se);
        g_menu_se = -1;
    }
    if (g_td.state != TestDrive::LAUNCH || !in_gtmenu()) return;
    int n = garage_count();
    if (autosave_gtmenu_form() != 1 || n >= 100) {
        g_td = TestDrive();
        return;
    }
    g_td.snap.resize(BLOCK_SIZE);
    for (uint32_t i = 0; i < BLOCK_SIZE; i++) g_td.snap[i] = mem_r8(BLOCK + i);
    g_td.back_to = 4;   // the town map: GTMENU cannot open a dealer page afresh (codes 3..18 only)
    if (const char* e = dev_env("GT_TD_BACK")) g_td.back_to = (uint32_t)strtoul(e, nullptr, 16);   // debug
    g_td.path = g_path;
    // the car into the garage, as the car in use
    uint32_t e = entry_at(n);
    for (uint32_t i = 0; i < 96; i++) mem_w8(e + i, 0);
    mem_w16(e, g_td.entry);
    mem_w16(GARAGE_N, (uint16_t)(n + 1));
    mem_w16(GARAGE_CUR, (uint16_t)n);
    // the game's own time trial start (0x80021778's COURSE links)
    guest(c, 0x800123BC, 5);                                          // the select sound
    guest(c, 0x800246CC, 1, 0, 0, 0, (uint32_t)kTdCourse[g_td.course]);   // race request: time trial, course
    guest(c, 0x8001272C, g_td.back_to);                               // the screen to come back to
    mem_w32(EXEC_FLAGS, mem_r32(EXEC_FLAGS) | 0x80000002u);           // leave for GTMAIN
    if (td_log()) rt_log(0, "test drive: car %04x on %s, from screen %x", g_td.entry, kTdName[g_td.course], g_td.back_to);
    g_td.state = TestDrive::AWAY;
    g_td.left = false;
}

// GTMENU 0x80011CF8 (row): a list row picked. On the garage, the row is ours.
extern "C" void hook_gt_list_pick(CPU* c, RecompFunc orig) {
    if ((mem_r32(SCR_ID) & 0xFFFF) == SCR_GARAGE && g_glist_pick >= 0 && g_glist_pick < garage_count() &&
        vbl() - g_glist_seen <= 2)
        c->r[4] = (uint32_t)g_glist_pick;
    orig(c);
}

int gt_garage_car_index() {
    int i = mem_r16(GCAR_IDX);
    return i >= 0 && i < garage_count() ? i : -1;
}

// ---- the pad -------------------------------------------------------------------------------

// The pad as the game is about to read it (active-low bytes lo, hi). True when it is all ours.
bool gt_garage_pad(uint8_t& lo, uint8_t& hi) {
    uint16_t down = (uint16_t)~(lo | (uint16_t)hi << 8);
    static uint16_t prev = 0;
    uint16_t edge = down & (uint16_t)~prev;
    prev = down;
    auto mask = [&] { lo = hi = 0xFF; return true; };
    if (!in_gtmenu()) {
        g_pick.open = false;
        if (g_td.state == TestDrive::CHOOSE) g_td.state = TestDrive::IDLE;
        return false;
    }
    if (g_td.state == TestDrive::LAUNCH || g_td.state == TestDrive::AWAY) return mask();   // on the way out / back
    if (g_td.state == TestDrive::REPLAY) {   // back to the car's page: Cross pressed for it
        mask();
        if (vbl() < g_td.press_until) hi = (uint8_t)~0x40;
        return true;
    }
    if (g_swallow) {
        if (!down) g_swallow = false;
        else return mask();
    }
    if (!redraw_on()) {
        g_pick.open = false;
        if (g_td.state == TestDrive::CHOOSE) g_td.state = TestDrive::IDLE;
        return false;
    }
    const FeGtPage& p = page();

    // the test drive's course choice
    if (g_td.state == TestDrive::CHOOSE) {
        int car = gt_dealer_info_entry();
        if (car < 0) { g_td.state = TestDrive::IDLE; return false; }
        if (edge & 0x3000) { g_td.state = TestDrive::IDLE; g_swallow = true; return mask(); }
        if (edge & 0x00F0) g_td.course = edge & 0x50 ? (edge & 0x10 ? 0 : 1) : (edge & 0x80 ? 0 : 1);
        if ((edge & 0x4000) && garage_count() < 100) {
            g_td.entry = (uint16_t)car;
            g_td.state = TestDrive::LAUNCH;
            g_swallow = true;
        }
        return mask();
    }
    if (g_td.state == TestDrive::IDLE && (edge & 0x8000) && gt_dealer_info_entry() >= 0) {
        g_td.state = TestDrive::CHOOSE;
        g_td.course = 0;
        g_swallow = true;
        return mask();
    }

    // an event's garage of the cars that can enter
    if (g_pick.open) {
        if (!event_page(p) || entry_link(p) != g_pick.entry) { g_pick.open = false; return false; }
        if (edge & 0x3000) { g_pick.open = false; g_swallow = true; return mask(); }
        std::vector<GCar> cars = sorted(g_sort, &g_pick.entry);
        if (int d = list_step(g_pick.l, down)) {
            int to = std::clamp(g_pick.l.cur + d, 0, std::max(0, (int)cars.size() - 1));
            if (to != g_pick.l.cur) gt_menu_se(0);
            g_pick.l.cur = to;
        }
        if (edge & 0x0400) g_sort = (g_sort + S_COUNT - 1) % S_COUNT;
        if (edge & 0x0800) g_sort = (g_sort + 1) % S_COUNT;
        if ((edge & 0x4000) && !cars.empty()) {
            const GCar& g = cars[(size_t)std::clamp(g_pick.l.cur, 0, (int)cars.size() - 1)];
            mem_w16(GARAGE_CUR, (uint16_t)g.idx);   // what CARINFO_CHANGE does (0x80011CD8)
            recent_bump(g.key);
            g_pick.open = false;
            g_swallow = true;
        }
        return mask();
    }
    if (event_page(p) && garage_count() > 0) {
        std::string entry = entry_link(p);
        const std::string* sl = sel_link();
        bool on_entry = sl && *sl == entry;
        bool bad = !gt_entry_ok(entry, car_in_use());
        if ((edge & 0x8000) || ((edge & 0x4000) && on_entry && bad && car_in_use() >= 0)) {
            g_pick = Pick();
            g_pick.open = true;
            g_pick.entry = entry;
            g_pick.event = p.name;
            g_swallow = true;
            return mask();
        }
        return false;
    }

    // the GARAGE page: up / down and the sort are ours while the list has the pointer
    if (p.name == "GARAGE" && sel_link() && *sel_link() == "LIST_GARAGE") {
        std::vector<GCar> cars = sorted(g_sort, nullptr);
        if (int d = list_step(g_glist, down)) {
            int to = std::clamp(g_glist.cur + d, 0, std::max(0, (int)cars.size() - 1));
            if (to != g_glist.cur) gt_menu_se(0);
            g_glist.cur = to;
        }
        if (edge & 0x0C00) {
            int idx = g_glist_pick;
            g_sort = (g_sort + (edge & 0x0400 ? S_COUNT - 1 : 1)) % S_COUNT;
            std::vector<GCar> again = sorted(g_sort, nullptr);   // the same car stays under the cursor
            for (size_t i = 0; i < again.size(); i++)
                if (again[i].idx == idx) g_glist.cur = (int)i;
        }
        g_glist_seen = vbl();
        if (!cars.empty()) g_glist_pick = cars[(size_t)std::clamp(g_glist.cur, 0, (int)cars.size() - 1)].idx;
        lo |= 0x50;                    // up / down: not the game's
        hi |= 0x0C;                    // L1 / R1
        return false;
    }
    return false;
}

bool gt_event_pick_open() { return g_pick.open; }
bool gt_testdrive_open() { return g_td.state == TestDrive::CHOOSE; }

#ifdef GT_HEADLESS_ONLY
void gt_garage_build(FeCanvas&, bool) {}
void gt_event_car(FeCanvas&, const std::string&, float, float, float, float) {}
void gt_event_pick_draw(FeCanvas&) {}
void gt_testdrive_draw(FeCanvas&) {}
#else
using namespace fe;

namespace {
const uint32_t GOOD = GT_AMBER_HI, BAD = rgba(214, 54, 42);

float fit(FeCanvas& c, const std::string& s, float cap, float room, int font = 0) {
    float w = c.text_w(s, cap, font);
    return w > room ? cap * room / w : cap;
}
std::string thousands(int v) {
    std::string d = std::to_string(std::max(0, v)), o;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += ',';
        o += d[i];
    }
    return o;
}
int hp_of(int ps) { return (int)std::floor(ps * 0.98632); }
int lb_of(int kg) { return (int)std::floor(kg * 2.20462); }

// The value a row shows for the sort.
std::string sort_value(const GCar& g, int sort) {
    char b[48];
    switch (sort) {
    case S_ACQUIRED: snprintf(b, sizeof b, "No. %d", g.idx + 1); return b;
    case S_MAKER: return fe_upper(maker_name(g.car.code[0]));
    case S_COUNTRY: return fe_upper(kCountry[country_of(g.car.code[0])]);
    case S_POWER: snprintf(b, sizeof b, "%d HP", hp_of(g.car.ps)); return b;
    case S_DRIVE: return g.car.drive >= 0 && g.car.drive < 4 ? kDrive[g.car.drive] : "";
    case S_WEIGHT: return thousands(lb_of(g.car.kg)) + " lb";
    }
    return "";
}

// Small GT1 rounded-square silver garage pictogram (garage.slt).
void gt1_garage_badge(FeCanvas& c, float x0, float y0, float s, uint32_t col) {
    float u = c.u, r = s * 0.16f;
    c.rrect_line(x0, y0, x0 + s, y0 + s, r, 2.2f * u, col);
    float px0 = x0 + s * 0.14f, px1 = x0 + s * 0.86f, py0 = y0 + s * 0.16f, py1 = y0 + s * 0.86f;
    // Outer portal frame
    c.rect(px0, py0, px1, py0 + s * 0.10f, col, col);
    c.rect(px0, py0, px0 + s * 0.09f, py1, col, col);
    c.rect(px1 - s * 0.09f, py0, px1, py1, col, col);
    // Rolling shutter slats
    float sx0 = px0 + s * 0.12f, sx1 = px1 - s * 0.12f;
    for (int i = 0; i < 3; i++) {
        float sy = py0 + s * (0.13f + i * 0.085f);
        c.rect(sx0, sy, sx1, sy + s * 0.055f, col, col);
    }
    // Front car silhouette under shutter
    float cx = x0 + s * 0.5f, cy1 = py1 - s * 0.02f;
    c.quad(cx - s * 0.18f, py0 + s * 0.43f, cx + s * 0.18f, py0 + s * 0.43f,
           cx + s * 0.24f, py0 + s * 0.55f, cx - s * 0.24f, py0 + s * 0.55f, col, col);
    c.rrect(cx - s * 0.26f, py0 + s * 0.53f, cx + s * 0.26f, cy1 - s * 0.07f, s * 0.04f, col, col);
    c.rect(cx - s * 0.24f, cy1 - s * 0.09f, cx - s * 0.15f, cy1, col, col);
    c.rect(cx + s * 0.15f, cy1 - s * 0.09f, cx + s * 0.24f, cy1, col, col);
    c.layer();
    c.quad(cx - s * 0.15f, py0 + s * 0.46f, cx + s * 0.15f, py0 + s * 0.46f,
           cx + s * 0.19f, py0 + s * 0.54f, cx - s * 0.19f, py0 + s * 0.54f, GT_BLACK, GT_BLACK);
    c.disc(cx - s * 0.18f, py0 + s * 0.60f, s * 0.032f, GT_BLACK, GT_BLACK);
    c.disc(cx + s * 0.18f, py0 + s * 0.60f, s * 0.032f, GT_BLACK, GT_BLACK);
    c.layer();
}

// The sort chooser: crisp GT1 amber-framed selector right-aligned against x1.
void sort_bar(FeCanvas& c, float /*x0*/, float x1, float y) {
    float u = c.u;
    c.button(6, x1 - 36 * u, y, 16 * u);
    float w = c.text_w(kSortName[g_sort], 17 * u, 1) + 40 * u;
    float nx1 = x1 - 92 * u, nx0 = nx1 - w;
    c.rect(nx0, y - 16 * u, nx1, y + 16 * u, GT_AMBER_BG, GT_AMBER_BG);
    c.box_line(nx0, y - 16 * u, nx1, y + 16 * u, 1.6f * u, GT_AMBER);
    c.layer();
    c.text(kSortName[g_sort], (nx0 + nx1) * 0.5f, y, 17 * u, GT_AMBER_HI, GT_AMBER_HI, 0, 1);
    c.tracked_text("SORT", nx0 - 16 * u, y, 14 * u, 1.5f * u, GT_AMBER, GT_AMBER, 1, 1);
}

// Authentic GT1 ochre-bordered garage table (matching used_car_list_original.jpg & garage.slt).
void draw_rows(FeCanvas& c, const std::vector<GCar>& cars, List& l, float x0, float y0, float x1, float y1, bool focus) {
    float u = c.u;
    const int VIS = 11;
    float rh = (y1 - y0) / (float)VIS;
    int n = (int)cars.size();
    l.cur = std::clamp(l.cur, 0, std::max(0, n - 1));
    if (l.cur < l.first) l.first = l.cur;
    if (l.cur >= l.first + VIS) l.first = l.cur - VIS + 1;
    l.first = std::clamp(l.first, 0, std::max(0, n - VIS));
    int use = car_in_use();

    const uint32_t OCHRE = rgba(196, 148, 36), SEL_MAROON = rgba(92, 14, 14);
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    for (int r = 0; r < VIS; r++) {
        int i = l.first + r;
        float ry0 = y0 + r * rh, ry1 = ry0 + rh, my = (ry0 + ry1) * 0.5f;
        bool sel = i < n && i == l.cur, lit = sel && focus;
        if (sel) {
            c.rect(x0 + 2 * u, ry0 + 1 * u, x1 - 2 * u, ry1 - 1 * u,
                   lit ? SEL_MAROON : rgba(54, 24, 8), lit ? SEL_MAROON : rgba(54, 24, 8));
        }
        if (r > 0) {
            uint32_t sep = (sel || (i - 1 == l.cur && i - 1 >= l.first)) ? OCHRE : rgba(120, 96, 36, 150);
            c.rect(x0 + 2 * u, ry0 - 0.8f * u, x1 - 2 * u, ry0 + 0.8f * u, sep, sep);
        }
        if (i >= n) continue;
        const GCar& g = cars[(size_t)i];
        uint32_t tc = lit ? GT_AMBER_HI : (sel ? WHITE : GT_RULE);
        uint32_t sc = lit ? rgba(242, 206, 120) : GT_SILVER;
        float tx = x0 + 18 * u;
        if (g.car.logo) {
            c.layer();
            c.logo(g.car.logo, tx + 15 * u, my, 25 * u);
            tx += 42 * u;
        }
        c.layer();
        std::string v = sort_value(g, g_sort);
        float vw = v.empty() ? 0 : c.text_w(v, 17 * u, 1) + 26 * u;
        float badge = g.idx == use ? c.text_w("My Car", 14 * u, 0) + 28 * u : 0;
        float room = x1 - 20 * u - vw - badge - tx;
        float nroom = g.car.grade.empty() ? room : room * 0.76f;
        float w = c.text(g.car.name, tx, my, fit(c, g.car.name, 21 * u, nroom, 1), tc, tc, -1, 1);
        if (!g.car.grade.empty()) {
            c.text(g.car.grade, tx + w + 10 * u, my + 1 * u,
                   fit(c, g.car.grade, 15 * u, std::max(10.0f, room - w - 10 * u), 1), sc, sc, -1, 1);
        }
        float rx = x1 - 18 * u;
        if (!v.empty()) {
            c.text(v, rx, my, 17 * u, lit ? GT_AMBER_HI : GT_SILVER, lit ? GT_AMBER_HI : GT_SILVER, 1, 1);
            rx -= vw;
        }
        if (g.idx == use) {
            float bw = badge - 10 * u, bx = rx - bw;
            c.rrect(bx, my - 12 * u, bx + bw, my + 12 * u, 3.5f * u, GT_AMBER, GT_AMBER);
            c.layer();
            c.text("My Car", bx + bw * 0.5f, my, 14 * u, GT_BLACK, GT_BLACK, 0, 0);
        }
    }
    c.box_line(x0, y0, x1, y1, 2.4f * u, OCHRE);
    c.arrows((x0 + x1) * 0.5f, y0 - 12 * u, y1 + 12 * u, l.first > 0, l.first + VIS < n);
}

// Selected car specification card: pitch-black #000000 with GT1 amber wireframe.
void car_panel(FeCanvas& c, const GCar* g, float x0, float y0, float x1, float y1, uint32_t /*accent*/, uint32_t /*accent_d*/, bool /*solid*/ = false) {
    float u = c.u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.0f * u, GT_AMBER);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
    if (!g) return;
    float tx = x0 + 34 * u, w = x1 - x0 - 68 * u;
    float pw = w, ph = pw * 264.0f / 560.0f;
    c.layer();
    c.image("car_" + g->car.code, tx, y0 + 24 * u, tx + pw, y0 + 24 * u + ph);
    float ty = y0 + 52 * u + ph;
    if (g->car.logo) {
        c.layer();
        c.logo(g->car.logo, x1 - 62 * u, ty + 14 * u, 48 * u);
    }
    c.layer();
    float nroom = w - (g->car.logo ? 72 * u : 0);
    std::vector<std::string> clines = c.text_w(g->car.name, 24 * u, 1) > nroom
                                          ? fe_wrap(g->car.name, 23 * u, nroom)
                                          : std::vector<std::string>{g->car.name};
    float extra = 0.0f;
    if (clines.size() <= 1) {
        c.text(g->car.name, tx, ty, fit(c, g->car.name, 28 * u, nroom, 1), WHITE, WHITE, -1, 1);
    } else {
        if (clines.size() > 2) {
            for (size_t k = 2; k < clines.size(); k++) clines[1] += " " + clines[k];
            clines.resize(2);
        }
        c.text(clines[0], tx, ty - 4 * u, fit(c, clines[0], 23 * u, nroom, 1), WHITE, WHITE, -1, 1);
        c.text(clines[1], tx, ty + 22 * u, fit(c, clines[1], 23 * u, nroom, 1), WHITE, WHITE, -1, 1);
        extra = 22 * u;
    }
    c.text(g->car.grade, tx, ty + 34 * u + extra, fit(c, g->car.grade, 18 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.rect(tx, ty + 58 * u + extra, x1 - 34 * u, ty + 59.5f * u + extra, GT_AMBER_DIM, GT_AMBER_DIM);
    float sy = ty + 88 * u + extra;
    char b[48];
    c.stat(tx, x1 - 34 * u, sy, "MANUFACTURER", fe_upper(maker_name(g->car.code[0])), 19 * u);
    c.stat(tx, x1 - 34 * u, sy + 42 * u, "COUNTRY", fe_upper(kCountry[country_of(g->car.code[0])]), 19 * u);
    c.stat(tx, x1 - 34 * u, sy + 84 * u, "DRIVETRAIN", g->car.drive >= 0 && g->car.drive < 4 ? kDrive[g->car.drive] : "-", 19 * u);
    snprintf(b, sizeof b, "%d HP", hp_of(g->car.ps));
    c.stat(tx, x1 - 34 * u, sy + 126 * u, "POWER", b, 19 * u);
    c.stat(tx, x1 - 34 * u, sy + 168 * u, "WEIGHT", thousands(lb_of(g->car.kg)) + " lb", 19 * u);
    if (sy + 232 * u < y1 && g->idx == car_in_use()) {
        c.rrect(tx, std::min(y1 - 52 * u, sy + 206 * u), tx + 110 * u, std::min(y1 - 24 * u, sy + 234 * u), 4 * u, GT_AMBER, GT_AMBER);
        c.layer();
        c.text("My Car", tx + 55 * u, std::min(y1 - 38 * u, sy + 220 * u), 16 * u, GT_BLACK, GT_BLACK, 0, 0);
        c.text("CURRENTLY IN USE", tx + 126 * u, std::min(y1 - 38 * u, sy + 220 * u), 16 * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    }
}
}  // namespace

// The GARAGE page: the cars in the chosen order, the one under the cursor at the right.
void gt_garage_build(FeCanvas& c, bool on_list) {
    float u = c.u;
    std::vector<GCar> cars = sorted(g_sort, nullptr);
    // back on the page after a while: the cursor on the car in use
    static uint64_t last_drawn = 0;
    if (vbl() - last_drawn > 30) {
        g_glist.cur = 0;
        for (size_t i = 0; i < cars.size(); i++)
            if (cars[i].idx == car_in_use()) g_glist.cur = (int)i;
        g_glist.first = 0;
    }
    last_drawn = vbl();
    g_glist_seen = vbl();
    float x0 = c.X0 + 256 * u, x1 = c.X0 + 1210 * u, y0 = 148 * u, y1 = 900 * u;
    // Authentic GT1 GARAGE header lockup (garage.slt): rounded-square garage badge + bold GARAGE + count + sort bar
    gt1_garage_badge(c, x0, y0, 62 * u, GT_RULE);
    float gw = c.tracked_text("GARAGE", x0 + 78 * u, y0 + 31 * u, 48 * u, 2.0f * u, GT_RULE, GT_RULE, -1, 1);
    char cnt[32];
    snprintf(cnt, sizeof cnt, "%d / 100 CARS", garage_count());
    c.text(cnt, x0 + 78 * u + gw + 26 * u, y0 + 35 * u, 16 * u, GT_SILVER, GT_SILVER, -1, 1);
    sort_bar(c, x1 - 410 * u, x1, y0 + 33 * u);

    const GCar* sel = nullptr;
    if (!cars.empty()) {
        draw_rows(c, cars, g_glist, x0, y0 + 84 * u, x1, y1, on_list);
        sel = &cars[(size_t)g_glist.cur];
        g_glist_pick = sel->idx;
    } else {
        c.rect(x0, y0 + 84 * u, x1, y1, GT_BLACK, GT_BLACK);
        c.box_line(x0, y0 + 84 * u, x1, y1, 2.0f * u, GT_AMBER_DIM);
        c.text("No cars in garage. Purchase a car from a dealer first.", x0 + 36 * u, y0 + 148 * u, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
    }
    car_panel(c, sel, x1 + 36 * u, y0 + 84 * u, c.X1 - 88 * u, y1, GT_AMBER, GT_AMBER_DIM);
    c.footer({{3, "Choose"}, {0, "Inspect Car"}, {6, "Sort"}, {1, "Back"}});
}

// An event's card for the car in use: can it enter, and why not.
void gt_event_car(FeCanvas& c, const std::string& entry, float x0, float y0, float x1, float y1) {
    float u = c.u;
    int use = car_in_use();
    FeGtCar car = use >= 0 && use < garage_count() ? fe_gt_car(mem_r16(entry_at(use)) & 0xFFF) : FeGtCar();
    std::string why;
    bool ok = car.ok && gt_entry_ok(entry, use, &why);
    uint32_t border = ok ? GT_AMBER_DIM : BAD, bar = ok ? GT_AMBER : BAD;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, border);
    c.rect(x0, y0, x0 + 6 * u, y1, bar, bar);

    float tx = x0 + 28 * u, my = (y0 + y1) * 0.5f;
    c.tracked_text("CURRENT MACHINE", tx, y0 + 28 * u, 14 * u, 1.5f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float rx = x1 - 24 * u;
    const char* verdict = !car.ok ? "NO CAR" : ok ? "ELIGIBLE" : "NOT ELIGIBLE";
    float vw = c.text_w(verdict, 14 * u, 1) + 42 * u, vx = rx - vw;
    c.rrect(vx, y0 + 14 * u, rx, y0 + 42 * u, 4 * u, ok ? GT_AMBER : BAD, ok ? GT_AMBER : BAD);
    c.layer();
    uint32_t vc = ok ? GT_BLACK : WHITE;
    if (ok) {
        c.line(vx + 13 * u, y0 + 28 * u, vx + 18 * u, y0 + 33 * u, 2.5f * u, vc);
        c.line(vx + 18 * u, y0 + 33 * u, vx + 26 * u, y0 + 22 * u, 2.5f * u, vc);
    } else {
        c.line(vx + 13 * u, y0 + 22 * u, vx + 24 * u, y0 + 34 * u, 2.5f * u, vc);
        c.line(vx + 13 * u, y0 + 34 * u, vx + 24 * u, y0 + 22 * u, 2.5f * u, vc);
    }
    c.text(verdict, vx + 32 * u, y0 + 28 * u, 14 * u, vc, vc, -1, 1);

    if (car.ok) {
        float ny = my + 8 * u;
        if (car.logo) {
            c.layer();
            c.logo(car.logo, tx + 20 * u, ny + 8 * u, 34 * u);
            c.layer();
            tx += 52 * u;
        }
        c.text(car.name, tx, ny - 2 * u, fit(c, car.name, 23 * u, x1 - 24 * u - tx, 1), WHITE, WHITE, -1, 1);
        std::string sub = car.grade;
        if (!ok) {
            const char* d = car.drive >= 0 && car.drive < 4 ? kDrive[car.drive] : "";
            std::string k = entry_rule_short(entry);
            bool drive_rule = k.find("FF") != std::string::npos || k.find("FR") != std::string::npos || k.find("4WD") != std::string::npos;
            bool land_rule = k.find("Japanese") != std::string::npos || k.find("British /") != std::string::npos;
            std::string is = drive_rule ? std::string(d) + "  /  " : land_rule ? fe_upper(kCountry[country_of(car.code[0])]) + "  /  " : "";
            sub = is + k;
        }
        c.text(sub, tx, ny + 26 * u, fit(c, sub, 16 * u, x1 - 24 * u - tx, 1), ok ? GT_SILVER : BAD, ok ? GT_SILVER : BAD, -1, 1);
    } else {
        c.text("Purchase a car at a dealer to enter races.", tx, my + 12 * u, 19 * u, GT_SILVER, GT_SILVER, -1, 1);
    }
}

// The garage for an event: only the cars that can enter it.
void gt_event_pick_draw(FeCanvas& c) {
    if (!g_pick.open) return;
    float u = c.u;
    c.layer();
    c.rect(c.X0 - 2000 * u, -c.OY, c.X1 + 2000 * u, c.H + c.OY, rgba(0, 0, 0, 232), rgba(0, 0, 0, 244));
    std::vector<GCar> cars = sorted(g_sort, &g_pick.entry);
    float x0 = c.X0 + 180 * u, x1 = c.X0 + 1160 * u, y0 = 156 * u, y1 = 916 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.4f * u, GT_AMBER);
    c.rect(x0, y0, x1, y0 + 5 * u, GT_AMBER, GT_AMBER);
    c.layer();
    gt1_garage_badge(c, x0 + 30 * u, y0 + 22 * u, 48 * u, GT_RULE);
    c.tracked_text("ELIGIBLE GARAGE", x0 + 92 * u, y0 + 46 * u, 30 * u, 1.5f * u, WHITE, WHITE, -1, 1);
    std::string rule = gt_entry_rule(g_pick.entry);
    char b[64];
    snprintf(b, sizeof b, cars.size() == 1 ? "1 CAR ELIGIBLE" : "%d CARS ELIGIBLE", (int)cars.size());
    c.text(b, x0 + 30 * u, y0 + 92 * u, 15 * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    if (!rule.empty()) c.text(rule, x0 + 30 * u + c.text_w(b, 15 * u, 1) + 22 * u, y0 + 92 * u, 15 * u, GT_SILVER, GT_SILVER, -1, 1);
    sort_bar(c, x1 - 430 * u, x1 - 24 * u, y0 + 46 * u);
    const GCar* sel = nullptr;
    if (!cars.empty()) {
        draw_rows(c, cars, g_pick.l, x0 + 24 * u, y0 + 124 * u, x1 - 24 * u, y1 - 24 * u, true);
        sel = &cars[(size_t)g_pick.l.cur];
    } else {
        float ty = y0 + 180 * u;
        for (const std::string& l : fe_wrap("None of your cars meet the entry regulations. Purchase an eligible car from a dealer: " + rule + ".",
                                            22 * u, x1 - x0 - 68 * u)) {
            c.text(l, x0 + 34 * u, ty, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
            ty += 36 * u;
        }
    }
    if (sel) car_panel(c, sel, x1 + 28 * u, y0, c.X1 - 96 * u, y1, GT_AMBER, GT_AMBER_DIM, true);
    if (cars.empty()) c.footer({{1, "Back"}});
    else c.footer({{3, "Choose"}, {0, "Drive Car"}, {6, "Sort"}, {1, "Back"}});
}

// The test drive's course choice over a dealer's car page.
void gt_testdrive_draw(FeCanvas& c) {
    if (g_td.state != TestDrive::CHOOSE && g_td.state != TestDrive::LAUNCH) return;
    float u = c.u;
    c.layer();
    c.rect(c.X0 - 2000 * u, -c.OY, c.X1 + 2000 * u, c.H + c.OY, rgba(0, 0, 0, 232), rgba(0, 0, 0, 244));
    FeGtCar car = fe_gt_car(gt_dealer_info_entry() & 0xFFF);
    float x0 = c.X0 + 340 * u, x1 = c.X1 - 340 * u, y0 = 216 * u, y1 = 884 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.5f * u, GT_AMBER);
    c.box_line(x0 + 6 * u, y0 + 6 * u, x1 - 6 * u, y1 - 6 * u, 1.0f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x1, y0 + 5 * u, GT_AMBER_HI, GT_AMBER_HI);
    c.layer();
    c.tracked_text("DEALER TEST DRIVE", x0 + 40 * u, y0 + 48 * u, 16 * u, 2.0f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    if (car.ok) c.text(car.name, x0 + 40 * u, y0 + 92 * u, fit(c, car.name, 34 * u, x1 - x0 - 80 * u, 1), WHITE, WHITE, -1, 1);
    c.text("Select a circuit for an solo evaluation run:", x0 + 40 * u, y0 + 138 * u, 19 * u, GT_SILVER, GT_SILVER, -1, 1);
    float gap = 36 * u, tw = (x1 - x0 - 80 * u - gap) * 0.5f, ty0 = y0 + 176 * u, ty1 = y1 - 96 * u;
    for (int i = 0; i < 2; i++) {
        bool sel = g_td.course == i;
        float a = x0 + 40 * u + i * (tw + gap);
        c.rect(a, ty0, a + tw, ty1, sel ? GT_AMBER_BG : GT_BLACK, sel ? rgba(16, 9, 0, 225) : GT_BLACK);
        c.box_line(a, ty0, a + tw, ty1, sel ? 3.8f * u : 1.8f * u, sel ? GT_AMBER_HI : GT_AMBER_DIM);
        if (sel) c.box_line(a + 7 * u, ty0 + 7 * u, a + tw - 7 * u, ty1 - 7 * u, 1.0f * u, rgba(255, 186, 32, 110));
        fe_course_map(c, kTdFile[i], a + 30 * u, ty0 + 24 * u, a + tw - 30 * u, ty1 - 76 * u, !sel);
        c.layer();
        c.text(kTdName[i], a + tw * 0.5f, ty1 - 38 * u, 22 * u, sel ? GT_AMBER_HI : WHITE, sel ? GT_AMBER_HI : WHITE, 0, 1);
    }
    const char* note = garage_count() >= 100 ? "Your garage is full: sell a car to make room for a test drive."
                                             : "Evaluation run only: no credits spent, no day elapsed, no records altered.";
    c.text(note, (x0 + x1) * 0.5f, y1 - 44 * u, 17 * u, GT_SILVER, GT_SILVER, 0, 1);
    c.footer({{2, "Choose"}, {0, "Start Test Drive"}, {1, "Cancel"}});
}
#endif
