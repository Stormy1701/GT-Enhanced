// Custom Race: any car on any course, with its own lap count and opponents
// picked to suit the car.
//
// Front end (GTOS). The Arcade Mode menu (0x8004E1A4: +0 count, +1 cursor,
// +4 items; items 8 bytes {flags, label}, the labels plain text) gets a
// seventh item, "Custom Race" (shown third, under Time Trial), from an item array in extension RAM. Its input
// (0x80022AF0 (menu, pad) -> item, -1 nothing, -2 back) is read by
// 0x80019BB4, which runs the item's action; picking ours opens the runtime's
// Custom Race screen (car, course, laps, difficulty, transmission)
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

struct Settings { int car = 0, course = 0, laps = 3, diff = 1, trans = 0, colour = 0; } g_set;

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
            else if (k == "difficulty") g_set.diff = v;
            else if (k == "transmission") g_set.trans = v;
            else if (k == "colour") g_set.colour = v;
        }
        fclose(f);
    }
    g_set.course = std::clamp(g_set.course, 0, N_COURSES - 1);
    g_set.laps = std::clamp(g_set.laps, 1, 50);
    g_set.diff = std::clamp(g_set.diff, 0, 2);
    g_set.trans = std::clamp(g_set.trans, 0, 1);
    g_set.colour = std::clamp(g_set.colour, 0, 63);
}

void save_settings() {
    if (FILE* f = fopen(settings_path().c_str(), "w")) {
        fprintf(f, "car=%d\ncourse=%d\nlaps=%d\ndifficulty=%d\ntransmission=%d\ncolour=%d\n", g_set.car,
                g_set.course, g_set.laps, g_set.diff, g_set.trans, g_set.colour);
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
    rt_log(0, "custom race: car %d (%s), %s, %d laps, difficulty %d, %s", g_set.car,
           car_ok(g_set.car) ? g_cars[(size_t)g_set.car].name.c_str() : "?", kCourses[g_set.course].file, g_set.laps,
           g_set.diff, g_set.trans ? "MT" : "AT");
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
    // Debug / headless: GT_CUSTOM=car,course,laps,difficulty,transmission starts at once.
    if (const char* e = dev_env("GT_CUSTOM")) {
        Settings s = g_set;
        sscanf(e, "%d,%d,%d,%d,%d", &s.car, &s.course, &s.laps, &s.diff, &s.trans);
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
}

int custom_race_laps() { return g_phase == RACING ? g_set.laps : 0; }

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

// The car summary panel: pure pitch-black #000000 with GT1 amber wireframe.
void car_panel(FeCanvas& c, int id, float x0, float y0, float x1) {
    float u = c.u, h = 256 * u;
    c.rect(x0, y0, x1, y0 + h, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y0 + h, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x1, y0 + 5 * u, GT_AMBER, GT_AMBER);
    if (!car_ok(id)) {
        c.text("Vehicle catalog initializes automatically", x0 + 36 * u, y0 + 72 * u, 22 * u, GT_RULE, GT_RULE, -1, 1);
        c.text("the first time any race or demo loads.", x0 + 36 * u, y0 + 110 * u, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
        c.text("Start one race (or allow the title demo to run).", x0 + 36 * u, y0 + 152 * u, 19 * u, DIM, DIM, -1, 1);
        return;
    }
    const CarInfo& ci = g_cars[(size_t)id];
    int m = maker_of(id);
    if (m >= 0) {
        c.logo(fe_maker_logo(kMakerIds[m].name), x0 + 58 * u, y0 + 44 * u, 46 * u);
        c.tracked_text(kMakerIds[m].name, x0 + 94 * u, y0 + 44 * u, 18 * u, 1.5f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    }
    if (ci.race) {
        c.rrect(x1 - 156 * u, y0 + 28 * u, x1 - 34 * u, y0 + 58 * u, 4 * u, GT_AMBER, GT_AMBER);
        c.layer();
        c.text("RACE SPEC", x1 - 95 * u, y0 + 43 * u, 14 * u, GT_BLACK, GT_BLACK, 0, 1);
    }
    float ncap = 32 * u, nroom = x1 - x0 - 72 * u, nw = c.text_w(ci.name, ncap, 1);
    if (nw > nroom) ncap *= nroom / nw;
    c.text(ci.name, x0 + 36 * u, y0 + 96 * u, ncap, WHITE, WHITE, -1, 1);
    c.rect(x0 + 36 * u, y0 + 128 * u, x1 - 36 * u, y0 + 129.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);

    char b[64];
    float xm = (x0 + x1) * 0.5f, y = y0 + 166 * u;
    snprintf(b, sizeof b, "%d PS", ci.ps);
    c.stat(x0 + 36 * u, xm - 18 * u, y, "POWER", b, 21 * u);
    snprintf(b, sizeof b, "%d kg", ci.kg);
    c.stat(xm + 18 * u, x1 - 36 * u, y, "WEIGHT", b, 21 * u);
    y += 50 * u;
    snprintf(b, sizeof b, "%.1f kg/PS", (double)ci.kg / std::max(1, ci.ps));
    c.stat(x0 + 36 * u, xm - 18 * u, y, "RATIO", b, 21 * u);
    snprintf(b, sizeof b, "%d rpm", ci.redline);
    c.stat(xm + 18 * u, x1 - 36 * u, y, "REDLINE", b, 21 * u);
}

const char* kCrumb = "ARCADE  /  CUSTOM RACE";

void diff_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_menu", 0.25f);
    c.header(kCrumb, "DIFFICULTY", "Records are not kept");
    static const struct { const char* name; uint32_t col; const char* desc; int dots; } kD[3] = {
        {"EASY", rgba(14, 128, 134), "Rivals a step slower than your machine by power-to-weight ratio.", 1},
        {"MATCHED", GT_AMBER_HI, "Rivals matched to your machine's power-to-weight ratio.", 2},
        {"HARD", rgba(204, 34, 30), "Rivals a step quicker. Race cars compete against race cars.", 3},
    };
    float cx = (c.X0 + c.X1) * 0.5f, x0 = cx - 440 * u, x1 = cx + 440 * u, rh = 148 * u, gap = 24 * u, y = 276 * u;
    for (int i = 0; i < 3; i++) {
        bool sel = i == g_set.diff;
        c.card(x0, y, x1, y + rh, sel, false, kD[i].col);
        uint32_t tc = sel ? GT_AMBER_HI : WHITE, dc = sel ? GT_RULE : GT_SILVER;
        c.layer();
        c.text(kD[i].name, x0 + 60 * u, y + 52 * u, 40 * u, tc, tc, -1, 1);
        float avail = x1 - x0 - 110 * u, cap = 20 * u, w = c.text_w(kD[i].desc, cap, 1);
        if (w > avail) cap *= avail / w;
        c.text(kD[i].desc, x0 + 60 * u, y + 106 * u, cap, dc, dc, -1, 1);
        for (int k = 0; k < 3; k++) {
            float bx = x1 - 68 * u - (2 - k) * 30 * u;
            uint32_t col = k < kD[i].dots ? (sel ? GT_AMBER_HI : kD[i].col) : rgba(80, 80, 86, 110);
            c.rect(bx, y + 36 * u, bx + 18 * u, y + 62 * u, col, col);
        }
        y += rh + gap;
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

void list_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage");
    c.header(kCrumb, "SELECT CAR", std::string("Rivals: ") + kDiff[g_set.diff]);

    // Rectangular GT1 amber manufacturer tab strip
    float x = c.X0 + 88 * u, ty = 198 * u;
    for (int m = 0; m < N_MAKERS; m++) {
        bool s = m == g_list_maker;
        float lw = 28 * u, w = c.text_w(kMakerIds[m].name, 16 * u, 1) + 26 * u + lw;
        c.rect(x, ty - 22 * u, x + w, ty + 22 * u, s ? GT_AMBER_HI : GT_BLACK, s ? GT_AMBER_HI : GT_BLACK);
        if (!s) c.box_line(x, ty - 22 * u, x + w, ty + 22 * u, 1.4f * u, GT_AMBER_DIM);
        c.layer();
        c.logo(fe_maker_logo(kMakerIds[m].name), x + 12 * u + lw * 0.5f, ty, lw, s ? 0xFFFFFFFF : 0xB4FFFFFF);
        uint32_t tc = s ? GT_BLACK : GT_RULE;
        c.text(kMakerIds[m].name, x + lw + (w - lw) * 0.5f + 2 * u, ty, 16 * u, tc, tc, 0, 1);
        x += w + 8 * u;
    }

    std::vector<int> v = maker_cars(g_list_maker);
    int n = (int)v.size();
    const int shown = 10;
    g_list_cur = std::clamp(g_list_cur, 0, std::max(0, n - 1));
    g_list_top = std::clamp(g_list_top, std::max(0, g_list_cur - shown + 1), g_list_cur);

    float x0 = c.X0 + 88 * u, x1 = x0 + 936 * u, y0 = 248 * u, y1 = 876 * u;
    const uint32_t OCHRE = rgba(196, 148, 36), SEL_MAROON = rgba(92, 14, 14);
    float rh = (y1 - y0) / (float)shown;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    for (int k = 0; k < shown; k++) {
        int idx = g_list_top + k;
        float ry0 = y0 + k * rh, ry1 = ry0 + rh, cy = (ry0 + ry1) * 0.5f;
        bool s = idx < n && idx == g_list_cur;
        if (s) c.rect(x0 + 2 * u, ry0 + 1 * u, x1 - 2 * u, ry1 - 1 * u, SEL_MAROON, SEL_MAROON);
        if (k > 0) {
            uint32_t sep = (s || (idx - 1 == g_list_cur && idx - 1 >= g_list_top)) ? OCHRE : rgba(120, 96, 36, 150);
            c.rect(x0 + 2 * u, ry0 - 0.8f * u, x1 - 2 * u, ry0 + 0.8f * u, sep, sep);
        }
        if (idx >= n) continue;
        int id = v[(size_t)idx];
        uint32_t tc = s ? GT_AMBER_HI : WHITE, vc = s ? GT_AMBER_HI : GT_SILVER;
        c.layer();
        float ncap = 22 * u, nroom = x1 - x0 - 260 * u, nw = c.text_w(g_cars[(size_t)id].name, ncap, 1);
        if (nw > nroom) ncap *= nroom / nw;
        c.text(g_cars[(size_t)id].name, x0 + 24 * u, cy, ncap, tc, tc, -1, 1);
        char b[48];
        snprintf(b, sizeof b, "%d PS   /   %d kg", g_cars[(size_t)id].ps, g_cars[(size_t)id].kg);
        c.text(b, x1 - 24 * u, cy, 18 * u, vc, vc, 1, 1);
    }
    c.box_line(x0, y0, x1, y1, 2.4f * u, OCHRE);
    c.arrows((x0 + x1) * 0.5f, y0 - 12 * u, y1 + 12 * u, g_list_top > 0, g_list_top + shown < n);

    char cnt[32];
    snprintf(cnt, sizeof cnt, "%d / %d", n ? g_list_cur + 1 : 0, n);
    c.text(cnt, x1, y1 + 26 * u, 17 * u, GT_SILVER, GT_SILVER, 1, 1);

    float px1 = c.X1 - 88 * u, px0 = px1 - 660 * u;
    int id = n ? v[(size_t)g_list_cur] : 0;
    showroom(c, id, px0, 248 * u, px1);
    car_panel(c, id, px0, 620 * u, px1);
    c.footer({{2, "Maker"}, {3, "Car"}, {0, "Select"}, {1, "Back"}});
}

// Upright rectangular GT1 label / value rows.
void rows(FeCanvas& c, float x0, float x1, float y, float rh, int n, int sel_row, const char* const* labels,
          std::string (*value)(int), int action_from) {
    float u = c.u, gap = 12 * u;
    for (int i = 0; i < n; i++) {
        if (i == action_from) y += 20 * u;
        bool sel = i == sel_row, action = i >= action_from;
        float cy = y + rh * 0.5f;
        c.card(x0, y, x1, y + rh, sel, false, action ? GT_AMBER_HI : GT_AMBER_DIM);
        uint32_t tc = sel ? GT_AMBER_HI : WHITE, vc = sel ? GT_AMBER_HI : GT_RULE;
        c.layer();
        c.text(labels[i], x0 + 54 * u, cy, 24 * u, tc, tc, -1, 1);
        if (!action) {
            std::string v = value(i);
            float vx = x1 - 76 * u;
            c.text(v, vx, cy, 24 * u, vc, vc, 1, 1);
            if (sel) c.arrows(vx - c.text_w(v, 24 * u, 1) * 0.5f, cy, c.text_w(v, 24 * u, 1) * 0.5f + 22 * u, 12 * u, true);
        }
        y += rh + gap;
    }
}

void opts_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage");
    c.header(kCrumb, "CAR SET-UP", std::string("Rivals: ") + kDiff[g_set.diff]);
    float x0 = c.X0 + 88 * u, x1 = x0 + 936 * u;
    std::string cline = car_line(g_set.car);
    float ccap = 32 * u, cw = c.text_w(cline, ccap, 1);
    if (cw > x1 - x0 && cw > 0.0f) ccap *= (x1 - x0) / cw;
    c.text(cline, x0, 224 * u, ccap, WHITE, WHITE, -1, 1);
    c.rect(x0, 256 * u, x1, 257.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
    rows(c, x0, x1, 288 * u, 74 * u, N_OPTS, g_opt_row, kOptLabel, opt_value, O_NEXT);
    float px1 = c.X1 - 88 * u, px0 = px1 - 660 * u;
    showroom(c, g_set.car, px0, 248 * u, px1);
    car_panel(c, g_set.car, px0, 620 * u, px1);
    c.rect(x0, 842 * u, x0 + 6 * u, 882 * u, GT_AMBER, GT_AMBER);
    c.text(kOptHelp[g_opt_row], x0 + 22 * u, 862 * u, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
    if (g_opt_row < O_NEXT) c.footer({{2, "Change"}, {3, "Choose"}, {0, "Change"}, {1, "Back"}});
    else c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

void course_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_course");
    c.header(kCrumb, "SELECT COURSE", std::string("Rivals: ") + kDiff[g_set.diff]);
    const int shown = 11;
    g_course_top = std::clamp(g_course_top, std::max(0, g_set.course - shown + 1), g_set.course);
    float x0 = c.X0 + 88 * u, x1 = x0 + 916 * u, y0 = 216 * u, y1 = 888 * u;
    const uint32_t OCHRE = rgba(196, 148, 36), SEL_MAROON = rgba(92, 14, 14);
    float rh = (y1 - y0) / (float)shown;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    for (int k = 0; k < shown; k++) {
        int i = g_course_top + k;
        float ry0 = y0 + k * rh, ry1 = ry0 + rh, cy = (ry0 + ry1) * 0.5f;
        bool s = i < N_COURSES && i == g_set.course;
        if (s) c.rect(x0 + 2 * u, ry0 + 1 * u, x1 - 2 * u, ry1 - 1 * u, SEL_MAROON, SEL_MAROON);
        if (k > 0) {
            uint32_t sep = (s || (i - 1 == g_set.course && i - 1 >= g_course_top)) ? OCHRE : rgba(120, 96, 36, 150);
            c.rect(x0 + 2 * u, ry0 - 0.8f * u, x1 - 2 * u, ry0 + 0.8f * u, sep, sep);
        }
        if (i >= N_COURSES) continue;
        bool rev = strncmp(kCourses[i].file, "rev_", 4) == 0;
        uint32_t badge_c = rev ? rgba(132, 118, 224) : rgba(14, 142, 148);
        c.rect(x0 + 16 * u, cy - 13 * u, x0 + 24 * u, cy + 13 * u, badge_c, badge_c);
        uint32_t tc = s ? GT_AMBER_HI : WHITE;
        c.layer();
        c.text(kCourses[i].name, x0 + 42 * u, cy, 23 * u, tc, tc, -1, 1);
        if (rev) c.text("REVERSE", x1 - 24 * u, cy, 14 * u, s ? GT_AMBER_HI : rgba(172, 162, 236), s ? GT_AMBER_HI : rgba(172, 162, 236), 1, 1);
    }
    c.box_line(x0, y0, x1, y1, 2.4f * u, OCHRE);
    c.arrows((x0 + x1) * 0.5f, y0 - 12 * u, y1 + 12 * u, g_course_top > 0, g_course_top + shown < N_COURSES);

    // Right: GT1 amber-framed circuit map, lap count selector, and chosen machine
    float px1 = c.X1 - 88 * u, px0 = px1 - 680 * u, py0 = 216 * u, py1 = 888 * u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER_DIM);
    c.rect(px0, py0, px1, py0 + 5 * u, GT_AMBER, GT_AMBER);
    float proom = px1 - px0 - 72 * u;
    c.tracked_text("CIRCUIT", px0 + 36 * u, py0 + 42 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float crcap = 28 * u, crw = c.text_w(kCourses[g_set.course].name, crcap, 1);
    if (crw > proom && crw > 0.0f) crcap *= proom / crw;
    c.text(kCourses[g_set.course].name, px0 + 36 * u, py0 + 84 * u, crcap, WHITE, WHITE, -1, 1);
    fe_course_map(c, kCourses[g_set.course].file, px0 + 36 * u, py0 + 114 * u, px1 - 36 * u, py0 + 394 * u);
    c.layer();

    c.rect(px0 + 36 * u, py0 + 416 * u, px1 - 36 * u, py0 + 417.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
    c.tracked_text("RACE DISTANCE", px0 + 36 * u, py0 + 452 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float lx = px0 + 168 * u, ly = py0 + 498 * u;
    c.text(laps_line(), lx, ly, 32 * u, GT_AMBER_HI, GT_AMBER_HI, 0, 1);
    c.arrows(lx, ly, 124 * u, 13 * u, true);

    c.rect(px0 + 36 * u, py0 + 538 * u, px1 - 36 * u, py0 + 539.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
    c.tracked_text("MACHINE", px0 + 36 * u, py0 + 572 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    std::string mline = car_line(g_set.car);
    float mcap = 24 * u, mw = c.text_w(mline, mcap, 1);
    if (mw > proom && mw > 0.0f) mcap *= proom / mw;
    c.text(mline, px0 + 36 * u, py0 + 610 * u, mcap, WHITE, WHITE, -1, 1);
    std::string sum = std::string(kTrans[g_set.trans]);
    if (colours() > 1) sum += "   /   Color " + std::to_string(colour() + 1);
    c.text(sum, px0 + 36 * u, py0 + 646 * u, 18 * u, GT_SILVER, GT_SILVER, -1, 1);
    c.footer({{2, "Laps"}, {3, "Course"}, {0, "Start Race"}, {1, "Back"}});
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
