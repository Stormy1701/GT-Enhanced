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
const uint32_t INK = rgba(16, 18, 24), HOME_C = rgba(40, 110, 255), HOME_D = rgba(20, 60, 170), GOOD = rgba(80, 210, 120),
               GOOD_D = rgba(40, 150, 80), BAD = rgba(255, 90, 80), BAD_D = rgba(190, 40, 34);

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

// The sort chooser: "< SORT: RECENTLY USED >" with the shoulder buttons.
void sort_bar(FeCanvas& c, float x0, float x1, float y) {
    float u = c.u;
    c.text("SORT", x0, y, 15 * u, DIM, DIM, -1, 1);
    float nx = x0 + c.text_w("SORT", 15 * u, 1) + 18 * u;
    float w = c.text_w(kSortName[g_sort], 19 * u, 1) + 60 * u;
    c.slant(nx, y - 18 * u, nx + w, y + 18 * u, 6 * u, rgba(40, 110, 255, 90), rgba(20, 60, 170, 90));
    c.layer();
    c.text(kSortName[g_sort], nx + 30 * u, y, 19 * u, WHITE, WHITE, -1, 1);
    c.button(6, x1 - 40 * u, y, 17 * u);
}

// The list: rows of cars from `first`, the cursor's row lit.
void draw_rows(FeCanvas& c, const std::vector<GCar>& cars, List& l, float x0, float y0, float x1, float y1, bool focus) {
    float u = c.u, rh = 54 * u, gap = 4 * u;
    int fit_rows = std::max(1, (int)((y1 - y0 + gap) / (rh + gap)));
    int n = (int)cars.size();
    l.cur = std::clamp(l.cur, 0, std::max(0, n - 1));
    if (l.cur < l.first) l.first = l.cur;
    if (l.cur >= l.first + fit_rows) l.first = l.cur - fit_rows + 1;
    l.first = std::clamp(l.first, 0, std::max(0, n - fit_rows));
    int use = car_in_use();
    float ry = y0;
    for (int i = l.first; i < n && i < l.first + fit_rows; i++, ry += rh + gap) {
        const GCar& g = cars[(size_t)i];
        bool sel = i == l.cur, lit = sel && focus;
        float sx = sel ? 14 * u : 0;
        c.card(x0 + sx, ry, x1, ry + rh, lit, false, HOME_C);
        uint32_t tc = lit ? INK : WHITE, sc = lit ? rgba(60, 64, 76) : DIM;
        float my = ry + rh * 0.5f, tx = x0 + 50 * u + sx;
        if (g.car.logo) {
            c.layer();
            c.logo(g.car.logo, tx + 16 * u, my, 28 * u);
            tx += 46 * u;
        }
        c.layer();
        std::string v = sort_value(g, g_sort);
        float vw = v.empty() ? 0 : c.text_w(v, 18 * u, 1) + 30 * u;
        float badge = g.idx == use ? c.text_w("IN USE", 14 * u, 1) + 34 * u : 0;
        float room = x1 - 30 * u - vw - badge - tx;
        float w = c.text(g.car.name, tx, my, fit(c, g.car.name, 22 * u, room * 0.72f), tc, tc, -1, 1);
        c.text(g.car.grade, tx + w + 12 * u, my + 1 * u, fit(c, g.car.grade, 16 * u, std::max(10.0f, room - w - 12 * u), 1), sc, sc, -1, 1);
        float rx = x1 - 30 * u;
        if (!v.empty()) {
            c.text(v, rx, my, 18 * u, lit ? INK : SOFT, lit ? INK : SOFT, 1, 1);
            rx -= vw;
        }
        if (g.idx == use) {
            float bw = badge - 14 * u, bx = rx - bw;
            c.slant(bx, my - 13 * u, bx + bw, my + 13 * u, 5 * u, HOME_C, HOME_D);
            c.layer();
            c.text("IN USE", bx + bw * 0.5f + 2 * u, my, 14 * u, WHITE, WHITE, 0, 1);
        }
    }
    auto chevron = [&](float cx, float yy, int d) {
        c.quad(cx - 16 * u, yy, cx, yy + d * 12 * u, cx + 16 * u, yy, cx, yy + d * 6 * u, SOFT, SOFT);
    };
    if (l.first > 0) chevron((x0 + x1) * 0.5f, y0 - 10 * u, -1);
    if (l.first + fit_rows < n) chevron((x0 + x1) * 0.5f, y1 + 14 * u, 1);
}

// A car's panel: its picture, emblem, name and numbers.
void car_panel(FeCanvas& c, const GCar* g, float x0, float y0, float x1, float y1, uint32_t accent, uint32_t accent_d, bool solid = false) {
    float u = c.u;
    c.slant(x0, y0, x1, y1, 0, solid ? rgba(14, 16, 22, 248) : PANEL, solid ? rgba(6, 7, 10, 252) : PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, accent, accent_d);
    if (!g) return;
    float tx = x0 + 40 * u, w = x1 - x0 - 80 * u;
    float pw = w, ph = pw * 264.0f / 560.0f;
    c.disc((x0 + x1) * 0.5f, y0 + 30 * u + ph * 0.9f, pw * 0.42f, rgba(255, 255, 255, 22), rgba(255, 255, 255, 0));
    c.layer();
    c.image("car_" + g->car.code, tx, y0 + 30 * u, tx + pw, y0 + 30 * u + ph);
    float ty = y0 + 60 * u + ph;
    if (g->car.logo) {
        c.layer();
        c.logo(g->car.logo, x1 - 70 * u, ty + 14 * u, 52 * u);
    }
    c.layer();
    c.text(g->car.name, tx, ty, fit(c, g->car.name, 32 * u, w - 100 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text(g->car.grade, tx, ty + 40 * u, fit(c, g->car.grade, 20 * u, w - 100 * u, 1), SOFT, SOFT, -1, 1);
    float sy = ty + 96 * u;
    char b[48];
    c.stat(tx, x1 - 40 * u, sy, "MANUFACTURER", fe_upper(maker_name(g->car.code[0])), 20 * u);
    c.stat(tx, x1 - 40 * u, sy + 44 * u, "COUNTRY", fe_upper(kCountry[country_of(g->car.code[0])]), 20 * u);
    c.stat(tx, x1 - 40 * u, sy + 88 * u, "POWERTRAIN", g->car.drive >= 0 && g->car.drive < 4 ? kDrive[g->car.drive] : "-", 20 * u);
    snprintf(b, sizeof b, "%d HP", hp_of(g->car.ps));
    c.stat(tx, x1 - 40 * u, sy + 132 * u, "POWER", b, 20 * u);
    c.stat(tx, x1 - 40 * u, sy + 176 * u, "WEIGHT", thousands(lb_of(g->car.kg)) + " lb", 20 * u);
    if (sy + 250 * u < y1 && g->idx == car_in_use())
        c.text("The car you drive now", tx, std::min(y1 - 36 * u, sy + 236 * u), 19 * u, rgba(120, 170, 255), rgba(120, 170, 255), -1, 1);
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
    float x0 = c.X0 + 300 * u, x1 = c.X0 + 1200 * u, y0 = 236 * u, y1 = 900 * u;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, HOME_C, HOME_D);
    char cnt[32];
    snprintf(cnt, sizeof cnt, "%d / 100", garage_count());
    c.text("YOUR CARS", x0 + 40 * u, y0 + 40 * u, 16 * u, DIM, DIM, -1, 1);
    c.text(cnt, x0 + 40 * u + c.text_w("YOUR CARS", 16 * u, 1) + 20 * u, y0 + 40 * u, 16 * u, SOFT, SOFT, -1, 1);
    sort_bar(c, x0 + 330 * u, x1 - 20 * u, y0 + 40 * u);
    const GCar* sel = nullptr;
    if (!cars.empty()) {
        draw_rows(c, cars, g_glist, x0 + 20 * u, y0 + 84 * u, x1 - 20 * u, y1 - 24 * u, on_list);
        sel = &cars[(size_t)g_glist.cur];
        g_glist_pick = sel->idx;
    } else {
        c.text("No cars yet: buy one at a dealer.", x0 + 40 * u, y0 + 130 * u, 24 * u, SOFT, SOFT, -1, 1);
    }
    car_panel(c, sel, x1 + 40 * u, y0, c.X1 - 96 * u, y1, HOME_C, HOME_D);
    c.footer({{3, "Choose"}, {0, "Look at the car"}, {6, "Sort"}, {1, "Back"}});
}

// An event's card for the car in use: can it enter, and why not.
void gt_event_car(FeCanvas& c, const std::string& entry, float x0, float y0, float x1, float y1) {
    float u = c.u;
    int use = car_in_use();
    FeGtCar car = use >= 0 && use < garage_count() ? fe_gt_car(mem_r16(entry_at(use)) & 0xFFF) : FeGtCar();
    std::string why;
    bool ok = car.ok && gt_entry_ok(entry, use, &why);
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x0 + 8 * u, y1, ok ? GOOD : BAD, ok ? GOOD_D : BAD_D);
    float tx = x0 + 36 * u, my = (y0 + y1) * 0.5f;
    c.text("YOUR CAR", tx, y0 + 30 * u, 15 * u, DIM, DIM, -1, 1);
    float rx = x1 - 30 * u;
    // the verdict chip
    const char* verdict = !car.ok ? "NO CAR" : ok ? "ELIGIBLE" : "NOT ELIGIBLE";
    float vw = c.text_w(verdict, 16 * u, 1) + 56 * u, vx = rx - vw;
    c.slant(vx, y0 + 16 * u, rx, y0 + 46 * u, 6 * u, ok ? GOOD : BAD, ok ? GOOD_D : BAD_D);
    c.layer();
    if (ok) {   // a tick
        c.line(vx + 18 * u, y0 + 31 * u, vx + 24 * u, y0 + 37 * u, 3 * u, WHITE);
        c.line(vx + 24 * u, y0 + 37 * u, vx + 34 * u, y0 + 25 * u, 3 * u, WHITE);
    } else {    // a cross
        c.line(vx + 18 * u, y0 + 24 * u, vx + 32 * u, y0 + 38 * u, 3 * u, WHITE);
        c.line(vx + 18 * u, y0 + 38 * u, vx + 32 * u, y0 + 24 * u, 3 * u, WHITE);
    }
    c.text(verdict, vx + 42 * u, y0 + 31 * u, 16 * u, WHITE, WHITE, -1, 1);
    if (car.ok) {
        float ny = my + 4 * u;
        if (car.logo) {
            c.layer();
            c.logo(car.logo, tx + 26 * u, ny + 8 * u, 40 * u);
            c.layer();
            tx += 66 * u;
        }
        c.text(car.name, tx, ny, fit(c, car.name, 26 * u, x1 - 30 * u - tx), WHITE, rgba(210, 218, 234), -1, 0, 0, 1.5f * u);
        std::string sub = car.grade;
        if (!ok) {   // what the car is, against what the event wants
            const char* d = car.drive >= 0 && car.drive < 4 ? kDrive[car.drive] : "";
            std::string k = entry_rule_short(entry);
            bool drive_rule = k.find("FF") != std::string::npos || k.find("FR") != std::string::npos || k.find("4WD") != std::string::npos;
            bool land_rule = k.find("Japanese") != std::string::npos || k.find("British /") != std::string::npos;
            std::string is = drive_rule ? std::string(d) + "  /  " : land_rule ? fe_upper(kCountry[country_of(car.code[0])]) + "  /  " : "";
            sub = is + k;
        }
        c.text(sub, tx, ny + 30 * u, fit(c, sub, 17 * u, x1 - 30 * u - tx, 1), ok ? SOFT : rgba(255, 170, 160), ok ? SOFT : rgba(255, 170, 160), -1, 1);
    } else {
        c.text("Buy a car at a dealer to race.", tx, my + 10 * u, 20 * u, SOFT, SOFT, -1, 1);
    }
}

// The garage for an event: only the cars that can enter it.
void gt_event_pick_draw(FeCanvas& c) {
    if (!g_pick.open) return;
    float u = c.u;
    c.layer();   // over everything the page drew (its text too)
    c.rect(c.X0 - 2000 * u, -c.OY, c.X1 + 2000 * u, c.H + c.OY, rgba(0, 0, 0, 215), rgba(0, 0, 0, 235));
    std::vector<GCar> cars = sorted(g_sort, &g_pick.entry);
    float x0 = c.X0 + 220 * u, x1 = c.X0 + 1180 * u, y0 = 190 * u, y1 = 920 * u;
    c.slant(x0, y0, x1, y1, 0, rgba(14, 16, 22, 246), rgba(6, 7, 10, 250), 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, HOME_C, HOME_D);
    c.layer();
    c.text("GARAGE", x0 + 40 * u, y0 + 52 * u, 34 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    std::string rule = gt_entry_rule(g_pick.entry);
    char b[64];
    snprintf(b, sizeof b, cars.size() == 1 ? "1 CAR CAN ENTER" : "%d CARS CAN ENTER", (int)cars.size());
    c.text(b, x0 + 40 * u, y0 + 96 * u, 16 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    if (!rule.empty()) c.text(rule, x0 + 40 * u + c.text_w(b, 16 * u, 1) + 24 * u, y0 + 96 * u, 16 * u, SOFT, SOFT, -1, 1);
    sort_bar(c, x1 - 470 * u, x1 - 20 * u, y0 + 52 * u);
    const GCar* sel = nullptr;
    if (!cars.empty()) {
        draw_rows(c, cars, g_pick.l, x0 + 20 * u, y0 + 140 * u, x1 - 20 * u, y1 - 30 * u, true);
        sel = &cars[(size_t)g_pick.l.cur];
    } else {
        float ty = y0 + 190 * u;
        for (const std::string& l : fe_wrap("None of your cars can enter this event. Buy one that can at a dealer: " + rule + ".", 24 * u,
                                            x1 - x0 - 80 * u)) {
            c.text(l, x0 + 40 * u, ty, 24 * u, SOFT, SOFT, -1, 1);
            ty += 38 * u;
        }
    }
    if (sel) car_panel(c, sel, x1 + 30 * u, y0, c.X1 - 120 * u, y1, HOME_C, HOME_D, true);
    if (cars.empty()) c.footer({{1, "Back"}});
    else c.footer({{3, "Choose"}, {0, "Drive this car"}, {6, "Sort"}, {1, "Back"}});
}

// The test drive's course choice over a dealer's car page.
void gt_testdrive_draw(FeCanvas& c) {
    if (g_td.state != TestDrive::CHOOSE && g_td.state != TestDrive::LAUNCH) return;
    float u = c.u;
    c.layer();   // over everything the page drew (its text too)
    c.rect(c.X0 - 2000 * u, -c.OY, c.X1 + 2000 * u, c.H + c.OY, rgba(0, 0, 0, 215), rgba(0, 0, 0, 235));
    FeGtCar car = fe_gt_car(gt_dealer_info_entry() & 0xFFF);
    float x0 = c.X0 + 360 * u, x1 = c.X1 - 360 * u, y0 = 230 * u, y1 = 880 * u;
    c.slant(x0, y0, x1, y1, 0, rgba(14, 16, 22, 246), rgba(6, 7, 10, 250), 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, ACCENT, ACCENT_D);
    c.layer();
    c.text("TEST DRIVE", x0 + 40 * u, y0 + 52 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    if (car.ok) c.text(car.name, x0 + 40 * u, y0 + 100 * u, fit(c, car.name, 36 * u, x1 - x0 - 80 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text("Choose a course: a time trial in this car, alone on the track.", x0 + 40 * u, y0 + 150 * u, 20 * u, SOFT, SOFT, -1, 1);
    float gap = 40 * u, tw = (x1 - x0 - 80 * u - gap) * 0.5f, ty0 = y0 + 190 * u, ty1 = y1 - 110 * u;
    for (int i = 0; i < 2; i++) {
        bool sel = g_td.course == i;
        float a = x0 + 40 * u + i * (tw + gap);
        if (sel) {
            float p = 0.5f + 0.5f * (float)std::sin((double)c.t / 60.0 * 4.0);
            c.rrect(a - 10 * u, ty0 - 10 * u, a + tw + 10 * u, ty1 + 10 * u, 22 * u, rgba(255, 112, 28, (int)(50 + 40 * p)), rgba(255, 112, 28, 16));
            c.rrect(a - 3 * u, ty0 - 3 * u, a + tw + 3 * u, ty1 + 3 * u, 17 * u, ACCENT, ACCENT_D);
        }
        c.rrect(a, ty0, a + tw, ty1, 14 * u, sel ? rgba(26, 29, 38, 248) : PANEL, sel ? rgba(10, 11, 16, 250) : PANEL_D);
        fe_course_map(c, kTdFile[i], a + 30 * u, ty0 + 24 * u, a + tw - 30 * u, ty1 - 80 * u, !sel);
        c.layer();
        c.text(kTdName[i], a + tw * 0.5f, ty1 - 44 * u, 24 * u, sel ? WHITE : SOFT, sel ? WHITE : SOFT, 0, 1);
    }
    const char* note = garage_count() >= 100 ? "Your garage is full: make room for the test car first."
                                             : "Nothing is kept: no record, no day goes by, the car goes back to the dealer.";
    c.text(note, (x0 + x1) * 0.5f, y1 - 50 * u, 18 * u, DIM, DIM, 0, 1);
    c.footer({{2, "Choose"}, {0, "Drive"}, {1, "Cancel"}});
}
#endif
