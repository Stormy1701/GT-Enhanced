// Custom Race: any car on any course, with its own lap count, tyre wear and
// opponents picked to suit the car.
//
// Front end (GTOS). The Arcade Mode menu (0x8004E1A4: +0 count, +1 cursor,
// +4 items; items 8 bytes {flags, label}, the labels plain text) gets a
// seventh item, "Custom Race" (shown third, under Time Trial), from an item array in extension RAM. Its input
// (0x80022AF0 (menu, pad) -> item, -1 nothing, -2 back) is read by
// 0x80019BB4, which runs the item's action; picking ours opens the runtime's
// Custom Race screen (car, course, laps, tyre wear, difficulty, transmission)
// and returns Single Race (0), and the runtime presses Cross through
// difficulty and manufacturer to the game's car screen, where the game runs
// on (music and all) under our screen, turning the chosen car (any car: see
// the showroom below). Start presses Cross on (car, style, transmission,
// course) behind a "starting" card; everything they set is replaced in
// GTMAIN. Back presses Triangle back to the Arcade menu.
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
// first character marks a race car). Ids run 1..343. The player's car comes
// from set 1, which has the race cars (Castrol Supra GT, LM cars ...); the
// opponents' set 3 has road cars only, so race cars are never rivals. The
// racing-modified versions of road cars have no parts of their own (they
// come out as the first car's record) and are not offered. The table is built once, the
// first time GTMAIN builds opponents (any race or demo), into
// saves/car_table.txt.
//
// Tyre wear: every car's grip (wheel +156 / +160, see gt_controls.cpp) is
// scaled by its tyres' condition, which falls with distance and with wheel
// slip, down to 50% on a worn-out set; it restarts with the race clock, so
// replays stay exact. Fuel: every car burns fuel by distance and throttle and
// coasts once the tank is dry. A pit stop (the player's: drive into the pit
// lane, the car is held to the pit speed and stopped at its box) fits new
// tyres and fills the tank.
#include "rt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// A shot of the menu's 3D layer wanted at the next frame (GT_CARSHOTS; render_d3d11.cpp).
std::string g_gameshot_path;
float g_gameshot_rect[4];

extern "C" void gtmain_8001e580(CPU* c);
extern "C" void gtmain_8006bab4(CPU* c);
extern "C" void gtmain_8006b648(CPU* c);
extern "C" void gtmain_8006b778(CPU* c);
void events_freeze(CPU* c);
void events_thaw(CPU* c);
bool iso_find(const std::string& name, uint32_t* lba, uint32_t* size);

namespace {

// ---- data -------------------------------------------------------------------

constexpr int N_CARS = 344;                       // ids 1..343
constexpr uint32_t CAR_NAMES_PTR = 0x800C0C4C;
constexpr uint32_t EXT_REC = EXT_CUSTOM;          // scratch record (386 bytes)
constexpr uint32_t EXT_ITEMS = EXT_CUSTOM + 0x200;   // Arcade menu items (7 x 8 bytes)
constexpr uint32_t EXT_LABEL = EXT_CUSTOM + 0x280;

// GTOS
constexpr uint32_t OS_ARCADE_MENU = 0x8004E1A4;   // +0 count, +1 cursor, +4 items
constexpr int ARCADE_ITEMS = 6;
// Custom Race is shown third, under Time Trial: the menu's items (and its
// cursor) are in display order, the game's own items after it move down one.
// Bonus Items is left out while everything is unlocked (it only lists the
// rewards, which are all open then).
constexpr int CUSTOM_POS = 2;
int g_shown_items = ARCADE_ITEMS + 1;
int g_item_of[ARCADE_ITEMS + 1] = {0, 1, -100, 2, 3, 4, 5};   // display -> the game's item (-100 Custom Race)
int game_item(int shown) { return shown >= 0 && shown < g_shown_items ? g_item_of[shown] : -1; }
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

// offered: drivable in Custom Race; opp: also in the opponents' car set, so
// it can be a rival.
struct CarInfo { std::string name; int ps = 0, kg = 0, redline = 0; bool race = false, opp = false, offered = false; };
std::vector<CarInfo> g_cars;                       // by id; empty until known
bool g_table_old = false;                          // read from an older car_table.txt: build it again
constexpr int TABLE_VERSION = 2;
// The database's car sets (db +16 + 12 * set): the player's car comes from
// set 1 (2 with the flag at set-up +5), the opponents' from set 3. Set 3
// holds only the road cars; sets 1 and 2 also have the race cars (Castrol
// Supra GT, the LM cars, Viper GTS-R ...).
constexpr uint32_t PLAYER_SET = 1;

struct Settings { int car = 0, course = 0, laps = 3, wear = 0, diff = 1, trans = 0, fuel = 0, colour = 0; } g_set;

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

// Cars the database has no entry for come out as its first car's record: a
// new table stores them with no power and weight; an old one is checked for
// the first car's numbers.
void mark_offered(std::vector<CarInfo>& t, bool old_table) {
    const CarInfo* ref = nullptr;
    for (size_t id = 1; old_table && id < t.size(); id++)
        if (!t[id].name.empty()) { ref = &t[id]; break; }
    for (size_t id = 1; id < t.size(); id++) {
        CarInfo& c = t[id];
        bool stand_in = ref && &c != ref && c.ps == ref->ps && c.kg == ref->kg && c.redline == ref->redline;
        c.offered = !c.name.empty() && !stand_in && c.ps > 0 && c.kg > 0;
        c.opp = c.opp && c.offered;
    }
    // a second id for the same car (same name and numbers): offer one
    for (size_t id = 1; id < t.size(); id++) {
        if (!t[id].offered) continue;
        for (size_t k = 1; k < id; k++)
            if (t[k].offered && t[k].name == t[id].name && t[k].ps == t[id].ps && t[k].kg == t[id].kg) {
                if (t[id].opp && !t[k].opp) std::swap(t[k].opp, t[id].opp);
                t[id].offered = t[id].opp = false;
                break;
            }
    }
}

bool load_table() {
    if (!g_cars.empty()) return true;
    FILE* f = fopen(table_path().c_str(), "r");
    if (!f) return false;
    std::vector<CarInfo> t(N_CARS);
    char line[256];
    int n = 0, version = 1;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "; version %d", &version) == 1) continue;
        int id, ps, kg, red, race, opp = 1, used = 0;
        if (version >= 2) {
            if (sscanf(line, "%d %d %d %d %d %d %n", &id, &ps, &kg, &red, &race, &opp, &used) < 6 || !used) continue;
        } else if (sscanf(line, "%d %d %d %d %d %n", &id, &ps, &kg, &red, &race, &used) < 5 || !used) {
            continue;
        }
        if (id <= 0 || id >= N_CARS) continue;
        std::string nm = line + used;
        while (!nm.empty() && (nm.back() == ' ' || nm.back() == '\r' || nm.back() == '\n')) nm.pop_back();
        t[(size_t)id] = {nm, ps, kg, red, race != 0, opp != 0, false};
        n++;
    }
    g_table_old = version < TABLE_VERSION;
    if (g_table_old)   // the old table has road cars only (all of them rivals) until it is built again
        for (CarInfo& ci : t)
            if (ci.race) ci.name.clear();
    fclose(f);
    if (n < 100) return false;
    mark_offered(t, g_table_old);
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
        // in the opponents' set under its own code? (0x8006B648 id -> code,
        // 0x8006B778 (code, db, set) -> entry or -1)
        c->r[29] = (r[29] - 512) & ~7u;
        c->r[4] = (uint32_t)id;
        gtmain_8006b648(c);
        c->r[4] = c->r[2];
        c->r[5] = db;
        c->r[6] = set;
        gtmain_8006b778(c);
        bool opp = (int32_t)c->r[2] >= 0;
        c->r[29] = (r[29] - 512) & ~7u;
        c->r[4] = (uint32_t)id;
        gtmain_8006b648(c);
        c->r[4] = c->r[2];
        c->r[5] = db;
        c->r[6] = PLAYER_SET;
        gtmain_8006b778(c);
        bool found = (int32_t)c->r[2] >= 0;
        // the record as the player gets it
        c->r[29] = (r[29] - 512) & ~7u;
        c->r[4] = (uint32_t)id;
        c->r[5] = db;
        c->r[6] = PLAYER_SET;
        gtmain_8001e580(c);
        uint32_t parts = c->r[2];
        for (uint32_t k = 0; k < 386; k++) mem_w8(EXT_REC + k, 0);
        c->r[29] = (r[29] - 512) & ~7u;
        c->r[4] = EXT_REC;
        c->r[5] = parts;
        c->r[6] = db;
        gtmain_8006bab4(c);
        CarInfo& p = t[(size_t)id];
        p.opp = opp;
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
        if (!found) p.ps = p.kg = 0;
    }
    std::copy(r, r + 32, c->r);
    c->hi = hi; c->lo = lo;
    c->cycles = cyc;
    events_thaw(c);
    if (FILE* f = fopen(table_path().c_str(), "w")) {
        fprintf(f, "; Gran Turismo cars (id ps kg redline race rival name), read from the game's car data\n");
        fprintf(f, "; version %d\n", TABLE_VERSION);
        for (int id = 1; id < N_CARS; id++) {
            const CarInfo& p = t[(size_t)id];
            fprintf(f, "%d %d %d %d %d %d %s\n", id, p.ps, p.kg, p.redline, p.race ? 1 : 0, p.opp ? 1 : 0,
                    p.name.c_str());
        }
        fclose(f);
    }
    mark_offered(t, false);
    g_cars = std::move(t);
    g_table_old = false;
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
            else if (k == "fuel") g_set.fuel = v;
            else if (k == "difficulty") g_set.diff = v;
            else if (k == "transmission") g_set.trans = v;
            else if (k == "colour") g_set.colour = v;
        }
        fclose(f);
    }
    g_set.course = std::clamp(g_set.course, 0, N_COURSES - 1);
    g_set.laps = std::clamp(g_set.laps, 1, 50);
    g_set.wear = std::clamp(g_set.wear, 0, 2);
    g_set.fuel = std::clamp(g_set.fuel, 0, 2);
    g_set.diff = std::clamp(g_set.diff, 0, 2);
    g_set.trans = std::clamp(g_set.trans, 0, 1);
    g_set.colour = std::clamp(g_set.colour, 0, 63);
}

void save_settings() {
    if (FILE* f = fopen(settings_path().c_str(), "w")) {
        fprintf(f, "car=%d\ncourse=%d\nlaps=%d\ntyre_wear=%d\ndifficulty=%d\ntransmission=%d\nfuel=%d\ncolour=%d\n", g_set.car,
                g_set.course, g_set.laps, g_set.wear, g_set.diff, g_set.trans, g_set.fuel, g_set.colour);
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

bool race_car_chosen() { return car_ok(g_set.car) && g_cars[(size_t)g_set.car].race; }

// Five cars whose power to weight is nearest the player's (x 0.9 / 1.0 / 1.1
// by difficulty), drawn from the dozen nearest so races vary; each model once.
// A race car only meets other race cars (their records come from the
// player's car set, hook_opponent_records), a road car only road cars.
std::vector<int> pick_opponents() {
    std::vector<int> out;
    if (!car_ok(g_set.car)) return out;
    static const double kDiff[3] = {0.9, 1.0, 1.1};
    double target = pw(g_set.car) * kDiff[g_set.diff];
    bool race = race_car_chosen();
    std::vector<int> cand;
    for (int id = 1; id < (int)g_cars.size(); id++) {
        const CarInfo& ci = g_cars[(size_t)id];
        bool ok = race ? ci.race && ci.offered : ci.opp;
        if (ok && id != g_set.car && ci.name != g_cars[(size_t)g_set.car].name) cand.push_back(id);
    }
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

constexpr double TYRE_LIFE_M[3] = {0, 60000, 24000};   // metres to a fully worn set (off / normal / fast)
constexpr double WORN_GRIP = 0.50;                     // grip left on a worn-out set
constexpr double MAX_WEAR = 1.0 - WORN_GRIP;           // the tyre gauge stops at 50%
constexpr double FUEL_LIFE_M[3] = {0, 40000, 14000};   // metres a full tank lasts at full throttle (off / normal / fast)
struct Tyres { double wear = 0, fuel = 1, lap_fuel = 0, lap_start_fuel = 1; int lap = -1; } g_tyres[MAX_CARS];
uint32_t g_tyre_clock = 0;

// The player's pit stop: in the pit lane the car is held to the pit speed
// and stopped at its box (the line 4 node of its grid slot); the crew fits
// a fresh set (TYRE_TICKS physics ticks, 30 Hz) and fills the tank (up to
// FUEL_TICKS for an empty one), then the car is released.
constexpr int TYRE_TICKS = 4 * 30, FUEL_TICKS = 6 * 30, PIT_SETTLE = 8;
constexpr double PIT_SPEED = 60.0 / 3.6;   // m/s
struct PitStop { int still = 0, service = -1, total = 0, done = 0; bool served = false; } g_pit;

// distance (m) from (x, z) to the pit lane, line 4 (1/4096 m units in); big when there is none
double pit_lane_distance(int32_t x, int32_t z) {
    uint32_t L = mem_r32(0x800BF54C);
    if (L < 0x80010000u || L >= 0x80200000u || (int)mem_r32(L + 4) < 5) return 1e9;
    uint32_t l4 = mem_r32(L + 8 + 16);
    if (l4 < 0x80010000u || l4 >= 0x80200000u) return 1e9;
    int n = (int)mem_r32(l4);
    if (n < 2 || n > 128) return 1e9;
    double best = 1e18;
    for (int k = 0; k + 1 < n; k++) {
        uint32_t a = l4 + 4 + 40 * (uint32_t)k, b = a + 40;
        double ax = (int32_t)mem_r32(a + 4), az = (int32_t)mem_r32(a + 8), bx = (int32_t)mem_r32(b + 4), bz = (int32_t)mem_r32(b + 8);
        double dx = bx - ax, dz = bz - az, l2 = dx * dx + dz * dz;
        double t = l2 > 0 ? std::clamp(((x - ax) * dx + (z - az) * dz) / l2, 0.0, 1.0) : 0.0;
        best = std::min(best, std::hypot(x - (ax + t * dx), z - (az + t * dz)));
    }
    return best / 4096.0;
}

// Grip follows the tyre gauge: 100% new, down to 50% worn out.
double grip_of(const Tyres& t) { return 1.0 - std::clamp(t.wear, 0.0, MAX_WEAR); }

// Tyre wear and fuel are switched off in Custom Race (user's call, 2026-12-02); the
// model, the pit service and the opponents' pit calls (gt_pits.cpp) stay here as the
// reference for Gran Turismo 2 Enhanced: docs/tyre_wear_and_fuel.md. true = back on
// (the set-up rows come back with it).
constexpr bool kWearAndFuel = false;
bool tyres_on() { return kWearAndFuel && g_set.wear != 0; }
bool fuel_on() { return kWearAndFuel && g_set.fuel != 0; }

}  // namespace

// ---- GTOS: the Arcade menu item ------------------------------------------------
//
// While the Custom Race screen is up the game keeps running (its music plays
// on) on its own car screen, which turns the car being chosen: the runtime
// picks Single Race and presses Cross through difficulty and manufacturer,
// then holds the pad; Back presses Triangle back to the Arcade menu. Start
// presses Cross on through the car, style, transmission and course screens.

namespace {

constexpr uint32_t OS_CTX_PTR = 0x80078638;   // screen stack (front_end.cpp)
constexpr uint32_t SCR_ARCADE = 0x8004E3F4, SCR_DIFF = 0x8004E410, SCR_MAKER = 0x8004E42C, SCR_CAR = 0x8004E448;
constexpr uint32_t CAR_STEP = 0x80079360, CAR_COLOUR = 0x80079320;
constexpr uint16_t PAD_CROSS = 0x4000, PAD_TRIANGLE = 0x1000;

enum Nav { NAV_NONE, NAV_ENTER, NAV_AT_CAR, NAV_LEAVE };
Nav g_nav = NAV_NONE;
bool g_enter_sent = false;     // the Arcade menu has returned Single Race
int g_saved_colour = -1;       // the car screen's colour before ours (car colour 0 exists for every car)
int g_se_queue = -1;           // a menu sound for the screen's own input, played from GTOS (play_queued_se)
bool g_panel_fresh = false;    // the screen opened: start at its first page
bool g_hush = false;           // the game's menu sounds are hushed (custom_race_pad)
uint64_t g_nav_vblank = 0;

uint32_t top_screen() {
    if (strcmp(module(), "gtos") != 0) return 0;
    uint32_t ctx = mem_r32(OS_CTX_PTR);
    if (ctx < 0x80010000u || ctx >= 0x80200000u) return 0;
    int depth = (int8_t)mem_r8(ctx + 256);
    if (depth < 1 || depth > 15) return 0;
    return mem_r32(ctx + 192 + 4 * (uint32_t)depth);
}

// ---- the showroom: any car on the game's car screen
//
// The car screen preloads a maker's four cars (CARCADE.DAT, packed model +
// texture each) into slot structs 0x800788A0 + 80 * slot + 20 * k: {+0 model,
// +4 model size unpacked, +8 texture, +12 texture size, +16 loaded}, k =
// 0x8004E38C[4 * maker + car]. 0x80018274 (maker, car, slot) shows one: a
// state byte 0x80076386 + slot steps 0..8 (5 unpacks the model into a 48 KB
// buffer, 6 sets it up, 7 unpacks the texture and loads it into VRAM). Every
// CARCADE.DAT item is a copy of a CAR.DAT one, where car id n is items 2n
// (model) and 2n + 1 (texture, all colours); so pointing the shown car's
// struct at a CAR.DAT car (copied to extension RAM) and restarting the state
// machine shows that car.
constexpr uint32_t SHOW_SLOTS = 0x800788A0, SHOW_STATE = 0x80076386, SHOW_ORDER = 0x8004E38C;
constexpr uint32_t EXT_SHOW_MODEL = EXT_CUSTOM + 0x1000, EXT_SHOW_TEX = EXT_CUSTOM + 0x5000;
constexpr uint32_t SHOW_MODEL_MAX = 0x4000, SHOW_TEX_MAX = 0x6000;
constexpr int CARDAT_ITEMS = 1376;

struct Patch { bool on = false; uint32_t at = 0; uint32_t orig[4] = {}; int shown = 0; };
Patch g_patch[2];
int g_show_want = 0;         // the car to show (the setup's, or the list cursor's)
int g_show_loaded = 0;       // the car in extension RAM
uint32_t g_show_size[2] = {};

struct CarDat { uint32_t lba = 0; std::vector<uint32_t> item; bool ok = false, tried = false; } g_cardat;

bool read_bytes(uint32_t lba, uint32_t off, uint32_t n, uint8_t* out) {
    uint8_t raw[2352];
    for (uint32_t done = 0; done < n;) {
        uint32_t pos = off + done, sec = pos / 2048, in = pos % 2048, k = std::min(n - done, 2048 - in);
        if (!g_disc.read_sector(lba + sec, raw)) return false;
        memcpy(out + done, raw + 24 + in, k);
        done += k;
    }
    return true;
}

bool cardat_open() {
    if (g_cardat.tried) return g_cardat.ok;
    g_cardat.tried = true;
    uint32_t size = 0;
    if (!iso_find("CAR.DAT", &g_cardat.lba, &size)) return false;
    std::vector<uint8_t> h(16 + 12 * CARDAT_ITEMS);
    if (!read_bytes(g_cardat.lba, 0, (uint32_t)h.size(), h.data()) || memcmp(h.data(), "@(#)GT-ARC", 10) != 0) return false;
    uint16_t n;
    memcpy(&n, &h[14], 2);
    if (n != CARDAT_ITEMS) return false;
    g_cardat.item.resize(3 * (size_t)n);
    memcpy(g_cardat.item.data(), &h[16], 12 * (size_t)n);
    g_cardat.ok = true;
    return true;
}

// Car id's model and texture into extension RAM.
bool show_load(int id) {
    if (id == g_show_loaded) return true;
    if (!cardat_open() || id <= 0 || 2 * id + 1 >= CARDAT_ITEMS) return false;
    const uint32_t dst[2] = {EXT_SHOW_MODEL, EXT_SHOW_TEX}, max[2] = {SHOW_MODEL_MAX, SHOW_TEX_MAX};
    std::vector<uint8_t> buf;
    for (int i = 0; i < 2; i++) {
        const uint32_t* it = &g_cardat.item[3 * (size_t)(2 * id + i)];
        if (it[1] == 0 || it[1] > max[i] || it[2] > 0xC000) return false;
        buf.resize(it[1]);
        if (!read_bytes(g_cardat.lba, it[0], it[1], buf.data())) return false;
        for (uint32_t k = 0; k < it[1]; k++) mem_w8(dst[i] + k, buf[k]);
        g_show_size[i] = it[2];
    }
    g_show_loaded = id;
    return true;
}

}  // namespace

// Car id's paint colours: its CAR.DAT texture (item 2n, LZ like GTMENU's GT-ARC
// items) opens with "@(#)GT-CTEX", u16 +14 = the colour count, then a letter a
// colour (the car screen's and the set-up's colour index runs 0..count-1).
int custom_race_colours(int id) {
    static std::vector<int8_t> cache;
    if (!cardat_open() || id <= 0 || 2 * id >= CARDAT_ITEMS) return 1;
    if (cache.empty()) cache.assign(CARDAT_ITEMS / 2, 0);
    if (cache[(size_t)id]) return cache[(size_t)id];
    const uint32_t* it = &g_cardat.item[3 * (size_t)(2 * id)];
    std::vector<uint8_t> src(std::min<uint32_t>(it[1], 256)), out;
    int n = 1;
    if (!src.empty() && read_bytes(g_cardat.lba, it[0], (uint32_t)src.size(), src.data())) {
        if (it[1] == it[2]) out = src;
        else
            for (size_t i = 0; out.size() < 16 && i < src.size();) {   // the first 16 bytes are enough
                uint8_t f = src[i++];
                for (int k = 0; k < 8 && out.size() < 16 && i < src.size(); k++) {
                    if (!((f >> k) & 1)) { out.push_back(src[i++]); continue; }
                    if (i + 1 >= src.size()) break;
                    int len = src[i] + 3, off = src[i + 1];
                    i += 2;
                    if (off & 0x80) { if (i >= src.size()) break; off = ((off & 0x7F) << 8) | src[i++]; }
                    for (int q = 0; q < len; q++) {
                        if ((size_t)off + 1 > out.size()) break;
                        out.push_back(out[out.size() - (size_t)off - 1]);
                    }
                }
            }
        if (out.size() >= 16 && memcmp(out.data(), "@(#)GT-CTEX", 11) == 0) n = std::clamp((int)(out[14] | out[15] << 8), 1, 63);
    }
    cache[(size_t)id] = (int8_t)n;
    return n;
}

namespace {

void show_restore(bool write) {
    for (int s = 0; s < 2; s++) {
        Patch& p = g_patch[s];
        if (!p.on) continue;
        if (write && strcmp(module(), "gtos") == 0) {
            for (int i = 0; i < 4; i++) mem_w32(p.at + 4 * (uint32_t)i, p.orig[i]);
            mem_w8(SHOW_STATE + (uint32_t)s, 0);
        }
        p = Patch{};
    }
}

bool showroom_on() { return g_phase == PANEL && g_nav == NAV_AT_CAR; }

// ---- debug: a picture of every car (GT_CARSHOTS) ----------------------------------
//
// GT_CARSHOTS=DIR, with the Custom Race car showroom up (windowed): each car of
// DIR/cars.txt ("<GTMAIN id> <code>" a line) in turn, the turntable held at one
// angle (GT_CARSHOT_ANGLE, 4096 a turn; the angle is u32 0x80079324, +10 a
// frame), saved from the menu's supersampled 3D layer as DIR/<code>.png
// (render_d3d11.cpp gameshot). tools/hd_cars.py makes the HD car pictures of them.
constexpr uint32_t SHOW_ANGLE = 0x80079324;
struct CarShot { int id; std::string code; int angle; };
struct CarShots { bool tried = false, on = false; std::string dir; std::vector<CarShot> list; size_t i = 0;
                  uint64_t ready_at = 0; int angle = 2048; } g_shots;
bool shots_on() {
    if (!g_shots.tried) {
        g_shots.tried = true;
        if (const char* e = dev_env("GT_CARSHOTS")) {
            g_shots.dir = e;
            if (const char* a = dev_env("GT_CARSHOT_ANGLE")) g_shots.angle = atoi(a);
            if (FILE* f = fopen((g_shots.dir + "/cars.txt").c_str(), "r")) {
                char line[128], code[32];
                int id, angle;
                while (fgets(line, sizeof line, f)) {   // "<id> <code> [angle]"
                    int n = sscanf(line, "%d %31s %d", &id, code, &angle);
                    if (n >= 2) g_shots.list.push_back({id, code, n >= 3 ? angle : g_shots.angle});
                }
                fclose(f);
            }
            g_shots.on = !g_shots.list.empty();
            rt_log(0, "carshots: %d cars to %s", (int)g_shots.list.size(), g_shots.dir.c_str());
        }
    }
    return g_shots.on && g_shots.i < g_shots.list.size();
}

void set_nav(Nav n) {
    if (g_nav == NAV_AT_CAR && n != NAV_AT_CAR) {
        show_restore(true);
        if (g_saved_colour >= 0) mem_w8(CAR_COLOUR, (uint8_t)g_saved_colour);
        g_saved_colour = -1;
    }
    g_nav = n;
    g_nav_vblank = vblank();
}

}  // namespace

// A menu sound for a runtime screen on GTOS (the Options screen's own pages).
void fe_play_se(int id) { g_se_queue = id; }

// The Custom Race screen's own menu sounds: the game's sound call
// 0x8001409c (id) from a GTOS hook, frozen like any runtime call into the game.
extern "C" void gtos_8001409c(CPU* c);
void spu_hush(bool on);
void play_queued_se(CPU* c) {
    if (g_se_queue < 0 || strcmp(module(), "gtos") != 0) return;
    int id = g_se_queue;
    g_se_queue = -1;
    uint32_t r[32];
    std::copy(c->r, c->r + 32, r);
    uint32_t hi = c->hi, lo = c->lo;
    uint64_t cyc = c->cycles;
    events_freeze(c);
    c->r[29] = (r[29] - 256) & ~7u;
    c->r[4] = (uint32_t)id;
    spu_hush(false);   // our own press, heard even while the runtime presses through the game's screens
    gtos_8001409c(c);
    spu_hush(g_hush);
    std::copy(r, r + 32, c->r);
    c->hi = hi; c->lo = lo;
    c->cycles = cyc;
    events_thaw(c);
}

// 0x8001813C: the car screen draws its car; stack word +28 = flags (1 the floor
// reflection, 2 the shadow), +20 the angle. GT_CARSHOTS: the car alone, held still.
extern "C" void hook_showroom_draw(CPU* c, RecompFunc orig) {
    if (shots_on() && showroom_on()) {
        mem_w32(c->r[29] + 28, mem_r32(c->r[29] + 28) & ~1u);   // no reflection (the shadow is dropped in gpu.cpp)
        mem_w32(c->r[29] + 20, (uint32_t)g_shots.list[g_shots.i].angle);
    }
    orig(c);
}

// 0x80018274 (maker, car, slot): the car screen shows a car.
extern "C" void hook_showroom_car(CPU* c, RecompFunc orig) {
    play_queued_se(c);
    uint32_t maker = c->r[4], car = c->r[5], slot = c->r[6];
    if (showroom_on() && maker < 10 && car < 4 && slot < 2 && (car_ok(g_show_want) || shots_on())) {
        int k = (int8_t)mem_r8(SHOW_ORDER + 4 * maker + car);
        uint32_t at = SHOW_SLOTS + 80 * slot + 20 * (uint32_t)std::clamp(k, 0, 3);
        Patch& p = g_patch[slot];
        if (mem_r8(at + 16) && show_load(g_show_want)) {   // the game's own load of that car is done
            if (p.on && p.at != at) {                       // another car: put the last one back
                for (int i = 0; i < 4; i++) mem_w32(p.at + 4 * (uint32_t)i, p.orig[i]);
                p.on = false;
            }
            if (!p.on) {
                p.on = true;
                p.at = at;
                for (int i = 0; i < 4; i++) p.orig[i] = mem_r32(at + 4 * (uint32_t)i);
                p.shown = 0;
            }
            if (p.shown != g_show_loaded) {
                mem_w32(at + 0, EXT_SHOW_MODEL);
                mem_w32(at + 4, g_show_size[0]);
                mem_w32(at + 8, EXT_SHOW_TEX);
                mem_w32(at + 12, g_show_size[1]);
                mem_w8(SHOW_STATE + slot, 0);
                p.shown = g_show_loaded;
            }
        }
    }
    orig(c);
}

// The game's car screen shows car `id` (its model and texture are in).
bool custom_race_showroom_ready(int id) {
    if (!showroom_on() || top_screen() != SCR_CAR) return false;
    for (int s = 0; s < 2; s++)
        if (g_patch[s].on && g_patch[s].shown == id && mem_r8(SHOW_STATE + (uint32_t)s) >= 8) return true;
    return false;
}

void custom_race_show_car(int id) { g_show_want = id; }

bool custom_race_panel_open() { return g_phase == PANEL; }

static uint32_t g_game_items = 0;   // the game's own item array

static void install_menu_item() {
    if (strcmp(module(), "gtos") != 0) return;
    uint32_t items = mem_r32(OS_ARCADE_MENU + 4);
    if (items != EXT_ITEMS) {
        if (mem_r8(OS_ARCADE_MENU) != ARCADE_ITEMS || items < 0x80010000u || items >= 0x80200000u) return;
        g_game_items = items;
        const char* label = "Custom Race";
        for (uint32_t i = 0; i <= strlen(label); i++) mem_w8(EXT_LABEL + i, (uint8_t)label[i]);
        g_shown_items = 0;
        for (int g = 0; g < ARCADE_ITEMS; g++) {
            if (g == CUSTOM_POS) g_item_of[g_shown_items++] = -100;
            std::string l;
            uint32_t lp = mem_r32(items + 8 * (uint32_t)g + 4);
            for (int k = 0; k < 24 && lp >= 0x80010000u && lp < 0x80200000u && mem_r8(lp + (uint32_t)k); k++) l += (char)mem_r8(lp + (uint32_t)k);
            if (g_cfg.unlock_all_tracks && l == "Bonus Items") continue;
            g_item_of[g_shown_items++] = g;
        }
        mem_w32(OS_ARCADE_MENU + 4, EXT_ITEMS);
        mem_w8(OS_ARCADE_MENU, (uint8_t)g_shown_items);
        if (mem_r8(OS_ARCADE_MENU + 1) >= g_shown_items) mem_w8(OS_ARCADE_MENU + 1, 0);
    }
    if (!g_game_items) return;
    // every time: the game may change its items' flags
    for (int d = 0; d < g_shown_items; d++) {
        int g = game_item(d);
        uint32_t at = EXT_ITEMS + 8 * (uint32_t)d;
        if (g < 0) {
            mem_w32(at, mem_r32(g_game_items));   // flags as Single Race
            mem_w32(at + 4, EXT_LABEL);
        } else {
            mem_w32(at, mem_r32(g_game_items + 8 * (uint32_t)g));
            mem_w32(at + 4, mem_r32(g_game_items + 8 * (uint32_t)g + 4));
        }
    }
}

static void start_race() {
    save_settings();
    // still on the Arcade menu: it returns Single Race first (hook_menu_input)
    g_phase = g_nav == NAV_ENTER && !g_enter_sent ? START : PRESSING;
    g_phase_vblank = vblank();
    g_nav = NAV_NONE;   // the car screen keeps the chosen car while Cross goes on
    rt_log(0, "custom race: car %d (%s), %s, %d laps, tyre wear %d, difficulty %d, %s", g_set.car,
           car_ok(g_set.car) ? g_cars[(size_t)g_set.car].name.c_str() : "?", kCourses[g_set.course].file, g_set.laps,
           g_set.wear, g_set.diff, g_set.trans ? "MT" : "AT");
}

// The screen's Back: to the Arcade menu.
static void close_panel() {
    save_settings();
    set_nav(NAV_LEAVE);
}

static void open_panel() {
    load_settings();
    load_table();
    if (!car_ok(g_set.car)) {
        std::vector<int> v = offered_cars();
        if (!v.empty()) g_set.car = v[0];
    }
    g_show_want = g_set.car;
    g_enter_sent = false;
    g_panel_fresh = true;
    set_nav(NAV_ENTER);
    // Debug / headless: GT_CUSTOM=car,course,laps,wear,difficulty,transmission starts at once.
    if (const char* e = dev_env("GT_CUSTOM")) {
        Settings s = g_set;
        sscanf(e, "%d,%d,%d,%d,%d,%d,%d", &s.car, &s.course, &s.laps, &s.wear, &s.diff, &s.trans, &s.fuel);
        s.course = std::clamp(s.course, 0, N_COURSES - 1);
        s.laps = std::clamp(s.laps, 1, 50);
        g_set = s;
        start_race();
        return;
    }
    if (g_cfg.headless && !dev_env("GT_CUSTOM_PANEL")) { g_nav = NAV_NONE; return; }
    g_phase = PANEL;
}

// 0x80022A18 (menu): draw a menu list. The Arcade menu gets its seventh item.
extern "C" void hook_menu_draw(CPU* c, RecompFunc orig) {
    play_queued_se(c);
    if (c->r[4] == OS_ARCADE_MENU) install_menu_item();
    orig(c);
}

// 0x80022AF0 (menu, pad) -> item picked, -1 none, -2 back.
extern "C" void hook_menu_input(CPU* c, RecompFunc orig) {
    uint32_t menu = c->r[4];
    play_queued_se(c);
    if (menu != OS_ARCADE_MENU) { orig(c); return; }
    install_menu_item();
    if (g_phase == PANEL) {
        if (g_nav == NAV_ENTER && !g_enter_sent) {   // on to the car screen
            g_enter_sent = true;
            mem_w8(OS_ARCADE_MENU + 1, 0);
            c->r[2] = 0;   // Single Race
            return;
        }
        c->r[2] = (uint32_t)-1;
        return;
    }
    if (g_phase == START) {
        mem_w8(OS_ARCADE_MENU + 1, 0);
        c->r[2] = 0;   // Single Race
        g_phase = PRESSING;
        g_phase_vblank = vblank();
        return;
    }
    orig(c);
    int r = (int32_t)c->r[2];
    if (r < 0) return;
    if (game_item(r) < 0) {
        c->r[2] = (uint32_t)-1;
        open_panel();
        return;
    }
    c->r[2] = (uint32_t)game_item(r);   // the game acts on its own item number
}

// Debug (headless too): GT_CUSTOM_PANEL=ID@V,...,back@V,start@V opens the
// screen; V counts vblanks from the car screen: choose car ID, Back, Start.
static void debug_panel_script() {
    static const char* e = dev_env("GT_CUSTOM_PANEL");
    static uint64_t at_car = 0;
    static size_t done = 0;
    if (!e) return;
    if (g_nav != NAV_AT_CAR) { at_car = 0; return; }
    if (!at_car) { at_car = vblank(); done = 0; }
    uint64_t t = vblank() - at_car;
    size_t i = 0;
    for (const char* p = e; *p; i++) {
        char what[16] = "";
        unsigned long long v = 0;
        int n = 0;
        if (sscanf(p, "%15[^@]@%llu%n", what, &v, &n) < 2) break;
        p += n;
        if (*p == ',') p++;
        if (i < done || t < v) continue;
        done = i + 1;
        rt_log(0, "custom race debug: %s at %llu", what, t);
        if (!strcmp(what, "back")) { close_panel(); return; }
        if (!strcmp(what, "start")) { start_race(); return; }
        g_show_want = atoi(what);
        if (car_ok(g_show_want)) g_set.car = g_show_want;
    }
}

// Pad buttons pressed for the player while the Custom Race screen is up or a
// race starts (active low bits as the pad reports them; 0 = nothing held).
// Returns true while the runtime drives the pad.
void spu_hush(bool on);
void spu_mute_voices(bool on);

static bool custom_race_pad_inner(uint16_t& pressed);

// The game's menu sounds for the runtime's own presses are hushed, and the
// voices are muted behind the loading screen while the race starts.
bool custom_race_pad(uint16_t& pressed) {
    bool r = custom_race_pad_inner(pressed);
    static uint64_t last_press = 0;
    if (r && pressed) last_press = vblank();
    bool driving = g_phase == PRESSING || g_phase == START ||
                   (g_phase == PANEL && (g_nav == NAV_ENTER || g_nav == NAV_LEAVE));
    g_hush = driving || (r && vblank() - last_press < 12);
    spu_hush(g_hush);
    spu_mute_voices(g_phase == PRESSING || g_phase == START);
    return r;
}

static bool custom_race_pad_inner(uint16_t& pressed) {
    pressed = 0;
    if (g_phase == PRESSING) {
        uint64_t t = vblank() - g_phase_vblank;
        pressed = (t % 40) >= 20 && (t % 40) < 28 ? PAD_CROSS : 0;   // Cross, 8 of every 40 vblanks
        if (t > 60 * 60) g_phase = IDLE;                               // a minute without a race: give up
        return true;
    }
    if (g_phase != PANEL) return false;
    debug_panel_script();
    if (g_phase != PANEL) return g_phase == PRESSING;
    uint32_t top = top_screen();
    uint64_t t = vblank() - g_nav_vblank;
    bool pulse = (t % 30) >= 12 && (t % 30) < 20;   // 8 of every 30 vblanks
    switch (g_nav) {
    case NAV_ENTER:
        if (top == SCR_CAR) {
            set_nav(NAV_AT_CAR);
            g_saved_colour = mem_r8(CAR_COLOUR);
            mem_w8(CAR_COLOUR, 0);
        } else if (g_enter_sent && (top == SCR_DIFF || top == SCR_MAKER) && pulse) {
            pressed = PAD_CROSS;
        } else if (t > 20 * 60) {
            set_nav(NAV_LEAVE);   // never got there
        }
        break;
    case NAV_AT_CAR:
        if (top != SCR_CAR) break;
        if ((int8_t)mem_r8(CAR_STEP) != 1 && pulse) pressed = PAD_TRIANGLE;   // went on to the style: back to the car
        break;
    case NAV_LEAVE:
        if (top == SCR_ARCADE || !top) {
            if (t > 20 && (t % 30) < 12) {   // nothing held: the Arcade menu, Custom Race under the cursor
                mem_w8(OS_ARCADE_MENU + 1, CUSTOM_POS);
                g_phase = IDLE;
                g_nav = NAV_NONE;
                return false;
            }
        } else if (pulse) {
            pressed = PAD_TRIANGLE;
        }
        if (t > 20 * 60) { g_phase = IDLE; g_nav = NAV_NONE; }
        break;
    default: break;
    }
    return true;
}

// A new executable: GTMAIN starts the Custom Race; anything else ends it.
void custom_race_exec(const char* mod) {
    spu_hush(false);
    spu_mute_voices(false);
    show_restore(false);   // the old executable's memory is gone
    bool main = mod && strcmp(mod, "gtmain") == 0;
    if (main && (g_phase == PRESSING || g_phase == START)) {
        g_phase = RACING;
        for (Tyres& t : g_tyres) t = Tyres{};
        g_tyre_clock = 0;
    } else if (!main) {
        if (g_phase == RACING) g_phase = IDLE;
    }
    if (g_phase == PANEL) g_phase = IDLE;
    g_nav = NAV_NONE;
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

// Car and laps, for the loading screen.
std::string custom_race_subtitle() {
    if (g_phase != RACING && g_phase != START && g_phase != PRESSING) return "";
    std::string car = car_ok(g_set.car) ? g_cars[(size_t)g_set.car].name : "";
    std::string laps = std::to_string(g_set.laps) + (g_set.laps == 1 ? " lap" : " laps");
    return car.empty() ? laps : car + "   /   " + laps;
}

// The save block arrived (race start, restart, results): our car, difficulty, gearbox.
void custom_race_save_loaded() {
    if (g_phase != RACING || !car_ok(g_set.car)) return;
    mem_w8(SETUP + 5, (uint8_t)g_set.diff);
    mem_w16(SETUP + 6, (uint16_t)g_set.car);
    mem_w8(SETUP + 8, (uint8_t)std::clamp(g_set.colour, 0, custom_race_colours(g_set.car) - 1));
    mem_w8(SETUP + 10, (uint8_t)g_set.trans);
    mem_w16(SETUP + 12, (uint16_t)g_set.car);
}

// 0x8001E8DC (db, set): the opponents' car records. The car table is built
// here the first time (any race or demo).
extern "C" void hook_opponent_records(CPU* c, RecompFunc orig) {
    if ((g_cars.empty() && !load_table()) || g_table_old) build_table(c, c->r[4], c->r[5]);
    if (g_phase == RACING && race_car_chosen()) c->r[5] = PLAYER_SET;   // race cars are only in the player's set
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
    // debug: GT_PITFLAG=1 opens the pits (0x800B6340), GT_PITLOG=1 logs each car's pit state
    static const bool flag = dev_env("GT_PITFLAG") != nullptr, plog = dev_env("GT_PITLOG") != nullptr;
    if (strcmp(module(), "gtmain") == 0) {
        if (flag) mem_w8(0x800B6340, 1);
        // debug: GT_PITVIEW=x,z parks the player's car there (1/4096 m), still
        static const char* pv = dev_env("GT_PITVIEW");
        if (pv && mem_r32(RACE_CLOCK) > 0 && (!dev_env("GT_PITVIEW_ONCE") || mem_r32(RACE_CLOCK) < 3000)) {
            int x = 0, z = 0;
            sscanf(pv, "%d,%d", &x, &z);
            uint32_t car = CAR_LIST + 40;
            mem_w32(car + 60, (uint32_t)x);
            mem_w32(car + 64, (uint32_t)z);
            mem_w32(car + 2228, (uint32_t)(x * 16));
            mem_w32(car + 2236, (uint32_t)(z * 16));
            mem_w32(car + 1712, 0); mem_w32(car + 1716, 0); mem_w32(car + 1724, 0);
        }
        static bool lines_done = false;
        if (plog && !lines_done && mem_r32(RACE_CLOCK) > 0) {
            lines_done = true;
            uint32_t L = mem_r32(0x800BF54C);
            int nl = (int)mem_r32(L + 4);
            rt_log(0, "lines %08x count %d lap %d", L, nl, (int)mem_r32(mem_r32(0x800BC1D8)));
            {
                uint32_t tab = mem_r32(0x800BC1D8);
                int ns = (int)(mem_r32(tab + 4) & 0xFFFF);
                auto idx = [&](uint32_t sp) { for (int i = 0; i < ns; i++) if (mem_r32(tab + 12 + 4 * (uint32_t)i) == sp) return i; return -1; };
                rt_log(0, "sections %d tab %08x w0 %08x w1 %08x w2 %08x", ns, tab, mem_r32(tab), mem_r32(tab + 4), mem_r32(tab + 8));
                for (int i = 0; i < ns && i < 200; i++) {
                    uint32_t sp = mem_r32(tab + 12 + 4 * (uint32_t)i);
                    std::string w;
                    for (int j = 0; j < 40; j++) { char t[16]; snprintf(t, sizeof t, " %x", mem_r32(sp + 4 * (uint32_t)j)); w += t; }
                    rt_log(0, " sec %d prev %d next %d start %d,%d |%s", i, idx(mem_r32(sp + 4)), idx(mem_r32(sp + 8)),
                           (int32_t)mem_r32(sp + 24) / 16, (int32_t)mem_r32(sp + 32) / 16, w.c_str());
                }
            }
            {
                uint32_t np = mem_r32(0x800C0C38);
                int cnt = (int16_t)mem_r16(0x800C0C2C);
                std::string all;
                for (int i = 0; i < cnt && i < 128; i++) {
                    int len = mem_r8(np);
                    std::string nm;
                    for (int k = 1; k < len; k++) nm += (char)mem_r8(np + (uint32_t)k);
                    all += " " + std::to_string(i) + ":" + nm;
                    np += (uint32_t)len + 1;
                }
                rt_log(0, "courses%s", all.c_str());
            }
            for (int k = 0; k < 8; k++) rt_log(0, "  L+%d = %08x", 4 * k, mem_r32(L + 4 * (uint32_t)k));
            for (int li = 0; li < nl && li < 7; li++) {
                uint32_t lp = mem_r32(L + 8 + 4 * (uint32_t)li);
                if (!lp) { rt_log(0, " line %d none", li); continue; }
                int n = (int)mem_r32(lp);
                rt_log(0, " line %d at %08x nodes %d", li, lp, n);
                for (int k = 0; k < n && k < 40; k++) {
                    uint32_t q = lp + 4 + 40 * (uint32_t)k;
                    std::string w;
                    for (int j = 0; j < 10; j++) { char t[16]; snprintf(t, sizeof t, " %d", (int)mem_r32(q + 4 * (uint32_t)j)); w += t; }
                    rt_log(0, "   %d:%s", k, w.c_str());
                }
            }
        }
        if (plog && vblank() % (dev_env("GT_PITLOG_FAST") ? 4 : 30) == 0) {
            std::string l;
            int n = std::clamp((int)(int16_t)mem_r16(0x800BC1D6), 0, MAX_CARS);
            for (int i = 0; i < n; i++) {
                uint32_t car = CAR_LIST + CAR_STRIDE * (uint32_t)i + 40;
                char b[96];
                snprintf(b, sizeof b, " [%d st%d s12=%d ln%d f%02x p%u]", i, mem_r8(car + 1696), mem_r16(car + 12),
                         (int8_t)mem_r8(car + 1695), mem_r8(car + 58), mem_r32(car + 1804) >> 16);
                l += b;
            }
            rt_log(0, "pit v%llu exit%d%s", (unsigned long long)vblank(), (int8_t)mem_r8(0x800B63F0), l.c_str());
            uint32_t car = CAR_LIST + 40, sec = mem_r32(car + 1892);
            rt_log(0, "  raw1892 %08x 1888 %08x 1896 %08x", sec, mem_r32(car + 1888), mem_r32(car + 1896));
            if (sec >= 0x80000000u && sec < 0x81000000u)
                rt_log(0, "  sec %08x prev %08x next %08x w0 %08x w3 %08x w4 %08x w5 %08x w10 %08x pos %d,%d", sec, mem_r32(sec + 4),
                       mem_r32(sec + 8), mem_r32(sec), mem_r32(sec + 12), mem_r32(sec + 16), mem_r32(sec + 20), mem_r32(sec + 40),
                       (int32_t)mem_r32(car + 60), (int32_t)mem_r32(car + 64));
        }
    }
}

// The car's distance (m) along the course to its own pit box (line 4's node
// at its grid slot), negative past it; false without a pit lane.
static bool box_distance(uint32_t car, double& dist, bool& in_lane_span) {
    uint32_t L = mem_r32(0x800BF54C);
    if (L < 0x80010000u || L >= 0x80200000u || (int)mem_r32(L + 4) < 5) return false;
    uint32_t l4 = mem_r32(L + 8 + 16), tab = mem_r32(0x800BC1D8);
    if (l4 < 0x80010000u || l4 >= 0x80200000u || tab < 0x80010000u || tab >= 0x80200000u) return false;
    int n = (int)mem_r32(l4), lap = (int)mem_r32(tab);
    int slot = std::clamp((int)(int8_t)mem_r8(car + 1695), 0, std::max(0, n - 1));
    if (n < 2 || n > 128 || lap <= 0) return false;
    int32_t beg = (int32_t)mem_r32(l4 + 4 + 20), end = (int32_t)mem_r32(l4 + 4 + 40 * (uint32_t)(n - 1) + 20);
    int32_t box = (int32_t)mem_r32(l4 + 4 + 40 * (uint32_t)slot + 20);
    int64_t p = (int32_t)mem_r32(car + 1804) % lap;
    if (p < 0) p += lap;
    if (p < beg - lap / 2) p += lap;   // the lane runs on past the lap's end
    dist = (double)(box - p) / 65536.0;
    in_lane_span = p >= beg - 65536 * 4 && p <= end;
    return true;
}

// Gas off, brakes on (0..4096), for the physics tick that follows.
static void hold_car(uint32_t car, int brake) {
    mem_w16(car + 16, 0);
    mem_w16(car + 18, 0);
    int b = std::max(brake, (int)mem_r16(car + 20));
    mem_w16(car + 20, (uint32_t)b);
    mem_w16(car + 22, (uint32_t)b);
    mem_w16(car + 24, (uint32_t)b);
}

// The service a car needs (physics ticks): new tyres, a full tank.
static int service_ticks(const Tyres& t) {
    int k = 0;
    if (tyres_on() && t.wear > 0.02) k += TYRE_TICKS;
    if (fuel_on() && t.fuel < 0.98) k = std::max(k, (int)std::lround(FUEL_TICKS * (1.0 - t.fuel)) + 30);
    return k;
}

// The player's pit stop, once a physics tick: in the pit lane (within 8 m of
// line 4, the lane and its boxes, inside the game's pit-lane area) the car is
// held to the pit speed and braked to a stop at its box; the crew then works
// with the car on the brakes and releases it, new tyres on and the tank full.
bool gt_line_point(CPU* c, int line, int32_t prog, int32_t& x, int32_t& z);   // gt_ai.cpp
static void pit_service(CPU* c, uint32_t list) {
    if (!g_cfg.open_pits || (!tyres_on() && !fuel_on())) return;
    uint32_t car = list + 40;
    if ((int8_t)mem_r8(car + 1689) != 0) return;   // the player's car only (not an AI-driven one)
    double v = std::fabs((double)(int32_t)mem_r32(car + 1724)) / 4096.0;
    double lane_d = pit_lane_distance((int32_t)mem_r32(car + 60), (int32_t)mem_r32(car + 64));
    double dist = 0;
    bool span = false;
    // in the lane: near line 4 within its stretch of the lap, and clearly nearer
    // to it than to the racing line (line 0) at the same progress
    // (line 4 runs along the garage fronts, the boxes: the lane reaches ~12 m from it to the pit wall)
    bool in_lane = lane_d < 12.0 && box_distance(car, dist, span) && span;
    double race_d = 1e9;
    if (in_lane) {
        int32_t rx, rz;
        if (gt_line_point(c, 0, (int32_t)mem_r32(car + 1804), rx, rz))
            race_d = std::hypot((double)(int32_t)mem_r32(car + 60) - rx, (double)(int32_t)mem_r32(car + 64) - rz) / 4096.0;
        in_lane = lane_d + 1.0 < race_d;
    }
    static const bool plog = dev_env("GT_PITLOG") != nullptr;
    if (plog && (mem_r32(RACE_CLOCK) / 100) % 15 == 0)
        rt_log(0, "pit service: lane %.1f m, race line %.1f m, box %.1f m, span %d, gas %d, v %.2f, wear %.2f, fuel %.2f, still %d, service %d/%d, at %.1f,%.1f",
               lane_d, race_d, dist, span, (int)mem_r16(car + 16), v, g_tyres[0].wear, g_tyres[0].fuel, g_pit.still, g_pit.service, g_pit.total,
               (int32_t)mem_r32(car + 60) / 4096.0, (int32_t)mem_r32(car + 64) / 4096.0);
    if (g_pit.done > 0) g_pit.done--;
    if (!in_lane) {
        g_pit.still = 0;
        g_pit.service = -1;
        g_pit.served = false;
        return;
    }
    if (g_pit.service >= 0) {   // the crew at work
        hold_car(car, 4096);
        if (++g_pit.service >= g_pit.total) {
            if (tyres_on()) g_tyres[0].wear = 0;
            if (fuel_on()) g_tyres[0].fuel = 1;
            g_pit.service = -1;
            g_pit.served = true;
            g_pit.done = 3 * 30;
            rt_log(0, "custom race: pit stop done");
        }
        return;
    }
    int need = g_pit.served ? 0 : service_ticks(g_tyres[0]);
    // to the box: stopping at 5 m/s^2, arriving a metre short
    if (need > 0 && dist > -4.0) {
        if (dist < 3.0) {   // at the box: stop, then the crew starts
            hold_car(car, 4096);
            if (v <= 0.5 && ++g_pit.still >= PIT_SETTLE) {
                g_pit.service = 0;
                g_pit.total = need;
                rt_log(0, "custom race: pit stop (%d ticks), %.1f m from the box", need, dist);
            }
            return;
        }
        if (v > 0.5 && v * v / (2 * 5.0) + 1.0 >= dist - 3.0) {   // braking for the box
            hold_car(car, 4096);
            return;
        }
    }
    g_pit.still = 0;
    // the pit speed limit
    if (v > PIT_SPEED) hold_car(car, std::clamp((int)((v - PIT_SPEED) * 1200.0), 600, 4096));
    else if (v > PIT_SPEED - 1.5) {
        mem_w16(car + 16, mem_r16(car + 16) / 3);
        mem_w16(car + 18, mem_r16(car + 18) / 3);
    }
}

// Before each physics tick (gt_controls.cpp hook_car_dynamics): tyre wear and fuel.
void custom_race_tyres(CPU* c, uint32_t list, int n) {
    if (g_phase != RACING || (!tyres_on() && !fuel_on())) return;
    uint32_t clk = mem_r32(RACE_CLOCK);
    if (clk < g_tyre_clock) {   // restart or replay
        for (Tyres& t : g_tyres) t = Tyres{};
        g_pit = PitStop{};
    }
    g_tyre_clock = clk;
    if (clk == 0) return;   // on the grid
    static const char* fs = dev_env("GT_FUEL_START");   // debug: start with this much in the tank
    static const char* ws = dev_env("GT_WEAR_START");   // debug: and tyres this worn
    if (clk <= 200) {
        for (Tyres& t : g_tyres) {
            if (fs) t.fuel = atof(fs);
            if (ws) t.wear = atof(ws);
        }
    }
    pit_service(c, list);
    n = std::clamp(n, 0, MAX_CARS);
    for (int i = 0; i < n; i++) {
        uint32_t car = list + CAR_STRIDE * (uint32_t)i + 40;
        Tyres& t = g_tyres[i];
        double v = std::fabs((double)(int32_t)mem_r32(car + 1724)) / 4096.0;   // m/s
        if (tyres_on()) {
            double slip = 0;
            for (int w = 0; w < 4; w++) slip += std::fabs((double)(int16_t)mem_r16(car + 180 + 68 * w)) / 4096.0;
            double lat = std::fabs((double)(int32_t)mem_r32(car + 1928)) / 4096.0;   // lateral acceleration
            // per physics tick (30 Hz): distance, worn faster by wheelspin / locking and cornering load
            double m = v / 30.0 * (1.0 + 2.5 * std::min(1.0, slip) + 0.08 * std::min(lat, 15.0));
            t.wear = std::min(MAX_WEAR, t.wear + m / TYRE_LIFE_M[g_set.wear]);
            double k = grip_of(t);
            for (int w = 0; w < 4; w++) {
                uint32_t a = car + 156 + 68 * (uint32_t)w, b = car + 160 + 68 * (uint32_t)w;
                mem_w32(a, (uint32_t)(int32_t)std::lround((int32_t)mem_r32(a) * k));
                mem_w32(b, (uint32_t)(int32_t)std::lround((int32_t)mem_r32(b) * k));
            }
        }
        if (fuel_on()) {
            int lap = (int16_t)mem_r16(car + 56);
            if (lap != t.lap) {   // a lap's fuel, for the opponents' pit calls
                if (t.lap >= 0 && t.lap_start_fuel > t.fuel) t.lap_fuel = t.lap_start_fuel - t.fuel;
                t.lap = lap;
                t.lap_start_fuel = t.fuel;
            }
            double gas = std::clamp((double)std::max(mem_r16(car + 16), mem_r16(car + 18)) / 4096.0, 0.0, 1.0);
            t.fuel = std::max(0.0, t.fuel - v / 30.0 * (0.25 + 0.75 * gas) / FUEL_LIFE_M[g_set.fuel]);
            if (t.fuel <= 0) {   // dry: the engine gives nothing
                mem_w16(car + 16, 0);
                mem_w16(car + 18, 0);
            }
        }
    }
}

// Car i's tyre wear (0 new .. 0.5 worn out), -1 without tyre wear.
double custom_race_tyre_wear(int i) {
    if (g_phase != RACING || !tyres_on() || i < 0 || i >= MAX_CARS) return -1;
    return g_tyres[i].wear;
}
// Car i's grip from its tyres (1 without tyre wear).
double custom_race_grip(int i) {
    if (g_phase != RACING || !tyres_on() || i < 0 || i >= MAX_CARS) return 1;
    return grip_of(g_tyres[i]);
}
// Car i's fuel (1 full .. 0 dry) and a lap's use, or -1 without fuel.
double custom_race_fuel(int i, double* per_lap) {
    if (g_phase != RACING || !fuel_on() || i < 0 || i >= MAX_CARS) return -1;
    if (per_lap) *per_lap = g_tyres[i].lap_fuel;
    return g_tyres[i].fuel;
}
// The crew's time for car i (physics ticks).
int custom_race_service_ticks(int i) { return i >= 0 && i < MAX_CARS ? service_ticks(g_tyres[i]) : 0; }
// Car i's crew fitted new tyres and filled the tank (gt_pits.cpp, the opponents' stops).
void custom_race_new_tyres(int i) {
    if (i < 0 || i >= MAX_CARS) return;
    if (tyres_on()) g_tyres[i].wear = 0;
    if (fuel_on()) g_tyres[i].fuel = 1, g_tyres[i].lap_start_fuel = 1;
}
int custom_race_laps() { return g_phase == RACING ? g_set.laps : 0; }

// The player's pit stop for the HUD: seconds left of the service, 0 just
// done (for a moment), -1 none.
double custom_race_pit_status() {
    if (g_phase != RACING || (!tyres_on() && !fuel_on())) return -1;
    if (g_pit.service >= 0) return (g_pit.total - g_pit.service) / 30.0;
    return g_pit.done > 0 ? 0 : -1;
}

// The player's tyres in percent (100 new, 15 worn out), or -1 without tyre wear.
int custom_race_tyre_percent() {
    if (g_phase != RACING || !tyres_on() || mem_r32(RACE_CLOCK) == 0) return -1;
    return (int)std::lround(100.0 * grip_of(g_tyres[0]));
}

// The player's fuel in percent, or -1 without fuel.
int custom_race_fuel_percent() {
    if (g_phase != RACING || !fuel_on() || mem_r32(RACE_CLOCK) == 0) return -1;
    return (int)std::ceil(100.0 * std::clamp(g_tyres[0].fuel, 0.0, 1.0) - 0.001);
}

// The player's car in GTMAIN is a race car (the interior view's steering wheel).
bool gt_player_race_car() {
    if (strcmp(module(), "gtmain") != 0) return false;
    if (g_phase == RACING) return race_car_chosen();
    if (g_cars.empty() && !load_table()) return false;
    int id = mem_r16(SETUP + 6);
    return id > 0 && id < (int)g_cars.size() && g_cars[(size_t)id].race && g_cars[(size_t)id].offered;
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
    {1, 47, "MAZDA"}, {48, 57, "CHEVROLET"}, {58, 65, "DODGE"}, {66, 116, "HONDA"}, {117, 123, "ASTON MARTIN"},
    {127, 168, "MITSUBISHI"}, {169, 242, "NISSAN"}, {243, 277, "SUBARU"}, {278, 336, "TOYOTA"}, {337, 343, "TVR"},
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

// The screens follow the Arcade's own order: difficulty (the rivals), car
// (by maker), the car's set-up (transmission, colour), course (and
// laps), then the race. Back steps one screen back; from the difficulty to
// the Arcade menu.
enum Page { PG_DIFF, PG_CAR, PG_OPTS, PG_COURSE };
Page g_page = PG_DIFF;
int g_list_maker = 0, g_list_cur = 0, g_list_top = 0;
int g_opt_row = 0, g_course_top = 0;

// (tyre wear and fuel rows, O_WEAR / O_FUEL "Off / Normal / Fast", left out with kWearAndFuel)
enum Opt { O_TRANS, O_COLOUR, O_NEXT, N_OPTS };
const char* kOptLabel[N_OPTS] = {"TRANSMISSION", "COLOUR", "CHOOSE COURSE"};
const char* kDiff[3] = {"Easy", "Matched", "Hard"};
const char* kTrans[2] = {"Automatic", "Manual"};
const char* kOptHelp[N_OPTS] = {
    "Shift for yourself, or let the car do it.",
    "The car's paint, from the colours it was sold in.",
    "On to the course.",
};

int colours() { return custom_race_colours(g_set.car); }
int colour() { return std::clamp(g_set.colour, 0, colours() - 1); }

std::string car_line(int id) { return car_ok(id) ? g_cars[(size_t)id].name : "-"; }
std::string laps_line() { return std::to_string(g_set.laps) + (g_set.laps == 1 ? " lap" : " laps"); }

std::string opt_value(int row) {
    switch (row) {
    case O_TRANS: return kTrans[g_set.trans];
    case O_COLOUR: return colours() > 1 ? std::to_string(colour() + 1) + " of " + std::to_string(colours()) : "Only one";
    }
    return "";
}

void opt_step(int row, int d) {
    switch (row) {
    case O_TRANS: g_set.trans ^= 1; break;
    case O_COLOUR: g_set.colour = (colour() + d + colours()) % colours(); break;
    }
}

void open_list() {
    g_list_maker = std::max(0, maker_of(g_set.car));
    std::vector<int> v = maker_cars(g_list_maker);
    g_list_cur = std::max(0, (int)(std::find(v.begin(), v.end(), g_set.car) - v.begin()));
    if (g_list_cur >= (int)v.size()) g_list_cur = 0;
    g_list_top = 0;
}

// A menu sound (the game's own: 0 cursor, 4 select, 2 back), played from GTOS.
void se(int id) { g_se_queue = id; }

bool panel_input(const MenuInput& in) {
    bool move = in.up || in.down || in.left || in.right;
    switch (g_page) {
    case PG_DIFF:
        if (in.back || in.toggle) { se(2); close_panel(); return false; }
        if (in.up) g_set.diff = (g_set.diff + 2) % 3;
        if (in.down) g_set.diff = (g_set.diff + 1) % 3;
        if (in.up || in.down) se(0);
        if (in.accept) { se(4); g_page = PG_CAR; open_list(); }
        return true;
    case PG_CAR: {
        std::vector<int> v = maker_cars(g_list_maker);
        int n = (int)v.size();
        if (in.left || in.right) {
            // the next maker that has cars on offer
            for (int k = 0; k < N_MAKERS; k++) {
                g_list_maker = (g_list_maker + (in.left ? N_MAKERS - 1 : 1)) % N_MAKERS;
                if (!maker_cars(g_list_maker).empty()) break;
            }
            g_list_cur = g_list_top = 0;
        }
        if (in.up && n) g_list_cur = (g_list_cur + n - 1) % n;
        if (in.down && n) g_list_cur = (g_list_cur + 1) % n;
        if (move) se(0);
        if (in.accept && n) {
            se(4);
            int pick = v[(size_t)std::clamp(g_list_cur, 0, n - 1)];
            if (pick != g_set.car) g_set.colour = 0;
            g_set.car = pick;
            g_page = PG_OPTS;
            g_opt_row = 0;
        }
        if (in.back || in.toggle) { se(2); g_page = PG_DIFF; }
        return true;
    }
    case PG_OPTS:
        if (in.back || in.toggle) { se(2); g_page = PG_CAR; open_list(); return true; }
        if (in.up) g_opt_row = (g_opt_row + N_OPTS - 1) % N_OPTS;
        if (in.down) g_opt_row = (g_opt_row + 1) % N_OPTS;
        if (in.left) opt_step(g_opt_row, -1);
        if (in.right) opt_step(g_opt_row, 1);
        if (move) se(0);
        if (in.accept) {
            se(4);
            if (g_opt_row == O_NEXT) g_page = PG_COURSE;
            else opt_step(g_opt_row, 1);
        }
        return true;
    case PG_COURSE:
        if (in.back || in.toggle) { se(2); g_page = PG_OPTS; g_opt_row = O_NEXT; return true; }
        if (in.up) g_set.course = (g_set.course + N_COURSES - 1) % N_COURSES;
        if (in.down) g_set.course = (g_set.course + 1) % N_COURSES;
        if (in.left) g_set.laps = std::clamp(g_set.laps - 1, 1, 50);
        if (in.right) g_set.laps = std::clamp(g_set.laps + 1, 1, 50);
        if (move) se(0);
        if (in.accept && car_ok(g_set.car)) { se(4); start_race(); return false; }
        return true;
    }
    return true;
}

}  // namespace

// Once a frame while the screen is up (the game runs on under it).
bool custom_race_panel_update(const MenuInput& in) {
    if (g_phase != PANEL) return false;
    if (g_nav == NAV_LEAVE) return true;   // on the way back to the Arcade menu
    if (g_panel_fresh) {                   // just opened: from the difficulty
        g_panel_fresh = false;
        g_page = PG_DIFF;
    }
    bool r = panel_input(in);
    int show = g_set.car;
    if (g_phase == PANEL && g_page == PG_CAR) {
        std::vector<int> v = maker_cars(g_list_maker);
        if (!v.empty()) show = v[(size_t)std::clamp(g_list_cur, 0, (int)v.size() - 1)];
    }
    if (shots_on() && showroom_on()) {   // debug: every car's picture
        const CarShot& cs = g_shots.list[g_shots.i];
        show = cs.id;
        mem_w16(SHOW_ANGLE, (uint16_t)cs.angle);
        uint64_t now = vblank();
        if (!custom_race_showroom_ready(cs.id)) g_shots.ready_at = 0;
        else if (!g_shots.ready_at) g_shots.ready_at = now;
        else if (now - g_shots.ready_at == 20) {
            g_gameshot_path = g_shots.dir + "/" + cs.code + ".png";
            const float r[4] = {0, 80, 320, 240};
            std::copy(r, r + 4, g_gameshot_rect);
        } else if (now - g_shots.ready_at >= 24) {
            g_shots.ready_at = 0;
            if (++g_shots.i == g_shots.list.size()) rt_log(0, "carshots: done");
        }
    }
    custom_race_show_car(show);
    // the car screen's paint: the set-up's colour once the car is picked, the first while choosing
    if (g_phase == PANEL && showroom_on() && strcmp(module(), "gtos") == 0)
        mem_w8(CAR_COLOUR, (uint8_t)(g_page == PG_CAR || g_page == PG_DIFF ? 0 : colour()));
    return r;
}

// The redrawn front end (front_end.cpp) draws Custom Race itself.
void custom_race_panel_build() {}

namespace {

using namespace fe;

// The car turning on the game's car screen (its 3D layer, native 20,104 -
// 300,222), once it shows this car.
void showroom(FeCanvas& c, int id, float x0, float y0, float x1) {
    if (!custom_race_showroom_ready(id)) return;
    float h = (x1 - x0) * 118.0f / 280.0f;
    c.game(20, 104, 300, 222, x0, y0, x1, y0 + h);
}

// The car summary panel (car list and set-up), 250 units tall.
void car_panel(FeCanvas& c, int id, float x0, float y0, float x1) {
    float u = c.u, h = 250 * u;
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
    if (m >= 0) {
        c.logo(fe_maker_logo(kMakerIds[m].name), x0 + 62 * u, y0 + 44 * u, 50 * u);
        c.text(kMakerIds[m].name, x0 + 98 * u, y0 + 44 * u, 20 * u, ACCENT, ACCENT, -1, 1);
    }
    if (ci.race) c.text("RACE CAR", x1 - 40 * u, y0 + 44 * u, 20 * u, rgba(255, 186, 0), rgba(255, 186, 0), 1, 1);
    c.text(ci.name, x0 + 38 * u, y0 + 90 * u, 36 * u, WHITE, SOFT, -1, 0);
    char b[64];
    float xm = (x0 + x1) * 0.5f, y = y0 + 160 * u;
    snprintf(b, sizeof b, "%d PS", ci.ps);
    c.stat(x0 + 40 * u, xm - 20 * u, y, "POWER", b, 24 * u);
    snprintf(b, sizeof b, "%d kg", ci.kg);
    c.stat(xm + 20 * u, x1 - 40 * u, y, "WEIGHT", b, 24 * u);
    y += 54 * u;
    snprintf(b, sizeof b, "%.1f kg/PS", (double)ci.kg / std::max(1, ci.ps));
    c.stat(x0 + 40 * u, xm - 20 * u, y, "RATIO", b, 24 * u);
    snprintf(b, sizeof b, "%d rpm", ci.redline);
    c.stat(xm + 20 * u, x1 - 40 * u, y, "REDLINE", b, 24 * u);
}

const char* kCrumb = "ARCADE  /  CUSTOM RACE";

void diff_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_menu", 0.25f);
    c.quad(0, 0, c.X0 + 1100 * u, 0, c.X0 + 820 * u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * u);
    c.header(kCrumb, "DIFFICULTY", "Records are not kept");
    static const struct { const char* name; uint32_t col; const char* desc; int dots; } kD[3] = {
        {"EASY", rgba(40, 110, 255), "Rivals a step slower than your car, by power to weight.", 1},
        {"MATCHED", rgba(255, 186, 0), "Rivals as quick as your car, by power to weight.", 2},
        {"HARD", rgba(226, 28, 28), "Rivals a step quicker. Race cars meet race cars.", 3},
    };
    float x0 = c.X0 + 96 * u, x1 = x0 + 760 * u, rh = 150 * u, gap = 24 * u, y = 300 * u;
    for (int i = 0; i < 3; i++) {
        bool sel = i == g_set.diff;
        float shift = sel ? 26 * u : 0;
        c.card(x0 + shift, y, x1 + shift, y + rh, sel, false, kD[i].col);
        uint32_t tc = sel ? rgba(16, 18, 24) : WHITE, dc = sel ? rgba(60, 64, 76) : DIM;
        c.text(kD[i].name, x0 + shift + 64 * u, y + 52 * u, 44 * u, tc, tc, -1, 0);
        {   // the line fits the card (its right edge leans in at the bottom)
            float avail = x1 - x0 - 66 * u - 40 * u, cap = 21 * u, w = c.text_w(kD[i].desc, cap, 1);
            if (w > avail) cap *= avail / w;
            c.text(kD[i].desc, x0 + shift + 66 * u, y + 108 * u, cap, dc, dc, -1, 1);
        }
        for (int k = 0; k < 3; k++) {
            float cx = x1 + shift - 70 * u - (2 - k) * 34 * u;
            uint32_t col = k < kD[i].dots ? (sel ? kD[i].col : rgba(255, 255, 255, 170)) : rgba(128, 128, 140, 90);
            c.slant(cx, y + 36 * u, cx + 20 * u, y + 64 * u, 6 * u, col, col);
        }
        y += rh + gap;
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

void list_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage");
    c.quad(0, 0, c.X0 + 1300 * u, 0, c.X0 + 1060 * u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * u);
    c.header(kCrumb, "CAR", std::string("Rivals ") + kDiff[g_set.diff]);
    // makers: a tab strip
    float x = c.X0 + 96 * u, ty = 214 * u;
    for (int m = 0; m < N_MAKERS; m++) {
        bool s = m == g_list_maker;
        float lw = 30 * u, w = c.text_w(kMakerIds[m].name, 18 * u, 1) + 26 * u + lw;
        if (s) c.slant(x, ty - 22 * u, x + w, ty + 22 * u, 8 * u, ACCENT, ACCENT_D);
        c.logo(fe_maker_logo(kMakerIds[m].name), x + 14 * u + lw * 0.5f, ty, lw, s ? 0xFFFFFFFF : 0xB4FFFFFF);
        c.text(kMakerIds[m].name, x + lw + w * 0.5f - lw * 0.5f + 4 * u, ty, 18 * u, s ? WHITE : DIM, s ? WHITE : DIM, 0, 1);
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
    int id = n ? v[(size_t)g_list_cur] : 0;
    showroom(c, id, px0, 256 * u, px1);
    car_panel(c, id, px0, 536 * u, px1);
    c.footer({{2, "Maker"}, {3, "Car"}, {0, "Select"}, {1, "Back"}});
}

// A list of label / value rows with the selected one pushed out (set-up and course screens).
void rows(FeCanvas& c, float x0, float x1, float y, float rh, int n, int sel_row, const char* const* labels,
          std::string (*value)(int), int action_from) {
    float u = c.u, gap = 10 * u;
    for (int i = 0; i < n; i++) {
        if (i == action_from) y += 18 * u;
        bool sel = i == sel_row, action = i >= action_from;
        float shift = sel ? 22 * u : 0, cy = y + rh * 0.5f;
        c.card(x0 + shift, y, x1 + shift, y + rh, sel, false, action ? ACCENT : rgba(255, 255, 255, 70));
        uint32_t tc = sel ? rgba(16, 18, 24) : WHITE, vc = sel ? rgba(30, 34, 44) : SOFT;
        c.text(labels[i], x0 + shift + 56 * u, cy, 26 * u, tc, tc, -1, 0);
        if (!action) {
            std::string v = value(i);
            float vx = x1 + shift - 70 * u;
            c.text(v, vx, cy, 26 * u, vc, vc, 1, 1);
            if (sel) c.arrows(vx - c.text_w(v, 26 * u, 1) * 0.5f, cy, c.text_w(v, 26 * u, 1) * 0.5f + 20 * u, 12 * u, true);
        }
        y += rh + gap;
    }
}

void opts_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage");
    c.quad(0, 0, c.X0 + 1100 * u, 0, c.X0 + 860 * u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * u);
    c.header(kCrumb, "CAR SET-UP", std::string("Rivals ") + kDiff[g_set.diff]);
    float x0 = c.X0 + 96 * u, x1 = x0 + 920 * u;
    c.text(car_line(g_set.car), x0, 236 * u, 34 * u, WHITE, SOFT, -1, 0);
    rows(c, x0, x1, 300 * u, 76 * u, N_OPTS, g_opt_row, kOptLabel, opt_value, O_NEXT);
    float px1 = c.X1 - 96 * u, px0 = px1 - 640 * u;
    showroom(c, g_set.car, px0, 256 * u, px1);
    car_panel(c, g_set.car, px0, 536 * u, px1);
    c.text(kOptHelp[g_opt_row], c.X0 + 96 * u, c.H - 120 * u, 22 * u, SOFT, SOFT, -1, 1);
    if (g_opt_row < O_NEXT) c.footer({{2, "Change"}, {3, "Choose"}, {0, "Change"}, {1, "Back"}});
    else c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

void course_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_course");
    c.quad(0, 0, c.X0 + 1100 * u, 0, c.X0 + 860 * u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * u);
    c.header(kCrumb, "COURSE", std::string("Rivals ") + kDiff[g_set.diff]);
    const int shown = 10;
    g_course_top = std::clamp(g_course_top, std::max(0, g_set.course - shown + 1), g_set.course);
    float x0 = c.X0 + 96 * u, x1 = x0 + 860 * u, rh = 60 * u, gap = 8 * u, y = 236 * u;
    for (int k = 0; k < shown && g_course_top + k < N_COURSES; k++) {
        int i = g_course_top + k;
        bool s = i == g_set.course;
        float shift = s ? 22 * u : 0, cy = y + rh * 0.5f;
        bool rev = strncmp(kCourses[i].file, "rev_", 4) == 0;
        c.card(x0 + shift, y, x1 + shift, y + rh, s, false, rev ? rgba(112, 112, 214) : rgba(0, 168, 168));
        uint32_t tc = s ? rgba(16, 18, 24) : WHITE;
        c.text(kCourses[i].name, x0 + shift + 56 * u, cy, 24 * u, tc, tc, -1, 0);
        y += rh + gap;
    }
    if (g_course_top > 0) c.text("...", x0 + 56 * u, 218 * u, 20 * u, DIM, DIM, -1, 1);
    if (g_course_top + shown < N_COURSES) c.text("...", x0 + 56 * u, y + 10 * u, 20 * u, DIM, DIM, -1, 1);
    // the race: course, laps (left / right), car and set-up
    float px1 = c.X1 - 96 * u, px0 = px1 - 640 * u, py = 236 * u;
    c.slant(px0, py, px1, py + 660 * u, 0, fe::PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py, px1, py + 6 * u, ACCENT, ACCENT_D);
    c.text("COURSE", px0 + 40 * u, py + 44 * u, 18 * u, DIM, DIM, -1, 1);
    c.text(kCourses[g_set.course].name, px0 + 40 * u, py + 86 * u, 32 * u, WHITE, SOFT, -1, 0);
    {   // the course's map (the direction of the lap shows a reversed course)
        float mx0 = px0 + 30 * u, mx1 = px1 - 30 * u, my0 = py + 116 * u, my1 = py + 396 * u;
        c.rect(mx0, my0, mx1, my1, rgba(0, 0, 0, 90), rgba(0, 0, 0, 120));
        fe_course_map(c, kCourses[g_set.course].file, mx0, my0, mx1, my1);
    }
    c.text("LAPS", px0 + 40 * u, py + 434 * u, 18 * u, DIM, DIM, -1, 1);
    float lx = px0 + 160 * u, ly = py + 482 * u;
    c.text(laps_line(), lx, ly, 34 * u, WHITE, SOFT, 0, 0);
    c.arrows(lx, ly, 120 * u, 14 * u, true);
    c.text("CAR", px0 + 40 * u, py + 540 * u, 18 * u, DIM, DIM, -1, 1);
    c.text(car_line(g_set.car), px0 + 40 * u, py + 578 * u, 26 * u, WHITE, SOFT, -1, 0);
    std::string sum = std::string(kTrans[g_set.trans]);
    if (colours() > 1) sum += "  /  colour " + std::to_string(colour() + 1);
    c.text(sum, px0 + 40 * u, py + 622 * u, 20 * u, SOFT, SOFT, -1, 1);
    c.footer({{2, "Laps"}, {3, "Course"}, {0, "Race"}, {1, "Back"}});
}

void starting_screen(FeCanvas& c) {
    fe_loading_screen(c, "CUSTOM RACE", kCourses[g_set.course].name, custom_race_subtitle());
}

}  // namespace

bool custom_race_fe_build(FeCanvas& c) {
    if (g_phase == START || g_phase == PRESSING) { starting_screen(c); return true; }
    if (g_phase != Phase::PANEL) return false;
    switch (g_page) {
    case PG_DIFF: diff_screen(c); break;
    case PG_CAR: list_screen(c); break;
    case PG_OPTS: opts_screen(c); break;
    case PG_COURSE: course_screen(c); break;
    }
    return true;
}
#endif
