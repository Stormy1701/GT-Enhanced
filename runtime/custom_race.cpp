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

bool custom_race_starting() { return g_phase == START || g_phase == PRESSING; }

bool custom_race_car_info(int id, int& ps, int& kg) {
    if (g_cars.empty() && !load_table()) return false;
    if (id <= 0 || id >= (int)g_cars.size() || g_cars[(size_t)id].kg <= 0) return false;
    ps = g_cars[(size_t)id].ps;
    kg = g_cars[(size_t)id].kg;
    return true;
}

#ifndef GT_HEADLESS_ONLY
#include "ui.h"
#include "front_end.h"

namespace {

// The car list is grouped by maker (GTMAIN keeps each maker's cars together).
struct MakerRange { int lo, hi; const char* name; };
const MakerRange kMakerIds[] = {
    {1, 47, "MAZDA"}, {48, 58, "CHEVROLET"}, {59, 65, "DODGE"}, {66, 116, "HONDA"}, {117, 123, "ASTON MARTIN"},
    {127, 168, "MITSUBISHI"}, {169, 242, "NISSAN"}, {243, 277, "SUBARU"}, {278, 337, "TOYOTA"}, {338, 343, "TVR"},
};
constexpr int N_MAKERS = (int)(sizeof kMakerIds / sizeof kMakerIds[0]);
int maker_of(int id) {
    for (int m = 0; m < N_MAKERS; m++)
        if (id >= kMakerIds[m].lo && id <= kMakerIds[m].hi) return m;
    return -1;
}
// A maker's offered cars, in name order.
std::vector<int> maker_cars(int m) {
    std::vector<int> v;
    for (int id : offered_cars())
        if (maker_of(id) == m) v.push_back(id);
    return v;
}

int g_row = 0;
bool g_car_list = false;
int g_list_maker = 0, g_list_cur = 0, g_list_top = 0;

enum Row { R_CAR, R_COURSE, R_LAPS, R_WEAR, R_DIFF, R_TRANS, R_START, R_BACK, N_ROWS };
const char* kRowLabel[N_ROWS] = {"CAR", "COURSE", "LAPS", "TYRE WEAR", "RIVALS", "TRANSMISSION", "START RACE", "BACK"};
const char* kWear[3] = {"Off", "Normal", "Fast"};
const char* kDiff[3] = {"Easy", "Matched", "Hard"};
const char* kTrans[2] = {"Automatic", "Manual"};
const char* kHelp[N_ROWS] = {
    "Any of the game's road cars. Select opens the full list.",
    "Every circuit, forwards and reversed (II), the Test Course and Sunset Coast Road.",
    "From a single lap to fifty.",
    "Grip fades with distance and wheelspin. Fast wears a set out in a few laps.",
    "Rivals are picked by power to weight: Easy slower, Matched equal, Hard quicker.",
    "Shift for yourself, or let the car do it.",
    "To the grid.",
    "Back to the Arcade menu.",
};

std::string car_line(int id) { return car_ok(id) ? g_cars[(size_t)id].name : "-"; }

std::string value(int row) {
    switch (row) {
    case R_CAR: return car_line(g_set.car);
    case R_COURSE: return kCourses[g_set.course].name;
    case R_LAPS: return std::to_string(g_set.laps) + (g_set.laps == 1 ? " lap" : " laps");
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

void open_list() {
    g_car_list = true;
    g_list_maker = std::max(0, maker_of(g_set.car));
    std::vector<int> v = maker_cars(g_list_maker);
    g_list_cur = std::max(0, (int)(std::find(v.begin(), v.end(), g_set.car) - v.begin()));
    if (g_list_cur >= (int)v.size()) g_list_cur = 0;
    g_list_top = 0;
}

}  // namespace

bool custom_race_panel_update(const MenuInput& in) {
    if (g_phase != PANEL) return false;
    if (g_car_list) {
        std::vector<int> v = maker_cars(g_list_maker);
        int n = (int)v.size();
        if (in.left || in.right) {
            // the next maker that has cars on offer
            for (int k = 0; k < N_MAKERS; k++) {
                g_list_maker = (g_list_maker + (in.left ? N_MAKERS - 1 : 1)) % N_MAKERS;
                if (!maker_cars(g_list_maker).empty()) break;
            }
            g_list_cur = g_list_top = 0;
            return true;
        }
        if (in.up && n) g_list_cur = (g_list_cur + n - 1) % n;
        if (in.down && n) g_list_cur = (g_list_cur + 1) % n;
        if (in.accept && n) { g_set.car = v[(size_t)std::clamp(g_list_cur, 0, n - 1)]; g_car_list = false; }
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
            if (!offered_cars().empty()) open_list();
        } else {
            step(g_row, 1);
        }
    }
    return true;
}

// The redrawn front end (front_end.cpp) draws Custom Race itself.
void custom_race_panel_build() {}

namespace {

using namespace fe;

// The car summary panel (setup screen and car list).
void car_panel(FeCanvas& c, int id, float x0, float y0, float x1) {
    float u = c.u, h = 420 * u;
    c.slant(x0, y0, x1, y0 + h, 0, fe::PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, ACCENT, ACCENT_D);
    if (!car_ok(id)) {
        c.text("The car list is read from the game", x0 + 40 * u, y0 + 70 * u, 24 * u, SOFT, SOFT, -1, 1);
        c.text("the first time any race loads.", x0 + 40 * u, y0 + 110 * u, 24 * u, SOFT, SOFT, -1, 1);
        c.text("Race once (or let the title demo run).", x0 + 40 * u, y0 + 150 * u, 24 * u, DIM, DIM, -1, 1);
        return;
    }
    const CarInfo& ci = g_cars[(size_t)id];
    int m = maker_of(id);
    c.text(m >= 0 ? kMakerIds[m].name : "", x0 + 40 * u, y0 + 52 * u, 20 * u, ACCENT, ACCENT, -1, 1);
    c.text(ci.name, x0 + 38 * u, y0 + 100 * u, 40 * u, WHITE, SOFT, -1, 0);
    char b[64];
    float y = y0 + 170 * u;
    snprintf(b, sizeof b, "%d PS", ci.ps);
    c.stat(x0 + 40 * u, x1 - 40 * u, y, "POWER", b, 26 * u);
    y += 60 * u;
    snprintf(b, sizeof b, "%d kg", ci.kg);
    c.stat(x0 + 40 * u, x1 - 40 * u, y, "WEIGHT", b, 26 * u);
    y += 60 * u;
    snprintf(b, sizeof b, "%.1f kg / PS", (double)ci.kg / std::max(1, ci.ps));
    c.stat(x0 + 40 * u, x1 - 40 * u, y, "POWER TO WEIGHT", b, 26 * u);
    y += 60 * u;
    snprintf(b, sizeof b, "%d rpm", ci.redline);
    c.stat(x0 + 40 * u, x1 - 40 * u, y, "REDLINE", b, 26 * u);
}

void setup_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage");
    c.quad(0, 0, c.X0 + 1100 * u, 0, c.X0 + 860 * u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * u);
    c.header("ARCADE  /  CUSTOM RACE", "RACE SETUP", "Records are not kept");
    float x0 = c.X0 + 96 * u, x1 = x0 + 920 * u, rh = 68 * u, gap = 10 * u, y = 220 * u;
    for (int i = 0; i < N_ROWS; i++) {
        if (i == R_START) y += 18 * u;
        bool sel = i == g_row;
        float shift = sel ? 22 * u : 0, cy = y + rh * 0.5f;
        bool action = i >= R_START;
        c.card(x0 + shift, y, x1 + shift, y + rh, sel, false, i == R_START ? ACCENT : action ? rgba(140, 140, 150) : rgba(255, 255, 255, 70));
        uint32_t tc = sel ? rgba(16, 18, 24) : WHITE, vc = sel ? rgba(30, 34, 44) : SOFT;
        c.text(kRowLabel[i], x0 + shift + 56 * u, cy, 26 * u, tc, tc, -1, 0);
        if (!action) {
            std::string v = value(i);
            float vx = x1 + shift - 70 * u;
            c.text(v, vx, cy, 26 * u, vc, vc, 1, 1);
            if (sel) {
                float w = c.text_w(v, 26 * u, 1);
                uint32_t ac = rgba(16, 18, 24);
                c.quad(vx - w - 34 * u, cy, vx - w - 20 * u, cy - 12 * u, vx - w - 20 * u, cy + 12 * u, vx - w - 34 * u, cy, ac, ac);
                c.quad(vx + 26 * u, cy, vx + 12 * u, cy + 12 * u, vx + 12 * u, cy - 12 * u, vx + 26 * u, cy, ac, ac);
            }
        }
        y += rh + gap;
    }
    float px1 = c.X1 - 96 * u, px0 = px1 - 640 * u;
    car_panel(c, g_set.car, px0, 230 * u, px1);
    // course and race summary
    float sy = 690 * u;
    c.slant(px0, sy, px1, sy + 170 * u, 0, fe::PANEL, PANEL_D, 1.5f * u);
    c.text("COURSE", px0 + 40 * u, sy + 40 * u, 18 * u, DIM, DIM, -1, 1);
    c.text(kCourses[g_set.course].name, px0 + 40 * u, sy + 84 * u, 30 * u, WHITE, SOFT, -1, 0);
    std::string sum = value(R_LAPS) + "  /  tyre wear " + kWear[g_set.wear] + "  /  " + kTrans[g_set.trans];
    c.text(sum, px0 + 40 * u, sy + 130 * u, 20 * u, SOFT, SOFT, -1, 1);
    c.text(kHelp[g_row], c.X0 + 96 * u, c.H - 120 * u, 22 * u, SOFT, SOFT, -1, 1);
    if (g_row < R_START)
        c.footer({{2, "Change"}, {3, "Choose"}, {0, g_row == R_CAR ? "Car list" : "Change"}, {1, "Back"}});
    else
        c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

void list_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage");
    c.quad(0, 0, c.X0 + 1300 * u, 0, c.X0 + 1060 * u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * u);
    c.header("ARCADE  /  CUSTOM RACE", "CAR");
    // makers: a tab strip
    float x = c.X0 + 96 * u, ty = 214 * u;
    for (int m = 0; m < N_MAKERS; m++) {
        bool s = m == g_list_maker;
        float w = c.text_w(kMakerIds[m].name, 18 * u, 1) + 36 * u;
        if (s) c.slant(x, ty - 22 * u, x + w, ty + 22 * u, 8 * u, ACCENT, ACCENT_D);
        c.text(kMakerIds[m].name, x + w * 0.5f + 4 * u, ty, 18 * u, s ? WHITE : DIM, s ? WHITE : DIM, 0, 1);
        x += w + 8 * u;
    }
    std::vector<int> v = maker_cars(g_list_maker);
    int n = (int)v.size();
    const int shown = 9;
    g_list_cur = std::clamp(g_list_cur, 0, std::max(0, n - 1));
    g_list_top = std::clamp(g_list_top, std::max(0, g_list_cur - shown + 1), g_list_cur);
    float x0 = c.X0 + 96 * u, x1 = x0 + 900 * u, rh = 62 * u, gap = 8 * u, y = 270 * u;
    for (int k = 0; k < shown && g_list_top + k < n; k++) {
        int id = v[(size_t)(g_list_top + k)];
        bool s = g_list_top + k == g_list_cur;
        float shift = s ? 22 * u : 0, cy = y + rh * 0.5f;
        c.card(x0 + shift, y, x1 + shift, y + rh, s, false, id == g_set.car ? ACCENT : rgba(255, 255, 255, 50));
        uint32_t tc = s ? rgba(16, 18, 24) : WHITE, vc = s ? rgba(40, 44, 56) : DIM;
        c.text(g_cars[(size_t)id].name, x0 + shift + 56 * u, cy, 24 * u, tc, tc, -1, 0);
        char b[48];
        snprintf(b, sizeof b, "%d PS   %d kg", g_cars[(size_t)id].ps, g_cars[(size_t)id].kg);
        c.text(b, x1 + shift - 60 * u, cy, 20 * u, vc, vc, 1, 1);
        y += rh + gap;
    }
    char cnt[32];
    snprintf(cnt, sizeof cnt, "%d / %d", n ? g_list_cur + 1 : 0, n);
    c.text(cnt, x1, y + 24 * u, 20 * u, DIM, DIM, 1, 1);
    if (g_list_top > 0) c.text("...", x0 + 56 * u, 252 * u, 20 * u, DIM, DIM, -1, 1);
    float px1 = c.X1 - 96 * u, px0 = px1 - 640 * u;
    car_panel(c, n ? v[(size_t)g_list_cur] : 0, px0, 270 * u, px1);
    c.footer({{2, "Maker"}, {3, "Car"}, {0, "Select"}, {1, "Back"}});
}

void starting_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_menu", 0.55f);
    float cx = c.X0 + 960 * u, cy = c.H * 0.46f;
    c.slant(cx - 520 * u, cy - 150 * u, cx + 520 * u, cy + 190 * u, 0, fe::PANEL, PANEL_D, 1.5f * u);
    c.rect(cx - 520 * u, cy - 150 * u, cx + 520 * u, cy - 144 * u, ACCENT, ACCENT_D);
    c.text("CUSTOM RACE", cx, cy - 86 * u, 24 * u, ACCENT, ACCENT, 0, 1);
    c.text(kCourses[g_set.course].name, cx, cy - 20 * u, 52 * u, WHITE, SOFT, 0, 0, 0, 3 * u);
    std::string sub = car_line(g_set.car) + "   /   " + value(R_LAPS);
    c.text(sub, cx, cy + 50 * u, 26 * u, SOFT, SOFT, 0, 1);
    float t = (float)((c.t - g_phase_vblank) % 120) / 120.0f;
    float bw = 640 * u, bx = cx - bw * 0.5f, by = cy + 120 * u;
    c.rect(bx, by, bx + bw, by + 8 * u, rgba(255, 255, 255, 30), rgba(255, 255, 255, 30));
    float a = bx + bw * std::max(0.0f, t * 1.3f - 0.3f), b = bx + bw * std::min(1.0f, t * 1.3f);
    c.rect(a, by, b, by + 8 * u, ACCENT, ACCENT_D);
}

}  // namespace

bool custom_race_fe_build(FeCanvas& c) {
    if (g_phase == START || g_phase == PRESSING) { starting_screen(c); return true; }
    if (g_phase != Phase::PANEL) return false;
    if (g_car_list) list_screen(c);
    else setup_screen(c);
    return true;
}
#endif
