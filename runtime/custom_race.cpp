// Custom Race: any car on any course, with its own lap count, tyre wear and
// opponents picked to suit the car.
//
// Front end (GTOS). The Arcade Mode menu (0x8004E1A4: +0 count, +1 cursor,
// +4 items; items 8 bytes {flags, label}, the labels plain text) gets a
// seventh item, "Custom Race", from an item array in extension RAM. Its input
// (0x80022AF0 (menu, pad) -> item, -1 nothing, -2 back) is read by
// 0x80019BB4, which runs the item's action; picking ours returns -1 and opens
// the runtime's Custom Race screen (car, course, laps, tyre wear, difficulty,
// transmission; the game waits meanwhile). Start returns Single Race (0) on
// the next call, and the runtime presses Cross through the screens that
// follow (difficulty, manufacturer, car, style, transmission, course) behind
// a "starting" card; everything they set is replaced in GTMAIN.
//
// Race (GTMAIN). The set-up block 0x800CB824 (part of the save data that
// comes from GTOS through SPU RAM, read by 0x80069F1C): +1 race mode (0
// single race), +5 difficulty (0..2), +6 u16 player car id, +8 colour,
// +10 transmission (0 AT, 1 MT), +12 u16 car id again. The course goes
// through arcade_courses.cpp's override (any COURSE.DAT course in a borrowed
// slot, records not kept). Laps: s16 0x800B637C (Arcade single race sets 2).
// Opponents: 0x8001F5C8 picks five codes (id | colour << 9) into 0x800B6680
// from the difficulty's pools; they are replaced by cars whose power to
// weight is closest to the player's (scaled by difficulty).
//
// Car data (GTMAIN). A car is a list of part ids (one per category) in the
// car database: 0x8001E580 (id, db, set) gives a car's list, and 0x8006BAB4
// (record out, list, db) assembles the 386-byte record the physics spec is
// built from (0x8004EFF8). In the record:
//   +49  redline / 100 rpm      +90 u16 weight, kg
//   +318 16 x u16 torque, 0.01 kgf m, at 1000 + 500 * i rpm
// (checked against the real cars: R33 GT-R 280 PS / 1530 kg, NSX 277 / 1365,
// GTO twin turbo 281 / 1710, Chaser 280 / 1470, Corvette '67 438 / 1540).
// Car names: Pascal strings by id at *(0x800C0C4C) (0 = the GT logo; a 0x7F
// first character marks a race version). Ids run 1..343; the race versions
// and LM cars have no parts of their own in this database (they all come out
// as the first car's record) and are not offered. The table is built once, the
// first time GTMAIN builds opponents (any race or demo), into
// saves/car_table.txt.
//
// Tyre wear: every car's grip (wheel +156 / +160, see gt_controls.cpp) is
// scaled by its tyres' condition, which falls with distance and with wheel
// slip; it restarts with the race clock, so replays stay exact.
#include "rt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" void gtmain_8001e580(CPU* c);
extern "C" void gtmain_8006bab4(CPU* c);
void events_freeze(CPU* c);
void events_thaw(CPU* c);

namespace {

// ---- data -------------------------------------------------------------------

constexpr int N_CARS = 344;                       // ids 1..343
constexpr uint32_t CAR_NAMES_PTR = 0x800C0C4C;
constexpr uint32_t EXT_REC = EXT_CUSTOM;          // scratch record (386 bytes)
constexpr uint32_t EXT_ITEMS = EXT_CUSTOM + 0x200;   // Arcade menu items (7 x 8 bytes)
constexpr uint32_t EXT_LABEL = EXT_CUSTOM + 0x280;

// GTOS
constexpr uint32_t OS_ARCADE_MENU = 0x8004E1A4;   // +0 count, +1 cursor, +4 items
constexpr int ARCADE_ITEMS = 6, CUSTOM_ITEM = 6;
// GTMAIN
constexpr uint32_t SETUP = 0x800CB824;
constexpr uint32_t LAPS = 0x800B637C;
constexpr uint32_t OPP_LIST = 0x800B6680;         // 5 x u16 id | colour << 9
constexpr uint32_t RACE_CLOCK = 0x80093DBC;
constexpr uint32_t CAR_LIST = 0x800B6880;
constexpr int CAR_STRIDE = 3380, MAX_CARS = 8;

struct Course { const char* file; const char* name; };
const Course kCourses[] = {
    {"testline", "High Speed Ring"},
    {"rev_testline", "High Speed Ring II"},
    {"circuit", "Grand Valley Speedway"},
    {"rev_circuit", "Grand Valley Speedway II"},
    {"short", "Grand Valley East Section"},
    {"rev_short", "Grand Valley East Section II"},
    {"autumn", "Autumn Ring"},
    {"rev_autumn", "Autumn Ring II"},
    {"mini", "Autumn Ring Mini"},
    {"rev_mini", "Autumn Ring Mini II"},
    {"test_in2", "Deep Forest Raceway"},
    {"rev_test_in2", "Deep Forest Raceway II"},
    {"mountain", "Trial Mountain Circuit"},
    {"rev_mountain", "Trial Mountain Circuit II"},
    {"highway", "Special Stage Route 5"},
    {"rev_highway", "Special Stage Route 5 II"},
    {"shortway", "Clubman Stage Route 5"},
    {"rev_shortway", "Clubman Stage Route 5 II"},
    {"outbahn", "Special Stage Route 11"},
    {"rev_outbahn", "Special Stage Route 11 II"},
    {"end", "Sunset Coast Road"},
    {"speed", "Test Course"},
};
constexpr int N_COURSES = (int)(sizeof kCourses / sizeof kCourses[0]);

struct CarInfo { std::string name; int ps = 0, kg = 0, redline = 0; bool race = false, offered = false; };
std::vector<CarInfo> g_cars;                       // by id; empty until known

struct Settings { int car = 0, course = 0, laps = 3, wear = 1, diff = 1, trans = 0; } g_set;

enum Phase { IDLE, PANEL, START, PRESSING, RACING };
Phase g_phase = IDLE;
uint64_t g_phase_vblank = 0;

std::string table_path() { return g_cfg.save_dir + "/car_table.txt"; }
std::string settings_path() { return g_cfg.save_dir + "/custom_race.ini"; }

uint64_t vblank() { return g_cpu.cycles / CYCLES_PER_FRAME; }

const char* module() {
    const char* m = nullptr;
    dispatch_lookup(0x80010000u, &m);
    return m ? m : "";
}

void mark_offered(std::vector<CarInfo>& t) {
    // the first car's record stands in for cars with no parts of their own
    const CarInfo* ref = nullptr;
    for (size_t id = 1; id < t.size(); id++)
        if (!t[id].name.empty()) { ref = &t[id]; break; }
    for (size_t id = 1; id < t.size(); id++) {
        CarInfo& c = t[id];
        bool stand_in = ref && &c != ref && c.ps == ref->ps && c.kg == ref->kg && c.redline == ref->redline;
        c.offered = !c.name.empty() && !c.race && !stand_in && c.ps > 0 && c.kg > 0;
    }
}

bool load_table() {
    if (!g_cars.empty()) return true;
    FILE* f = fopen(table_path().c_str(), "r");
    if (!f) return false;
    std::vector<CarInfo> t(N_CARS);
    char line[256];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        int id, ps, kg, red, race;
        char name[128] = "";
        if (sscanf(line, "%d %d %d %d %d %127[^\n]", &id, &ps, &kg, &red, &race, name) < 5) continue;
        if (id <= 0 || id >= N_CARS) continue;
        std::string nm = name;
        while (!nm.empty() && (nm.back() == ' ' || nm.back() == '\r')) nm.pop_back();
        t[(size_t)id] = {nm, ps, kg, red, race != 0, false};
        n++;
    }
    fclose(f);
    if (n < 100) return false;
    mark_offered(t);
    g_cars = std::move(t);
    return true;
}

std::string car_name(int id) {
    uint32_t p = mem_r32(CAR_NAMES_PTR);
    if (p < 0x80000000u || p >= 0x80200000u) return "";
    for (int i = 0; i < id; i++) p += mem_r8(p) + 1u;
    int n = mem_r8(p);
    std::string s;
    for (int i = 1; i <= n; i++) {
        char ch = (char)mem_r8(p + (uint32_t)i);
        if (!ch) break;
        s += ch;
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// Every car's record, built with the game's own functions while GTMAIN has
// the car database loaded; free of emulated time.
void build_table(CPU* c, uint32_t db, uint32_t set) {
    uint32_t r[32];
    std::copy(c->r, c->r + 32, r);
    uint32_t hi = c->hi, lo = c->lo;
    uint64_t cyc = c->cycles;
    events_freeze(c);
    std::vector<CarInfo> t(N_CARS);
    for (int id = 1; id < N_CARS; id++) {
        c->r[29] = (r[29] - 512) & ~7u;
        c->r[4] = (uint32_t)id;
        c->r[5] = db;
        c->r[6] = set;
        gtmain_8001e580(c);
        uint32_t parts = c->r[2];
        for (uint32_t k = 0; k < 386; k++) mem_w8(EXT_REC + k, 0);
        c->r[29] = (r[29] - 512) & ~7u;
        c->r[4] = EXT_REC;
        c->r[5] = parts;
        c->r[6] = db;
        gtmain_8006bab4(c);
        CarInfo& p = t[(size_t)id];
        std::string nm = car_name(id);
        p.race = !nm.empty() && (uint8_t)nm[0] == 0x7F;
        if (p.race) nm.erase(0, 1);
        p.name = nm;
        p.redline = mem_r8(EXT_REC + 49) * 100;
        p.kg = mem_r16(EXT_REC + 90);
        double best = 0;
        for (int i = 0; i < 16; i++) {
            int rpm = 1000 + 500 * i;
            if (p.redline && rpm > p.redline + 300) break;
            best = std::max(best, mem_r16(EXT_REC + 318 + 2 * (uint32_t)i) / 100.0 * rpm / 716.2);
        }
        p.ps = (int)std::lround(best);
    }
    std::copy(r, r + 32, c->r);
    c->hi = hi; c->lo = lo;
    c->cycles = cyc;
    events_thaw(c);
    if (FILE* f = fopen(table_path().c_str(), "w")) {
        fprintf(f, "; Gran Turismo cars (id ps kg redline race name), read from the game's car data\n");
        for (int id = 1; id < N_CARS; id++) {
            const CarInfo& p = t[(size_t)id];
            fprintf(f, "%d %d %d %d %d %s\n", id, p.ps, p.kg, p.redline, p.race ? 1 : 0, p.name.c_str());
        }
        fclose(f);
    }
    mark_offered(t);
    g_cars = std::move(t);
    int n = 0;
    for (const CarInfo& ci : g_cars) n += ci.offered;
    rt_log(0, "custom race: car table built (%d cars offered)", n);
}

// ---- settings ---------------------------------------------------------------

void load_settings() {
    static bool done = false;
    if (done) return;
    done = true;
    if (FILE* f = fopen(settings_path().c_str(), "r")) {
        char line[128];
        while (fgets(line, sizeof line, f)) {
            char key[32];
            int v;
            if (sscanf(line, "%31[^=]=%d", key, &v) != 2) continue;
            std::string k = key;
            if (k == "car") g_set.car = v;
            else if (k == "course") g_set.course = v;
            else if (k == "laps") g_set.laps = v;
            else if (k == "tyre_wear") g_set.wear = v;
            else if (k == "difficulty") g_set.diff = v;
            else if (k == "transmission") g_set.trans = v;
        }
        fclose(f);
    }
    g_set.course = std::clamp(g_set.course, 0, N_COURSES - 1);
    g_set.laps = std::clamp(g_set.laps, 1, 50);
    g_set.wear = std::clamp(g_set.wear, 0, 2);
    g_set.diff = std::clamp(g_set.diff, 0, 2);
    g_set.trans = std::clamp(g_set.trans, 0, 1);
}

void save_settings() {
    if (FILE* f = fopen(settings_path().c_str(), "w")) {
        fprintf(f, "car=%d\ncourse=%d\nlaps=%d\ntyre_wear=%d\ndifficulty=%d\ntransmission=%d\n", g_set.car, g_set.course,
                g_set.laps, g_set.wear, g_set.diff, g_set.trans);
        fclose(f);
    }
}

// Cars offered, in name order.
std::vector<int> offered_cars() {
    std::vector<int> v;
    for (int id = 1; id < (int)g_cars.size(); id++)
        if (g_cars[(size_t)id].offered) v.push_back(id);
    std::sort(v.begin(), v.end(), [](int a, int b) { return g_cars[(size_t)a].name < g_cars[(size_t)b].name; });
    return v;
}

bool car_ok(int id) { return id > 0 && id < (int)g_cars.size() && g_cars[(size_t)id].offered; }

// ---- opponents --------------------------------------------------------------

double pw(int id) { const CarInfo& c = g_cars[(size_t)id]; return c.kg > 0 ? (double)c.ps / c.kg : 0; }

// Five cars whose power to weight is nearest the player's (x 0.9 / 1.0 / 1.1
// by difficulty), drawn from the dozen nearest so races vary; each model once.
std::vector<int> pick_opponents() {
    std::vector<int> out;
    if (!car_ok(g_set.car)) return out;
    static const double kDiff[3] = {0.9, 1.0, 1.1};
    double target = pw(g_set.car) * kDiff[g_set.diff];
    std::vector<int> cand;
    for (int id = 1; id < (int)g_cars.size(); id++)
        if (g_cars[(size_t)id].offered && id != g_set.car && g_cars[(size_t)id].name != g_cars[(size_t)g_set.car].name)
            cand.push_back(id);
    std::sort(cand.begin(), cand.end(), [&](int a, int b) {
        return std::fabs(std::log(pw(a) / target)) < std::fabs(std::log(pw(b) / target));
    });
    if (cand.size() > 12) cand.resize(12);
    uint32_t seed = (uint32_t)(g_set.car * 2654435761u) ^ (uint32_t)(g_set.course * 40503u) ^ (uint32_t)vblank();
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (size_t i = cand.size(); i > 1; i--) std::swap(cand[i - 1], cand[rnd() % i]);
    for (int id : cand) {
        bool dup = false;
        for (int o : out) dup |= g_cars[(size_t)o].name == g_cars[(size_t)id].name;
        if (!dup) out.push_back(id);
        if (out.size() == 5) break;
    }
    return out;
}

// ---- tyre wear --------------------------------------------------------------

constexpr double TYRE_LIFE_M[3] = {0, 45000, 16000};   // metres to a fully worn set (off / normal / fast)
constexpr double WORN_GRIP = 0.78;                     // grip left on a worn-out set
struct Tyres { double wear = 0; } g_tyres[MAX_CARS];
uint32_t g_tyre_clock = 0;

double grip_of(const Tyres& t) {
    double w = std::clamp(t.wear, 0.0, 1.0);
    return 1.0 - (1.0 - WORN_GRIP) * w * (0.6 + 0.4 * w);
}

}  // namespace

// ---- GTOS: the Arcade menu item ------------------------------------------------

bool custom_race_panel_open() { return g_phase == PANEL; }

static void install_menu_item() {
    if (strcmp(module(), "gtos") != 0) return;
    if (mem_r32(OS_ARCADE_MENU + 4) == EXT_ITEMS) return;
    uint32_t items = mem_r32(OS_ARCADE_MENU + 4);
    if (mem_r8(OS_ARCADE_MENU) != ARCADE_ITEMS || items < 0x80010000u || items >= 0x80200000u) return;
    for (uint32_t i = 0; i < 8 * ARCADE_ITEMS; i += 4) mem_w32(EXT_ITEMS + i, mem_r32(items + i));
    const char* label = "Custom Race";
    for (uint32_t i = 0; i <= strlen(label); i++) mem_w8(EXT_LABEL + i, (uint8_t)label[i]);
    mem_w32(EXT_ITEMS + 8 * CUSTOM_ITEM, mem_r32(items));   // flags as Single Race
    mem_w32(EXT_ITEMS + 8 * CUSTOM_ITEM + 4, EXT_LABEL);
    mem_w32(OS_ARCADE_MENU + 4, EXT_ITEMS);
    mem_w8(OS_ARCADE_MENU, ARCADE_ITEMS + 1);
}

static void start_race() {
    save_settings();
    g_phase = START;
    g_phase_vblank = vblank();
    rt_log(0, "custom race: car %d (%s), %s, %d laps, tyre wear %d, difficulty %d, %s", g_set.car,
           car_ok(g_set.car) ? g_cars[(size_t)g_set.car].name.c_str() : "?", kCourses[g_set.course].file, g_set.laps,
           g_set.wear, g_set.diff, g_set.trans ? "MT" : "AT");
}

static void open_panel() {
    load_settings();
    load_table();
    if (!car_ok(g_set.car)) {
        std::vector<int> v = offered_cars();
        if (!v.empty()) g_set.car = v[0];
    }
    // Debug / headless: GT_CUSTOM=car,course,laps,wear,difficulty,transmission starts at once.
    if (const char* e = getenv("GT_CUSTOM")) {
        Settings s = g_set;
        sscanf(e, "%d,%d,%d,%d,%d,%d", &s.car, &s.course, &s.laps, &s.wear, &s.diff, &s.trans);
        s.course = std::clamp(s.course, 0, N_COURSES - 1);
        s.laps = std::clamp(s.laps, 1, 50);
        g_set = s;
        start_race();
        return;
    }
    g_phase = g_cfg.headless ? IDLE : PANEL;
}

// 0x80022A18 (menu): draw a menu list. The Arcade menu gets its seventh item.
extern "C" void hook_menu_draw(CPU* c, RecompFunc orig) {
    if (c->r[4] == OS_ARCADE_MENU) install_menu_item();
    orig(c);
}

// 0x80022AF0 (menu, pad) -> item picked, -1 none, -2 back.
extern "C" void hook_menu_input(CPU* c, RecompFunc orig) {
    uint32_t menu = c->r[4];
    if (menu != OS_ARCADE_MENU) { orig(c); return; }
    install_menu_item();
    if (g_phase == PANEL) { c->r[2] = (uint32_t)-1; return; }   // the game waits under our screen
    if (g_phase == START) {
        mem_w8(OS_ARCADE_MENU + 1, 0);
        c->r[2] = 0;   // Single Race
        g_phase = PRESSING;
        g_phase_vblank = vblank();
        return;
    }
    orig(c);
    if ((int32_t)c->r[2] == CUSTOM_ITEM) {
        c->r[2] = (uint32_t)-1;
        open_panel();
    }
}

// Pad buttons pressed for the player while a Custom Race starts (active low
// bits as the pad reports them; 0 = leave the pad alone). Returns true while
// the runtime drives the pad.
bool custom_race_pad(uint16_t& pressed) {
    if (g_phase != PRESSING) return false;
    uint64_t t = vblank() - g_phase_vblank;
    pressed = (t % 40) >= 20 && (t % 40) < 28 ? 0x4000 : 0;   // Cross, 8 of every 40 vblanks
    if (t > 60 * 60) g_phase = IDLE;                           // a minute without a race: give up
    return true;
}

// A new executable: GTMAIN starts the Custom Race; anything else ends it.
void custom_race_exec(const char* mod) {
    bool main = mod && strcmp(mod, "gtmain") == 0;
    if (main && (g_phase == PRESSING || g_phase == START)) {
        g_phase = RACING;
        for (Tyres& t : g_tyres) t = Tyres{};
        g_tyre_clock = 0;
    } else if (!main) {
        if (g_phase == RACING) g_phase = IDLE;
    }
}

bool custom_race_active() { return g_phase == RACING; }

// ---- GTMAIN --------------------------------------------------------------------

const char* custom_race_course() { return g_phase == RACING ? kCourses[g_set.course].file : nullptr; }

const char* custom_race_title() {
    if (g_phase != RACING) return nullptr;
    static std::string up;
    up = kCourses[g_set.course].name;
    for (char& ch : up) ch = (char)toupper((unsigned char)ch);
    return up.c_str();
}

// The save block arrived (race start, restart, results): our car, difficulty, gearbox.
void custom_race_save_loaded() {
    if (g_phase != RACING || !car_ok(g_set.car)) return;
    mem_w8(SETUP + 5, (uint8_t)g_set.diff);
    mem_w16(SETUP + 6, (uint16_t)g_set.car);
    mem_w8(SETUP + 8, 0);
    mem_w8(SETUP + 10, (uint8_t)g_set.trans);
    mem_w16(SETUP + 12, (uint16_t)g_set.car);
}

// 0x8001E8DC (db, set): the opponents' car records. The car table is built
// here the first time (any race or demo).
extern "C" void hook_opponent_records(CPU* c, RecompFunc orig) {
    if (g_cars.empty() && !load_table()) build_table(c, c->r[4], c->r[5]);
    orig(c);
}

// 0x8001F5C8 (pools, count, player car - 1, ?): pick the opponents (codes
// into 0x800B6680); called by the single race set-up 0x80025B38 and 0x800229A0.
extern "C" void hook_pick_opponents(CPU* c, RecompFunc orig) {
    int count = (int)c->r[5];
    orig(c);
    if (g_phase != RACING) return;
    std::vector<int> o = pick_opponents();
    std::string names;
    for (size_t i = 0; i < o.size() && (int)i < count; i++) {
        mem_w16(OPP_LIST + 2 * (uint32_t)i, (uint16_t)o[i]);
        names += (i ? ", " : "") + g_cars[(size_t)o[i]].name;
    }
    rt_log(0, "custom race: opponents %s", names.c_str());
}

// Once per vblank in GTMAIN: the lap count.
void custom_race_vblank() {
    if (g_phase == RACING && strcmp(module(), "gtmain") == 0) mem_w16(LAPS, (uint16_t)g_set.laps);
}

// Before each physics tick (gt_controls.cpp hook_car_dynamics): tyre wear.
void custom_race_tyres(uint32_t list, int n) {
    if (g_phase != RACING || g_set.wear == 0) return;
    uint32_t clk = mem_r32(RACE_CLOCK);
    if (clk < g_tyre_clock)   // restart or replay
        for (Tyres& t : g_tyres) t = Tyres{};
    g_tyre_clock = clk;
    if (clk == 0) return;   // on the grid
    double life = TYRE_LIFE_M[g_set.wear];
    n = std::clamp(n, 0, MAX_CARS);
    for (int i = 0; i < n; i++) {
        uint32_t car = list + CAR_STRIDE * (uint32_t)i + 40;
        Tyres& t = g_tyres[i];
        double v = std::fabs((double)(int32_t)mem_r32(car + 1724)) / 4096.0;   // m/s
        double slip = 0;
        for (int w = 0; w < 4; w++) slip += std::fabs((double)(int16_t)mem_r16(car + 180 + 68 * w)) / 4096.0;
        double lat = std::fabs((double)(int32_t)mem_r32(car + 1928)) / 4096.0;   // lateral acceleration
        // per physics tick (30 Hz): distance, worn faster by wheelspin / locking and cornering load
        double m = v / 30.0 * (1.0 + 2.5 * std::min(1.0, slip) + 0.08 * std::min(lat, 15.0));
        t.wear += m / life;
        double k = grip_of(t);
        for (int w = 0; w < 4; w++) {
            uint32_t a = car + 156 + 68 * (uint32_t)w, b = car + 160 + 68 * (uint32_t)w;
            mem_w32(a, (uint32_t)(int32_t)std::lround((int32_t)mem_r32(a) * k));
            mem_w32(b, (uint32_t)(int32_t)std::lround((int32_t)mem_r32(b) * k));
        }
    }
}

// The player's tyres in percent (100 new), or -1 without tyre wear.
int custom_race_tyre_percent() {
    if (g_phase != RACING || g_set.wear == 0 || mem_r32(RACE_CLOCK) == 0) return -1;
    return (int)std::lround(100.0 * (1.0 - std::clamp(g_tyres[0].wear, 0.0, 1.0)));
}

// ---- the Custom Race screen (windowed build) ----------------------------------

#ifndef GT_HEADLESS_ONLY
#include "ui.h"

float ui_button_glyph(int which, float cx, float cy, float r);   // ingame_menu.cpp

namespace {

int g_row = 0;
bool g_car_list = false;
int g_list_cur = 0, g_list_top = 0;

enum Row { R_CAR, R_COURSE, R_LAPS, R_WEAR, R_DIFF, R_TRANS, R_START, R_BACK, N_ROWS };
const char* kRowLabel[N_ROWS] = {"Car", "Course", "Laps", "Tyre Wear", "Opponents", "Transmission", "Start Race", "Back"};
const char* kWear[3] = {"Off", "Normal", "Fast"};
const char* kDiff[3] = {"Easy", "Matched", "Hard"};
const char* kTrans[2] = {"Automatic", "Manual"};

uint32_t rgba(int r, int g, int b, int a = 255) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}
void add(UiItem::Kind k, float x0, float y0, float x1, float y1, float r, uint32_t c0, uint32_t c1) {
    UiItem it;
    it.kind = k; it.x0 = x0; it.y0 = y0; it.x1 = x1; it.y1 = y1; it.r = r; it.c0 = c0; it.c1 = c1;
    g_ui.push_back(it);
}
void text(const std::string& s, float x, float y, float cap, uint32_t c0, uint32_t c1, int align, float shadow = 0) {
    UiItem it;
    it.kind = UiItem::TEXT; it.x0 = x; it.y0 = y; it.r = cap; it.c0 = c0; it.c1 = c1; it.align = align;
    it.shadow = shadow; it.text = s;
    g_ui.push_back(it);
}

std::string car_line(int id) {
    if (!car_ok(id)) return "-";
    return g_cars[(size_t)id].name;
}
std::string car_stats(int id) {
    if (!car_ok(id)) return "";
    const CarInfo& c = g_cars[(size_t)id];
    char b[64];
    snprintf(b, sizeof b, "%d PS  %d kg", c.ps, c.kg);
    return b;
}

std::string value(int row) {
    switch (row) {
    case R_CAR: return car_line(g_set.car);
    case R_COURSE: return kCourses[g_set.course].name;
    case R_LAPS: return std::to_string(g_set.laps);
    case R_WEAR: return kWear[g_set.wear];
    case R_DIFF: return kDiff[g_set.diff];
    case R_TRANS: return kTrans[g_set.trans];
    }
    return "";
}

void step(int row, int d) {
    switch (row) {
    case R_CAR: {
        std::vector<int> v = offered_cars();
        if (v.empty()) break;
        int i = (int)(std::find(v.begin(), v.end(), g_set.car) - v.begin());
        if (i >= (int)v.size()) i = 0;
        g_set.car = v[(size_t)((i + d + (int)v.size()) % (int)v.size())];
        break;
    }
    case R_COURSE: g_set.course = (g_set.course + d + N_COURSES) % N_COURSES; break;
    case R_LAPS: g_set.laps = std::clamp(g_set.laps + d, 1, 50); break;
    case R_WEAR: g_set.wear = (g_set.wear + d + 3) % 3; break;
    case R_DIFF: g_set.diff = (g_set.diff + d + 3) % 3; break;
    case R_TRANS: g_set.trans ^= 1; break;
    }
}

}  // namespace

bool custom_race_panel_update(const MenuInput& in) {
    if (g_phase != PANEL) return false;
    if (g_car_list) {
        std::vector<int> v = offered_cars();
        int n = (int)v.size();
        if (in.up) g_list_cur = (g_list_cur + n - 1) % std::max(1, n);
        if (in.down) g_list_cur = (g_list_cur + 1) % std::max(1, n);
        if (in.left) g_list_cur = std::max(0, g_list_cur - 10);
        if (in.right) g_list_cur = std::min(n - 1, g_list_cur + 10);
        if (in.accept && n) { g_set.car = v[(size_t)g_list_cur]; g_car_list = false; }
        if (in.back || in.toggle) g_car_list = false;
        return true;
    }
    if (in.back || in.toggle) { save_settings(); g_phase = IDLE; return false; }
    if (in.up) g_row = (g_row + N_ROWS - 1) % N_ROWS;
    if (in.down) g_row = (g_row + 1) % N_ROWS;
    if (in.left) step(g_row, -1);
    if (in.right) step(g_row, 1);
    if (in.accept) {
        if (g_row == R_START) {
            if (car_ok(g_set.car)) { start_race(); return false; }
        } else if (g_row == R_BACK) {
            save_settings();
            g_phase = IDLE;
            return false;
        } else if (g_row == R_CAR) {
            std::vector<int> v = offered_cars();
            if (!v.empty()) {
                g_car_list = true;
                g_list_cur = std::max(0, (int)(std::find(v.begin(), v.end(), g_set.car) - v.begin()));
                if (g_list_cur >= (int)v.size()) g_list_cur = 0;
            }
        } else {
            step(g_row, 1);
        }
    }
    return true;
}

void custom_race_panel_build() {
    int W, H;
    ui_output_size(W, H);
    float u = H / 1080.0f;
    const uint32_t white = rgba(255, 255, 255), soft = rgba(214, 220, 232), dim = rgba(170, 176, 190),
                   orange = rgba(255, 122, 24), orange_d = rgba(196, 72, 8);
    if (g_phase == START || g_phase == PRESSING) {
        // the menus the race goes through run underneath
        add(UiItem::RECT, 0, 0, (float)W, (float)H, 0, rgba(6, 8, 12), rgba(14, 16, 22));
        text("CUSTOM RACE", W * 0.5f, H * 0.42f, 56 * u, white, rgba(255, 170, 70), 0, 3 * u);
        text(kCourses[g_set.course].name, W * 0.5f, H * 0.5f, 30 * u, soft, soft, 0);
        text(car_line(g_set.car), W * 0.5f, H * 0.55f, 26 * u, dim, dim, 0);
        float t = (float)((vblank() - g_phase_vblank) % 120) / 120.0f;
        float bw = 360 * u, bx = (W - bw) * 0.5f, by = H * 0.62f;
        add(UiItem::RRECT, bx, by, bx + bw, by + 8 * u, 4 * u, rgba(40, 44, 56), rgba(40, 44, 56));
        float x0 = bx + bw * std::max(0.0f, t * 1.3f - 0.3f), x1 = bx + bw * std::min(1.0f, t * 1.3f);
        add(UiItem::RRECT, x0, by, x1, by + 8 * u, 4 * u, orange, orange_d);
        return;
    }
    if (g_phase != PANEL) return;
    add(UiItem::RECT, 0, 0, (float)W, (float)H, 0, rgba(0, 0, 0, 170), rgba(0, 0, 0, 210));
    float pw = std::min((float)W - 40 * u, 1180 * u), rowh = 62 * u;
    float ph = 150 * u + rowh * N_ROWS + 170 * u;
    float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
    add(UiItem::RRECT, px + 8 * u, py + 10 * u, px + pw + 8 * u, py + ph + 10 * u, 22 * u, rgba(0, 0, 0, 120), rgba(0, 0, 0, 120));
    add(UiItem::RRECT, px, py, px + pw, py + ph, 22 * u, rgba(36, 40, 52, 248), rgba(14, 16, 22, 248));
    add(UiItem::RECT, px + 40 * u, py + 112 * u, px + pw - 40 * u, py + 116 * u, 0, orange, orange);
    text("CUSTOM RACE", px + 44 * u, py + 66 * u, 40 * u, white, rgba(255, 170, 70), -1, 3 * u);
    text("Arcade", px + pw - 44 * u, py + 70 * u, 24 * u, dim, dim, 1);
    float y = py + 150 * u;
    if (g_cars.empty()) {
        text("The car list is read from the game the first time a race loads.", px + pw * 0.5f, y + 60 * u, 26 * u, soft, soft, 0);
        text("Race once in Single Race (or let the title demo play), then come back.", px + pw * 0.5f, y + 104 * u, 26 * u, soft, soft, 0);
    }
    for (int i = 0; i < N_ROWS; i++) {
        bool sel = i == g_row;
        float cy = y + rowh * 0.5f;
        if (sel) add(UiItem::RRECT, px + 28 * u, y + 4 * u, px + pw - 28 * u, y + rowh - 4 * u, 12 * u, rgba(255, 122, 24, 230), rgba(196, 72, 8, 230));
        uint32_t tc = sel ? white : soft;
        if (i == R_START) add(UiItem::RECT, px + 40 * u, y - 2 * u, px + pw - 40 * u, y, 0, rgba(70, 74, 88), rgba(70, 74, 88));
        text(kRowLabel[i], px + 52 * u, cy, 28 * u, tc, tc, -1, sel ? 2 * u : 0);
        if (i < R_START) {
            std::string v = value(i);
            float vx = px + pw * 0.56f;   // centre of the value column (the car row has its figures at the right)
            text(v, vx, cy, 28 * u, tc, tc, 0);
            if (i == R_CAR) text(car_stats(g_set.car), px + pw - 60 * u, cy, 22 * u, sel ? white : dim, sel ? white : dim, 1);
            if (sel) {
                float w = ui_text_width(v, 28 * u) * 0.5f + 26 * u;
                uint32_t ac = rgba(255, 255, 255, 230);
                add(UiItem::LINE, vx - w, cy, vx - w + 12 * u, cy - 12 * u, 4 * u, ac, ac);
                add(UiItem::LINE, vx - w, cy, vx - w + 12 * u, cy + 12 * u, 4 * u, ac, ac);
                add(UiItem::LINE, vx + w, cy, vx + w - 12 * u, cy - 12 * u, 4 * u, ac, ac);
                add(UiItem::LINE, vx + w, cy, vx + w - 12 * u, cy + 12 * u, 4 * u, ac, ac);
            }
        }
        y += rowh;
    }
    static const char* kHelp[N_ROWS] = {
        "Any car in the game. Select opens the full list.",
        "Every circuit, forwards and reversed (II).",
        "1 to 50 laps.",
        "Grip fades with distance and wheelspin; Fast wears a set out in a few laps.",
        "Opponents are picked by power to weight: Easy slower, Matched equal, Hard quicker.",
        "Automatic or manual gearbox.",
        "Start the race.",
        "Back to the Arcade menu.",
    };
    text(kHelp[g_row], W * 0.5f, y + 44 * u, 21 * u, rgba(186, 192, 206), rgba(186, 192, 206), 0);
    float hy = py + ph - 40 * u, hx = px + pw - 52 * u;
    std::string back = "Back", sel = g_row >= R_START ? "Select" : g_row == R_CAR ? "Car list" : "Change";
    hx -= ui_text_width(back, 22 * u);
    text(back, hx, hy, 22 * u, rgba(230, 234, 242), rgba(230, 234, 242), -1);
    ui_button_glyph(1, hx - 26 * u, hy, 18 * u);
    hx -= 70 * u + ui_text_width(sel, 22 * u);
    text(sel, hx, hy, 22 * u, rgba(230, 234, 242), rgba(230, 234, 242), -1);
    ui_button_glyph(0, hx - 26 * u, hy, 18 * u);

    if (g_car_list) {
        std::vector<int> v = offered_cars();
        add(UiItem::RECT, 0, 0, (float)W, (float)H, 0, rgba(0, 0, 0, 120), rgba(0, 0, 0, 120));
        const int shown = 12;
        float lw = std::min((float)W - 40 * u, 1000 * u), lrh = 56 * u, lh = 150 * u + lrh * shown + 70 * u;
        float lx = (W - lw) * 0.5f, ly = (H - lh) * 0.5f;
        add(UiItem::RRECT, lx, ly, lx + lw, ly + lh, 22 * u, rgba(40, 44, 58, 252), rgba(16, 18, 24, 252));
        add(UiItem::RECT, lx + 40 * u, ly + 112 * u, lx + lw - 40 * u, ly + 116 * u, 0, orange, orange);
        text("CHOOSE A CAR", lx + 44 * u, ly + 66 * u, 40 * u, white, rgba(255, 170, 70), -1, 3 * u);
        text(std::to_string(g_list_cur + 1) + " / " + std::to_string(v.size()), lx + lw - 44 * u, ly + 70 * u, 24 * u, dim, dim, 1);
        g_list_top = std::clamp(g_list_top, std::max(0, g_list_cur - shown + 1), g_list_cur);
        float ry = ly + 140 * u;
        for (int k = 0; k < shown && g_list_top + k < (int)v.size(); k++) {
            int id = v[(size_t)(g_list_top + k)];
            bool s = g_list_top + k == g_list_cur;
            float cy = ry + lrh * 0.5f;
            if (s) add(UiItem::RRECT, lx + 28 * u, ry + 3 * u, lx + lw - 28 * u, ry + lrh - 3 * u, 12 * u, rgba(255, 122, 24, 230), rgba(196, 72, 8, 230));
            uint32_t tc = s ? white : soft;
            text(g_cars[(size_t)id].name, lx + 56 * u, cy, 26 * u, tc, tc, -1);
            text(car_stats(id), lx + lw - 56 * u, cy, 22 * u, s ? white : dim, s ? white : dim, 1);
            ry += lrh;
        }
        text("Up / down: car   Left / right: 10 at a time", W * 0.5f, ly + lh - 30 * u, 19 * u, dim, dim, 0);
    }
}
#endif
