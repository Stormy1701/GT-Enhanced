// The Arcade front end redrawn: see front_end.h.
//
// GTOS screens are a stack: ctx = *(0x80078638), ctx+256 s8 depth, ctx+192 +
// 4 * depth the descriptor on top ({0x200, ?, update, draw, init, exit, ?},
// pushed by 0x80013C00, popped by 0x80013C50):
//   0x8004E3F4 Arcade menu     menu 0x8004E1A4 {count, cursor, .., +4 items: 8 bytes {flags, label}}
//   0x8004E410 difficulty      menu 0x8004E22C {count 3, cursor}
//   0x8004E42C manufacturer    menu 0x8004E204 {count, cursor}; its cursor is the maker (0x80078883)
//   0x8004E448 car             menu 0x8004E4CC {count, cursor = car}; step 0x80079360: 1 car,
//                              2 driving style (0x8004E51C +12 choice), 24 transmission (0x8004E52C +12);
//                              colour 0x80079320 of 0x80079328; the 3D car turns by 0x8007931C
//   0x8004E464 course          menu 0x8004E2C4 {count, cursor, .., +8 items: 12 bytes {flags (0x40
//                              locked), badge, name}} (moved to ext RAM by arcade_courses.cpp)
// Arcade mode 0x80078881: 0 single race, 1 time trial, 2 two players, 6 Hi-Fi.
// Arcade cars 0x8004DFE4: [maker 0..9][car 0..3], 10 bytes {maker, ?, top speed, acceleration,
// handling (0x37..0xFF in five steps), 0, name picture, 0, u16 power (PS)}. GTMAIN keeps the
// same table and turns (maker, car) into its own car id (kCars below, found by racing each).
#include "rt.h"
#include "front_end.h"
#include "render.h"
#ifndef GT_HEADLESS_ONLY
#include "news.h"
#endif
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int config_int(const char* key, int def);
bool custom_race_panel_open();
bool custom_race_starting();
bool custom_race_car_info(int id, int& ps, int& kg);
bool custom_race_active();
const char* custom_race_title();
std::string custom_race_subtitle();
uint64_t gt_track_last_vblank();
extern DisplayInfo g_last_display;
std::string arcade_course_file(int index);   // arcade_courses.cpp

// The renderer saw one of the title screen's item uploads (336 x 40).
uint64_t g_title_items_vblank = ~0ull;
void fe_note_upload(int w, int h) {
    if (w == 336 && h == 40) g_title_items_vblank = g_cpu.cycles / CYCLES_PER_FRAME;
}

namespace {

constexpr uint32_t OS_CTX_PTR = 0x80078638;
constexpr uint32_t SCR_ARCADE = 0x8004E3F4, SCR_DIFF = 0x8004E410, SCR_MAKER = 0x8004E42C, SCR_CAR = 0x8004E448,
                   SCR_COURSE = 0x8004E464;
// screens of text and buttons, redrawn from what they print (text_screen)
constexpr uint32_t SCR_OPTIONS = 0x8004E82C, SCR_REPLAY_THEATER = 0x8004E894, SCR_MEMCARD = 0x8004DD3C;
constexpr uint32_t SCR_2P_CARS = 0x8004E480;   // 2 player battle: both players' maker, car, style (split screen)
constexpr uint32_t MENU_ARCADE = 0x8004E1A4, MENU_DIFF = 0x8004E22C, MENU_MAKER = 0x8004E204, MENU_CAR = 0x8004E4CC,
                   MENU_COURSE = 0x8004E2C4, MENU_STYLE = 0x8004E51C, MENU_TRANS = 0x8004E52C;
constexpr uint32_t ARC_MODE = 0x80078881, ARC_DIFF = 0x80078882, ARC_MAKER = 0x80078883, ARC_CAR = 0x80078885;
constexpr uint32_t CAR_STEP = 0x80079360, CAR_COLOUR = 0x80079320, CAR_COLOURS = 0x80079328, CAR_TABLE = 0x8004DFE4;

// GT mode (GTMENU) town map: location table *(0x800A7600) of {x, y, w, h}
// (u16, 640 x 480 map space), count 0x800A75F4 (16), cursor (the location)
// 0x800A75FC, the arrow gliding to it 0x800A75F0 / 0x800A75F8; credits
// 0x8009B8F4, day 0x8009B8F8. 0x80028B18 (hooked) is the map's input, run every frame the
// map has the pad.
constexpr uint32_t GT_LOC_TABLE = 0x800A7600, GT_LOC_COUNT = 0x800A75F4, GT_LOC_CUR = 0x800A75FC,
                   GT_ARROW_X = 0x800A75F0, GT_ARROW_Y = 0x800A75F8, GT_CREDITS = 0x8009B8F4,
                   GT_DAYS = 0x8009B8F8;
uint64_t g_gt_map_vblank = ~0ull;
// Every GTMENU screen works like the map: its buttons are the same table of
// {x, y, w, h} (640 x 480), the cursor the button under the pointer, the
// pointer gliding at 0x800A75F0 / F8. The screen shown is 0x800A7854 (the one
// before it 0x800A7850): 1 the town map, 8 the licence classes, ...
constexpr uint32_t GT_SCR_ID = 0x800A7854, GT_SCR_PREV = 0x800A7850;

const char* module() {
    const char* m = nullptr;
    dispatch_lookup(0x80010000u, &m);
    return m ? m : "";
}
uint64_t vblank() { return g_cpu.cycles / CYCLES_PER_FRAME; }
bool ram_ptr(uint32_t p) { return (p >= 0x80010000u && p < 0x80200000u) || (p >= 0x80800000u && p < 0x81000000u); }

std::string read_str(uint32_t p, int max = 48) {
    std::string s;
    if (!ram_ptr(p)) return s;
    for (int i = 0; i < max; i++) {
        char ch = (char)mem_r8(p + (uint32_t)i);
        if (!ch) break;
        s += ch;
    }
    return s;
}

// ---- the Arcade's cars -------------------------------------------------------

struct Maker { const char* name; const char* country; };
const Maker kMakers[10] = {
    {"NISSAN", "Japan"}, {"HONDA / ACURA", "Japan"}, {"MAZDA", "Japan"}, {"MITSUBISHI", "Japan"},
    {"ASTON MARTIN", "England"}, {"CHEVROLET", "U.S.A."}, {"TOYOTA", "Japan"}, {"SUBARU", "Japan"},
    {"DODGE", "U.S.A."}, {"TVR", "England"},
};
struct ArcCar { const char* name; const char* drive; char cls; int id; const char* badge; };
// As the game's car-name art spells them (shortened), class and drivetrain as
// its car screen shows them, GTMAIN car id (weight), and the badge where the
// maker's line-up mixes two (Honda / Acura).
const ArcCar kCars[10][4] = {
    {{"Skyline GT-R V-spec", "4WD", 'A', 213, nullptr}, {"Fairlady Z Twin Turbo", "FR", 'A', 239, nullptr},
     {"180SX Type X", "FR", 'B', 182, nullptr}, {"Primera 2.0Te", "FF", 'C', 197, nullptr}},
    {{"NSX Type S", "MR", 'A', 105, "ACURA"}, {"Prelude VTEC", "FF", 'B', 115, "HONDA"},
     {"Integra Type R", "FF", 'B', 94, "ACURA"}, {"Civic 3-Door Si", "FF", 'C', 82, "HONDA"}},
    {{"efini RX-7 Type RB", "FR", 'A', 19, nullptr}, {"Savanna RX-7 III", "FR", 'B', 21, nullptr},
     {"Eunos Roadster", "FR", 'C', 34, nullptr}, {"Roadster RS", "FR", 'C', 43, nullptr}},
    {{"GTO Twin Turbo", "4WD", 'A', 148, nullptr}, {"Eclipse", "FF", 'B', 130, nullptr},
     {"FTO GPX", "FF", 'B', 136, nullptr}, {"Mirage Asti RX", "FF", 'C', 167, nullptr}},
    {{"DB7 Coupe", "FR", 'A', 120, nullptr}, {"DB7 Volante", "FR", 'A', 122, nullptr},
     {"DB7 Coupe", "FR", 'A', 120, nullptr}, {"DB7 Volante", "FR", 'A', 122, nullptr}},
    {{"Camaro Z28", "FR", 'A', 52, nullptr}, {"Corvette", "FR", 'A', 54, nullptr},
     {"Corvette Grand Sport", "FR", 'A', 56, nullptr}, {"Corvette 427 Coupe", "FR", 'A', 51, nullptr}},
    {{"Supra RZ", "FR", 'A', 325, nullptr}, {"Celica GT-Four", "4WD", 'A', 292, nullptr},
     {"MR2 GT-S", "MR", 'A', 310, nullptr}, {"Soarer 2.5GT-T", "FR", 'B', 316, nullptr}},
    {{"Impreza WRX STi Version III", "4WD", 'A', 249, nullptr}, {"Legacy RS Touring Sedan", "4WD", 'A', 268, nullptr},
     {"Impreza Wagon WRX STi", "4WD", 'A', 253, nullptr}, {"Legacy GT-B Touring Wagon", "4WD", 'A', 266, nullptr}},
    {{"Concept Car", "FR", 'A', 60, nullptr}, {"Viper GTS", "FR", 'A', 61, nullptr},
     {"Viper RT/10", "FR", 'A', 63, nullptr}, {"Concept Car", "FR", 'A', 60, nullptr}},
    {{"Cerbera", "FR", 'A', 338, nullptr}, {"Griffith 500", "FR", 'A', 340, nullptr},
     {"Griffith 4.0", "FR", 'A', 342, nullptr}, {"Cerbera", "FR", 'A', 338, nullptr}},
};
const int kCarCount[10] = {4, 4, 4, 4, 2, 4, 4, 4, 3, 3};
const char* badge(int maker, int car) { return kCars[maker][car].badge ? kCars[maker][car].badge : kMakers[maker].name; }
// The car screen's horsepower: PS x 0.986, rounded down.
int hp_of(int ps) { return ps * 98632 / 100000; }

struct ArcRec { int maker = 0, top = 0, accel = 0, handling = 0, ps = 0; bool ok = false; };
ArcRec arc_rec(int maker, int car) {
    ArcRec r;
    if (maker < 0 || maker > 9 || car < 0 || car > 3) return r;
    uint32_t a = CAR_TABLE + 40u * (uint32_t)maker + 10u * (uint32_t)car;
    auto step = [](int b) { return std::clamp((b - 0x37 + 0x32) / 0x32, 0, 5); };   // 0x37 -> 1 .. 0xFF -> 5
    r.maker = mem_r8(a);
    r.top = step(mem_r8(a + 2));
    r.accel = step(mem_r8(a + 3));
    r.handling = step(mem_r8(a + 4));
    r.ps = mem_r16(a + 8);
    r.ok = r.ps > 0 && r.ps < 1000;
    return r;
}

// ---- strings the game printed (course name, length, records) ----------------

struct Str { int font, x, y; std::string s; };
std::vector<Str> g_str_pending, g_str_shown;
// with their drawn box and colour, and the game's untextured boxes (redrawn text screens)
using PStr = FeString;
using PBox = FeBox;
using PSpr = FeSprite;
std::vector<PStr> g_pstr_pending, g_pstr_shown;
std::vector<PBox> g_box_pending, g_box_shown;
std::vector<PSpr> g_spr_pending, g_spr_shown;

// ---- screen state ---------------------------------------------------------------

int g_cached_screen = FE_NONE;
uint64_t g_cached_at = ~0ull;
uint64_t g_load_vblank = ~0ull;   // GTMAIN's loading task last drew its text
uint64_t g_exec_vblank = 0;       // GTMAIN started

// GTMAIN is loading: its loading task draws, or a Custom Race has not drawn
// the course yet since GTMAIN started.
bool loading_now() {
    if (strcmp(module(), "gtmain") != 0) return false;
    uint64_t now = vblank();
    if (g_load_vblank != ~0ull && now >= g_load_vblank && now - g_load_vblank <= 6) return true;
    return custom_race_active() && gt_track_last_vblank() == ~0ull && now - g_exec_vblank < 60 * 60;
}

// GTMAIN's loading task draws for only a few frames; the game then loads
// with nothing on screen (a licence test: ~200 frames until the briefing).
// The loading screen holds over that, and over GTMAIN's start before the
// task draws, until the game shows a screen (any detected one ends it), the
// track draws, or 30 s.
bool g_load_hold = false;
bool loading_held() {
    if (strcmp(module(), "gtmain") != 0) return false;
    uint64_t now = vblank(), tr = gt_track_last_vblank();
    if (g_load_vblank == ~0ull) return now - g_exec_vblank < 90 && tr == ~0ull;   // GTMAIN starting up
    if (!g_load_hold) return false;
    if ((tr != ~0ull && tr >= g_load_vblank) || now - g_load_vblank > 60 * 30) g_load_hold = false;
    return g_load_hold;
}

int detect_base() {
#ifdef GT_HEADLESS_ONLY
    static const bool on = false;
#else
    static const bool on = config_int("video.front_end", 1) != 0 && config_int("video.menu_art", 1) != 0;
#endif
    if (g_cfg.headless) return FE_NONE;
    // Original Game: every screen is the game's own, Options included (the way
    // back is the runtime's panel, ingame_menu.cpp)
    if (g_cfg.original_game) return FE_NONE;
    if (custom_race_panel_open() || custom_race_starting()) return FE_CUSTOM;   // always in the new style
    if (loading_now() && (on || custom_race_active())) return FE_LOADING;
    if (!on) return FE_NONE;
    if (strcmp(module(), "gtmain") == 0) {
        int g = gt_prize_active()      ? FE_GTPRIZE
                : gt_new_car_active()  ? FE_GTNEWCAR
                : gt_champion_active() ? FE_GTCHAMP
                : gt_race_prize_active() ? FE_GTRPRIZE
                : gt_result_active()   ? FE_GTRESULT
                : gt_brief_active()    ? FE_GTBRIEF
                : gt_keyboard_active() ? FE_GTKEYS
                : gt_files_active()    ? FE_GTFILES
                : gt_card_active()     ? FE_GTCARD
                : gt_records_active()  ? FE_GTRECORDS
                : gt_post_active()     ? FE_GTPOST
                : gt_prerace_active()  ? FE_GTPRE
                                       : FE_NONE;
        if (g != FE_NONE) {
            g_load_hold = false;
            return g;
        }
        return loading_held() ? FE_LOADING : FE_NONE;
    }
    // the title screen: its four items are uploaded over the movie every frame
    if (g_title_items_vblank != ~0ull && vblank() - g_title_items_vblank <= 8 && strcmp(module(), "gtos") == 0)
        return FE_TITLE;
    if (strcmp(module(), "gtmenu") == 0) {
        // 0x80028B18 runs on the GTHTML pages too, and a page can have 16 buttons
        // as well (the time trial's second page): the screen id tells the map.
        bool map = g_gt_map_vblank != ~0ull && vblank() - g_gt_map_vblank <= 4 && mem_r32(GT_LOC_COUNT) == 16 &&
                   (mem_r32(GT_SCR_ID) & 0xFFFF) == 1 && ram_ptr(mem_r32(GT_LOC_TABLE));
        if (map) return FE_GT_HOME;
        uint32_t id = mem_r32(GT_SCR_ID);
        {   // debug: GT_SCRLOG=1 logs the GTMENU screen as it changes
            static const bool slog = dev_env("GT_SCRLOG") != nullptr;
            static uint32_t last = ~0u;
            if (slog && id != last) {
                rt_log(0, "gtmenu screen %x (from %x) buttons %d at %llu", id, mem_r32(GT_SCR_PREV), (int)mem_r32(GT_LOC_COUNT),
                       (unsigned long long)vblank());
                last = id;
            }
            static uint32_t last_sig = 0;   // the button table as it changes
            uint32_t n = mem_r32(GT_LOC_COUNT), t = mem_r32(GT_LOC_TABLE), sig = n * 2654435761u ^ t ^ id;
            if (slog && n <= 32 && ram_ptr(t)) {
                for (uint32_t i = 0; i < n; i++) sig = sig * 31 + mem_r32(t + 8 * i) + mem_r32(t + 8 * i + 4) * 7;
                if (sig != last_sig) {
                    std::string b;
                    char tmp[48];
                    for (uint32_t i = 0; i < n; i++) {
                        snprintf(tmp, sizeof tmp, " [%d %d %d %d]", mem_r16(t + 8 * i), mem_r16(t + 8 * i + 2), mem_r16(t + 8 * i + 4),
                                 mem_r16(t + 8 * i + 6));
                        b += tmp;
                    }
                    rt_log(0, "gtmenu buttons %x cur %d:%s", id, (int)mem_r32(0x800A75FC), b.c_str());
                    last_sig = sig;
                }
            }
        }
        if (gt_screen_redrawn(id)) return FE_GTSCR;
        return FE_NONE;
    }
    if (strcmp(module(), "gtos") != 0) return FE_NONE;
    uint32_t ctx = mem_r32(OS_CTX_PTR);
    if (!ram_ptr(ctx)) return FE_NONE;
    int depth = (int8_t)mem_r8(ctx + 256);
    if (depth < 1 || depth > 15) return FE_NONE;
    uint32_t top = mem_r32(ctx + 192 + 4 * (uint32_t)depth);
    {   // debug: GT_SCRLOG=1 logs the GTOS screen stack's top as it changes
        static const bool slog = dev_env("GT_SCRLOG") != nullptr;
        static uint32_t last_top = 0;
        if (slog && top != last_top) {
            rt_log(0, "gtos screen %08x depth %d (mode %d) at %llu", top, depth, mem_r8(ARC_MODE), (unsigned long long)vblank());
            last_top = top;
        }
    }
    if (top == SCR_ARCADE) return FE_ARCADE;
    if (top == SCR_OPTIONS || top == SCR_REPLAY_THEATER || top == SCR_MEMCARD || top == SCR_2P_CARS) return FE_TEXTSCR;
    int mode = mem_r8(ARC_MODE);
    if (mode == 2 && top == SCR_COURSE) return FE_COURSE;   // 2 player battle's course select is the same screen
    if (mode != 0 && mode != 1) return FE_NONE;   // Hi-Fi keeps the game's own screens   // two players and Hi-Fi keep the game's own screens
    switch (top) {
    case SCR_DIFF: return FE_DIFFICULTY;
    case SCR_MAKER: return FE_MAKER;
    case SCR_CAR: return FE_CAR;
    case SCR_COURSE: return FE_COURSE;
    }
    return FE_NONE;
}

// Between the title and GT mode the game leaves its own screen up while the
// next part loads: the title movie's last frame (with the old items) after
// Simulation Mode is chosen, the old town map after EXIT. A loading screen
// holds over it until the next redrawn screen shows (or the game shows one
// of its own: a memory card message in GTOS, anything GTMENU draws first).
int g_hold = 0;                      // 1 into GT mode, 2 out to the title
uint64_t g_hold_from = 0;
int g_last_base = FE_NONE, g_last_cursor = -1;
uint64_t g_gtmenu_shown = ~0ull;     // a redrawn GTMENU screen (map or page) was last detected
std::vector<FeOp> g_keep_ops;        // and the frame built for it (fe_build)
std::vector<FeOp> g_gate_ops;        // the last redrawn frame of any screen (fe_gate_build)
uint64_t g_gate_built = ~0ull;       // and when
// Back from a GTOS menu screen (Options, Replay Theater, memory card, Arcade menu) to
// the title: the screen stack empties at once, but the game slides its old window
// away for ~25 frames, then shows nothing until the title (~100 frames). The last
// redrawn frame fades to black over that instead (FE_FADE).
uint64_t g_os_out = ~0ull;           // the stack emptied under a redrawn GTOS screen
uint64_t g_fade_t = 0;               // frames into the fade (fe_build)

int os_depth() {
    if (strcmp(module(), "gtos") != 0) return -1;
    uint32_t ctx = mem_r32(OS_CTX_PTR);
    if (!ram_ptr(ctx)) return -1;
    return (int8_t)mem_r8(ctx + 256);
}

int detect() {
    int s = detect_base();
    uint64_t now = vblank();
    {
        static const bool hlog = dev_env("GT_HOLDLOG") != nullptr;
        static int last = -1;
        if (hlog && s != last) rt_log(0, "fe base %d -> %d at %llu mod '%s'", last, s, (unsigned long long)now, module());
        last = s;
    }
    if (s == FE_GT_HOME || s == FE_GTSCR) g_gtmenu_shown = now;
    if (s != FE_NONE) {
        g_hold = 0;
        g_os_out = ~0ull;
        g_last_base = s;
        g_last_cursor = s == FE_TITLE ? (mem_r8(0x8004DACC) & 3) : s == FE_GT_HOME ? (int)mem_r32(GT_LOC_CUR) : -1;
        return s;
    }
    if (!g_hold && g_last_base != FE_NONE) {
        if (g_last_base == FE_TITLE && g_last_cursor == 2) g_hold = 1;
        else if (g_last_base == FE_GT_HOME && g_last_cursor == 1) g_hold = 2;
        if (g_hold) g_hold_from = now;
    }
    if ((g_last_base == FE_TEXTSCR || g_last_base == FE_ARCADE) && os_depth() == 0) g_os_out = now;
    g_last_base = FE_NONE;
    if (g_os_out != ~0ull) {
        if (os_depth() == 0 && now - g_os_out < 180) {
            g_fade_t = now - g_os_out;
            return FE_FADE;
        }
        g_os_out = ~0ull;
    }
    // GTMENU changes page in steps (the screen id, then the button table, then
    // what it draws), so for a few frames neither page is recognised: keep the
    // last one up over that instead of the game's own screen (map <-> home:
    // 7 and 16 frames).
    if (!g_hold && g_gtmenu_shown != ~0ull && now - g_gtmenu_shown <= 30 && !strcmp(module(), "gtmenu")) return FE_KEEP;
    if (!g_hold) return FE_NONE;
    const char* m = module();
    static std::string mod;
    static uint64_t mod_since = 0;   // the program running now started (detect's own count)
    if (mod != m) { mod = m; mod_since = now; }
    uint64_t in_mod = now - mod_since;
    bool keep = now - g_hold_from < 60 * 20;
    if (g_hold == 1) {
        if (!strcmp(m, "gtos")) keep = keep && (g_last_display.depth24 || now - g_hold_from < 30);
        else if (!strcmp(m, "gtmenu")) keep = keep && in_mod < 400;
        else keep = false;
    } else {
        if (!strcmp(m, "gtos")) keep = keep && in_mod < 300;
        else keep = keep && !strcmp(m, "gtmenu");
    }
    static const bool hlog = dev_env("GT_HOLDLOG") != nullptr;
    if (hlog) rt_log(0, "hold %d mod '%s' d24 %d en %d since %llu exec %llu keep %d", g_hold, m, g_last_display.depth24,
                     g_last_display.enabled, (unsigned long long)(now - g_hold_from), (unsigned long long)in_mod, keep);
    if (!keep) { g_hold = 0; return FE_NONE; }
    return FE_HOLD;
}

// All ten Arcade makers (the bonus ones too) with everything unlocked
// (game.unlock_all; debug: GT_FE_ALLMAKERS=1).
void arcade_all_makers() {
    const bool all = g_cfg.unlock_all_tracks || dev_env("GT_FE_ALLMAKERS") != nullptr;
    if (all && strcmp(module(), "gtos") == 0 && mem_r8(MENU_MAKER) >= 6 && mem_r8(MENU_MAKER) < 10) mem_w8(MENU_MAKER, 10);
}

}  // namespace

int fe_screen() {
    uint64_t now = vblank();
    if (now != g_cached_at) {
        g_cached_at = now;
        int was = g_cached_screen;
        g_cached_screen = detect();
        static const bool slog = dev_env("GT_SCRLOG") != nullptr;   // debug: the redrawn screen as it changes
        if (slog && was != g_cached_screen) rt_log(0, "fe screen %d -> %d at %llu (%s)", was, g_cached_screen, (unsigned long long)now, module());
    }
    return g_cached_screen;
}

// GTOS takes Circle as well as Cross for OK on its menus; the redrawn screens
// show B (Circle) as Back, so the pad hands it to the game as Triangle (its
// Back) there.
bool fe_circle_is_back() {
    int s = fe_screen();
    return s == FE_ARCADE || s == FE_DIFFICULTY || s == FE_MAKER || s == FE_CAR || s == FE_COURSE || s == FE_TEXTSCR || s == FE_GTBRIEF ||
           s == FE_GTSCR;
}

// ---- the title's Quit Game -------------------------------------------------------
//
// The redrawn title has a fifth item under its two rows: Quit Game. The
// game's own cursor (0x8004DACC) stays on the item above it while Quit Game
// is chosen: Down from the bottom row picks it (the game never sees that
// press), and while it is picked the game sees an idle pad but for Up, which
// goes back. Cross / Circle quits.
namespace {
bool g_title_quit = false;
uint16_t g_title_prev = 0;
uint16_t g_title_swallow = 0;   // Up that left Quit Game: not the game's until let go
}  // namespace

bool fe_title_quit_chosen() { return g_title_quit; }
std::atomic<bool> g_title_se{false};   // the cursor moved to / from Quit Game: its sound (hook_title_input)

// ---- the title's news tile: pad side ----------------------------------------------
//
// L1 / R1 turn the tile to the previous / next item (the tabs on its header).
// Up from the top row of items selects the tile (the game never sees that press);
// Cross then opens the item in the reader, Down / Circle go back to the items.
// In the reader Up / Down scroll, L1 / R1 change item, Circle / Cross / Triangle
// close it. While the tile or the reader has the pad, the game sees an idle pad.
// The pad only asks (steps / scroll); the tile's drawing (render thread) applies them.
namespace news_ui {
std::atomic<int> step{0};          // L1 / R1 presses not yet applied
std::atomic<int> scroll{0};        // reader lines to scroll, not yet applied
std::atomic<bool> focus{false};    // the tile is selected
std::atomic<bool> reading{false};  // the reader is open
std::atomic<bool> shown{false};    // the tile is on the title (drawing says)
int repeat = 0;                    // Up / Down held in the reader (polls)
}  // namespace news_ui

void host_request_quit();
bool fe_title_pad(uint8_t& lo, uint8_t& hi) {
#ifdef GT_HEADLESS_ONLY
    (void)lo, (void)hi;
    return false;
#else
    uint16_t held = (uint16_t)~(lo | (uint16_t)hi << 8);
    uint16_t edge = held & (uint16_t)~g_title_prev;
    g_title_prev = held;
    if (g_cfg.original_game || fe_screen() != FE_TITLE) {
        g_title_quit = false;
        g_title_swallow = 0;
        news_ui::focus = news_ui::reading = false;
        return false;
    }
    enum : uint16_t { B_UP = 0x0010, B_DOWN = 0x0040, B_L1 = 0x0400, B_R1 = 0x0800, B_TRIANGLE = 0x1000, B_CIRCLE = 0x2000,
                      B_CROSS = 0x4000 };
    g_title_swallow &= held;
    bool news = news_ui::shown;
    if (!news) news_ui::focus = news_ui::reading = false;
    if (news) {
        if (edge & B_L1) news_ui::step--;
        if (edge & B_R1) news_ui::step++;
        hi |= (uint8_t)((B_L1 | B_R1) >> 8);   // not the game's
    }
    // 0x8004DAD0: the title's idle countdown (vblanks; a press puts it back to 1800,
    // at 0 the attract demo starts). Held up while the news has the pad, which the
    // game sees idle, and on L1 / R1, which it never sees.
    if (news_ui::reading || news_ui::focus || (news && (edge & (B_L1 | B_R1))))
        if (mem_r16(0x8004DAD0) < 1800) mem_w16(0x8004DAD0, 1800);
    if (news_ui::reading) {
        if (edge & (B_CIRCLE | B_CROSS | B_TRIANGLE)) {
            news_ui::reading = false;
        } else if (held & (B_UP | B_DOWN)) {
            int r = news_ui::repeat++;
            if ((edge & (B_UP | B_DOWN)) || (r >= 18 && r % 4 == 0)) news_ui::scroll += (held & B_DOWN) ? 1 : -1;
        } else {
            news_ui::repeat = 0;
        }
        lo = hi = 0xFF;
        return true;
    }
    if (news_ui::focus) {
        if (edge & B_CROSS) news_ui::reading = true, news_ui::repeat = 0;
        else if (edge & (B_DOWN | B_CIRCLE)) news_ui::focus = false, g_title_swallow = held & (B_DOWN | B_CIRCLE);
        lo = hi = 0xFF;
        return true;
    }
    if (!g_title_quit) {
        if (g_title_swallow) {
            lo |= (uint8_t)g_title_swallow;
            hi |= (uint8_t)(g_title_swallow >> 8);
        }
        if (news && (edge & B_UP) && (mem_r8(0x8004DACC) & 3) < 2) {
            news_ui::focus = true;
            lo |= (uint8_t)B_UP;   // not the game's
            return true;
        }
        if ((edge & B_DOWN) && (mem_r8(0x8004DACC) & 3) >= 2) {
            g_title_quit = true;
            g_title_se = true;
            lo |= (uint8_t)B_DOWN;   // not the game's
            return true;
        }
        return false;
    }
    if (edge & (B_CROSS | B_CIRCLE)) host_request_quit();
    else if (edge & B_UP) g_title_quit = false, g_title_swallow = B_UP, g_title_se = true;
    lo = hi = 0xFF;   // the game sees an idle pad (Up included: it would move its cursor)
    return true;
#endif
}

// 0x800114DC: the title's input, every frame it is up. The game plays its own
// cursor sound from here (0x80010FD8, id 0) when Up / Down move between its four
// items; the move to and from Quit Game is ours (fe_title_pad), so its sound is
// played here too, the same call on the same frame.
extern "C" void gtos_80010fd8(CPU* c);
extern "C" void hook_title_input(CPU* c, RecompFunc orig) {
    if (g_title_se.exchange(false)) {
        uint32_t r[32];
        std::copy(c->r, c->r + 32, r);
        uint32_t hi = c->hi, lo = c->lo;
        c->r[4] = 0;   // the cursor move
        gtos_80010fd8(c);
        std::copy(r, r + 32, c->r);
        c->hi = hi, c->lo = lo;
    }
    orig(c);
}

// A screen that shows the game's car showroom (the car screen, Custom Race).
bool fe_showroom_screen() {
    int s = fe_screen();
    return s == FE_CAR || s == FE_CUSTOM || (s == FE_GTSCR && (gt_dealer_showroom() || gt_race_showroom()));
}

void fe_vblank() {
    arcade_all_makers();
    if (strcmp(module(), "gtmenu") == 0 && !g_cfg.original_game) gt_screens_vblank();
    static std::string last;
    if (last != module()) {
        last = module();
        g_exec_vblank = vblank();
        g_load_vblank = ~0ull;
        g_load_hold = false;
    }
}

// 0x800288BC (): GTMAIN's loading task draws "Loading..." (the HD loading
// screen takes its place).
extern "C" void hook_loading_text(CPU* c, RecompFunc orig) {
    g_load_vblank = vblank();
    g_load_hold = true;
    orig(c);
}

// 0x80028B18 (pad, ?): GT mode's town map takes the pad this frame.
// Pad object a0: +2 the directions as they repeat (0x10 up, 0x20 right, 0x40 down, 0x80 left),
// +4 new presses. On the dealer pages laid out anew the move is ours (gt_dealer_nav).
extern "C" void hook_gt_map_input(CPU* c, RecompFunc orig) {
    g_gt_map_vblank = vblank();
    gt_garage_cpu(c);   // a test drive to start (gt_garage.cpp)
    uint32_t pad = c->r[4];
    static const bool plog = dev_env("GT_PADLOG") != nullptr;   // debug: the pad object's words as they change
    if (plog && ram_ptr(pad)) {
        static uint64_t last = 0;
        uint64_t w = (uint64_t)mem_r16(pad + 2) | (uint64_t)mem_r16(pad + 4) << 16 | (uint64_t)mem_r16(pad + 6) << 32 | (uint64_t)mem_r16(pad + 8) << 48;
        if (w != last) rt_log(0, "gt pad +2 %04x +4 %04x +6 %04x +8 %04x", (unsigned)(w & 0xFFFF), (unsigned)(w >> 16 & 0xFFFF),
                              (unsigned)(w >> 32 & 0xFFFF), (unsigned)(w >> 48));
        last = w;
    }
    uint16_t d = ram_ptr(pad) ? (uint16_t)(mem_r16(pad + 2) & 0xF0) : 0;
    static uint16_t held = 0;
    static uint64_t held_since = 0;
    uint64_t now = vblank();
    bool press = ram_ptr(pad) && (mem_r16(pad + 4) & 0xF0);
    if (d != held || press) { held = d; held_since = now; press = d != 0; }
    else if (d && now - held_since >= 24 && (now - held_since) % 5 == 0) press = true;   // held: repeat
    int to = -1;
    if (d) to = gt_dealer_nav(d & 0x10 ? 0 : d & 0x20 ? 1 : d & 0x40 ? 2 : 3);
    if (d && to < 0) to = gt_race_nav(d & 0x10 ? 0 : d & 0x20 ? 1 : d & 0x40 ? 2 : 3);
    if (to < 0) {
        int before = (int)mem_r32(GT_LOC_CUR);
        orig(c);
        // Load & Save is taken out: the game's move onto it is undone
        if ((int)mem_r32(GT_LOC_CUR) != before && gt_save_button((int)mem_r32(GT_LOC_CUR))) gt_put_pointer(before);
        return;
    }
    if (!press) to = (int)mem_r32(GT_LOC_CUR);   // held between repeats: no move, and none of the game's
    uint16_t w2 = (uint16_t)mem_r16(pad + 2), w4 = (uint16_t)mem_r16(pad + 4), w8 = (uint16_t)mem_r16(pad + 8);
    mem_w16(pad + 2, w2 & ~0xF0);
    mem_w16(pad + 4, w4 & ~0xF0);
    mem_w16(pad + 8, w8 & ~0xF0);
    orig(c);
    mem_w16(pad + 2, w2);
    mem_w16(pad + 4, w4);
    mem_w16(pad + 8, w8);
    if (to != (int)mem_r32(GT_LOC_CUR)) {
        gt_put_pointer(to);
        gt_menu_se(0);   // the game's move sound (its own move, 0x80028B18, plays it)
        gt_garage_cpu(c);
    }
}

// 0x8001F178 (ot, x, y, string, ?) / 0x8001E338 (ot, x, y, time string): the
// course screen's records panel prints with these (kinds 1 and 2).
extern "C" void hook_fe_small_text(CPU* c, RecompFunc orig) {
    if (g_cached_screen == FE_COURSE) fe_note_text(1, (int16_t)c->r[5], (int16_t)c->r[6], read_str(c->r[7]).c_str());
    orig(c);
}
extern "C" void hook_fe_time_text(CPU* c, RecompFunc orig) {
    if (g_cached_screen == FE_COURSE) fe_note_text(2, (int16_t)c->r[5], (int16_t)c->r[6], read_str(c->r[7]).c_str());
    orig(c);
}

void fe_note_text(int font, int x, int y, const char* s) {
    if (g_str_pending.size() < 256) g_str_pending.push_back({font, x, y, s});
}

void fe_note_string(const char* s, int x0, int y0, int x1, int y1, int cap, uint32_t bgr) {
    if (g_pstr_pending.size() < 256 && s && *s) g_pstr_pending.push_back({s, x0, y0, x1, y1, cap, bgr});
}
void fe_note_box(float x0, float y0, float x1, float y1, uint32_t bgr, bool semi) {
    if (g_box_pending.size() >= 256) return;
    if (!g_box_pending.empty()) {   // a quad arrives as two triangles
        const PBox& b = g_box_pending.back();
        if (b.x0 == x0 && b.y0 == y0 && b.x1 == x1 && b.y1 == y1 && b.bgr == bgr) return;
    }
    g_box_pending.push_back({x0, y0, x1, y1, bgr, semi});
}

void fe_note_sprite(const char* key, float x0, float y0, float x1, float y1, int u, int v, int w, int h, uint32_t bgr) {
    if (g_spr_pending.size() < 512) g_spr_pending.push_back({key, x0, y0, x1, y1, u, v, w, h, bgr});
}

namespace {
// GTOS's glyph tables (8 bytes per character code: u, v, w, h, then the
// layout word): letters the game lays out once into packets and re-links
// every frame never pass its string printer, so their sprites are turned back
// into characters by their texel rectangle.
constexpr uint32_t GLYPH_TABLES[2] = {0x8005B704u, 0x80061004u};
// GTMENU's four fonts (0x8001AC3C selects one: the table goes to the text state's +0)
constexpr uint32_t GTMENU_GLYPHS[4] = {0x80058D30u, 0x8005E630u, 0x80068FBCu, 0x8006AD7Cu};
char glyph_char(int u, int v, int w, int h) {
    bool menu = strcmp(module(), "gtmenu") == 0;
    if (!menu && strcmp(module(), "gtos") != 0) return 0;
    std::vector<uint32_t> tabs = menu ? std::vector<uint32_t>(GTMENU_GLYPHS, GTMENU_GLYPHS + 4)
                                      : std::vector<uint32_t>(GLYPH_TABLES, GLYPH_TABLES + 2);
    for (uint32_t tab : tabs)
        for (int ch = 33; ch < 127; ch++) {
            uint32_t e = mem_r32(tab + 8 * (uint32_t)ch);
            if (!(e >> 24)) continue;
            int eu = e & 255, ev = (e >> 8) & 255, ew = (e >> 16) & 255, eh = (int)(e >> 24);
            if (std::abs(eu - u) <= 1 && std::abs(ev - v) <= 1 && std::abs(ew - w) <= 1 && std::abs(eh - h) <= 1) return (char)ch;
        }
    return 0;
}
}  // namespace

// The frame's untagged glyph sprites as strings (letters on one line, in order, gaps
// of more than a letter's height start a new word group): appended to g_pstr_*.
static void glyph_strings(const std::vector<PSpr>& spr, std::vector<PStr>& out) {
    struct G { float x0, y0, x1, y1; char ch; uint32_t bgr; };
    std::vector<G> g;
    for (const PSpr& p : spr) {
        bool tagged = false;
        for (const PStr& t : out) tagged |= p.x0 >= t.x0 - 1 && p.x1 <= t.x1 + 1 && p.y0 >= t.y0 - 1 && p.y1 <= t.y1 + 1;
        if (tagged || p.h > 32 || p.w > 32) continue;
        char ch = glyph_char(p.u, p.v, p.w, p.h);
        if (ch) g.push_back({p.x0, p.y0, p.x1, p.y1, ch, p.bgr});
    }
    // lines (centres within 4 px of the line's first), each left to right; one comparator
    // with that tolerance is not a strict order and mixed up lines a few px apart
    std::sort(g.begin(), g.end(), [](const G& a, const G& b) { return a.y0 + a.y1 < b.y0 + b.y1; });
    for (size_t i = 0, j; i < g.size(); i = j) {
        for (j = i + 1; j < g.size() && (g[j].y0 + g[j].y1 - g[i].y0 - g[i].y1) * 0.5f <= 4; j++) {}
        std::stable_sort(g.begin() + (long)i, g.begin() + (long)j, [](const G& a, const G& b) { return a.x0 < b.x0; });
    }
    for (size_t i = 0; i < g.size();) {
        size_t j = i + 1;
        float h = g[i].y1 - g[i].y0;
        PStr s{std::string(1, g[i].ch), (int)g[i].x0, (int)g[i].y0, (int)g[i].x1, (int)g[i].y1, (int)(h * 0.72f), g[i].bgr};
        float last = g[i].x1;
        while (j < g.size() && std::fabs((g[j].y0 + g[j].y1) - (g[i].y0 + g[i].y1)) * 0.5f <= 4 && g[j].x0 - last < h * 1.6f) {
            if (g[j].x0 - last > std::max(2.5f, h * 0.16f)) s.s += ' ';
            s.s += g[j].ch;
            last = g[j].x1;
            s.x1 = std::max(s.x1, (int)g[j].x1);
            s.y0 = std::min(s.y0, (int)g[j].y0);
            s.y1 = std::max(s.y1, (int)g[j].y1);
            j++;
        }
        out.push_back(s);
        i = j;
    }
}

void fe_frame_done() {
    {   // debug: GT_SPRLOG=1 logs each new sprite key on the redrawn text screens
        static const bool sl = dev_env("GT_SPRLOG") != nullptr;
        static std::vector<std::string> seen;
        if (sl && (fe_screen() == FE_TEXTSCR || fe_screen() == FE_GTSCR))
            for (const PSpr& p : g_spr_pending) {
                bool glyph = false;
                for (const PStr& t : g_pstr_pending)
                    glyph |= p.x0 >= t.x0 - 1 && p.x1 <= t.x1 + 1 && p.y0 >= t.y0 - 1 && p.y1 <= t.y1 + 1;
                std::string k = p.key;
                glyph |= p.w <= 32 && p.h <= 32 && glyph_char(p.u, p.v, p.w, p.h);
                if (glyph || std::find(seen.begin(), seen.end(), k) != seen.end()) continue;
                seen.push_back(k);
                rt_log(0, "fe sprite %s at %.0f,%.0f-%.0f,%.0f v%llu", p.key.c_str(), p.x0, p.y0, p.x1, p.y1, (unsigned long long)vblank());
            }
    }
    static const bool log = dev_env("GT_FELOG") != nullptr;
    if (log && vblank() % 120 < 2)
        for (const Str& s : g_str_pending) rt_log(0, "fe text f%d (%d,%d) '%s'", s.font, s.x, s.y, s.s.c_str());
    if (!g_str_pending.empty() || fe_screen() == FE_NONE) g_str_shown.swap(g_str_pending);
    g_str_pending.clear();
    if (!g_pstr_pending.empty() || fe_screen() == FE_NONE || fe_screen() == FE_GTSCR) {
        g_pstr_shown.swap(g_pstr_pending);
        g_box_shown.swap(g_box_pending);
        g_spr_shown.swap(g_spr_pending);
        if (fe_screen() == FE_TEXTSCR || fe_screen() == FE_GTSCR) glyph_strings(g_spr_shown, g_pstr_shown);
        static const bool gl = dev_env("GT_GLYPHLOG") != nullptr;   // debug: the strings of the redrawn text screens
        if (gl && (fe_screen() == FE_TEXTSCR || fe_screen() == FE_GTSCR) && vblank() % 120 < 2)
        {
            for (const PStr& p : g_pstr_shown) rt_log(0, "fe str '%s' %d,%d-%d,%d cap %d col %06x", p.s.c_str(), p.x0, p.y0, p.x1, p.y1, p.cap, p.bgr);
            for (const FeBox& b : g_box_shown) rt_log(0, "fe box %.0f,%.0f-%.0f,%.0f col %06x%s", b.x0, b.y0, b.x1, b.y1, b.bgr, b.semi ? " semi" : "");
        }
    }
    g_pstr_pending.clear();
    g_box_pending.clear();
    g_spr_pending.clear();
}

const char* fe_maker_logo(const char* name) {
    if (!name) return nullptr;
    static const struct { const char* name; const char* key; } kLogos[] = {
        {"NISSAN", "nissan"}, {"HONDA", "honda"}, {"ACURA", "acura"}, {"MAZDA", "mazda"}, {"MITSUBISHI", "mitsubishi"},
        {"ASTON", "aston"}, {"CHEVROLET", "chevrolet"}, {"TOYOTA", "toyota"}, {"SUBARU", "subaru"}, {"DODGE", "dodge"},
        {"TVR", "tvr"},
    };
    for (const auto& l : kLogos)
        if (strncmp(name, l.name, strlen(l.name)) == 0) return l.key;
    return nullptr;
}

// ---- GT mode's car data (GTMENU) ----------------------------------------------------
namespace {
// Car `id` of GTMENU's car data (0..177); r.ok false when it is not loaded.
// Also +388 u32 the new price x 100, +408 u16 PS.
FeGtCar gt_car(int id) {
    FeGtCar r;
    uint32_t base = mem_r32(0x800805F8);
    if (id < 0 || id >= 178 || !ram_ptr(base)) return r;
    uint32_t res = base + mem_r32(base + 12 * 13 + 16), rec = res + 24 + 424u * (uint32_t)id, tab = mem_r32(res + 16);
    if (!ram_ptr(res) || !ram_ptr(rec + 424) || !ram_ptr(tab)) return r;
    auto str = [&](uint32_t v) {
        uint32_t p = mem_r32(tab + (v >> 16) * 4 + 4);
        if (!ram_ptr(p)) return std::string();
        p += 2;
        for (uint32_t k = 0; k < (v & 0xFFFF) && k < 4096; k++) p += mem_r8(p) + 2u;
        std::string o;
        for (int k = 0, len = mem_r8(p); k < len && k < 48; k++) o += (char)mem_r8(p + 1 + (uint32_t)k);
        return o;
    };
    r.id = id;
    r.name = str(mem_r32(rec + 392));
    r.grade = str(mem_r32(rec + 396));
    for (int k = 0; k < 5; k++) r.code += (char)mem_r8(rec + (uint32_t)k);
    r.kg = mem_r16(rec + 90);
    r.ps = mem_r16(rec + 408);
    r.price = mem_r32(rec + 388) / 100;
    r.drive = mem_r8(rec + 138);
    r.race = mem_r8(rec + 417) != 0;
    switch (mem_r8(rec)) {
    case 't': r.logo = "toyota"; break;
    case 'n': r.logo = "nissan"; break;
    case 'm': r.logo = "mitsubishi"; break;
    case 'h': r.logo = "honda"; break;
    case 'a': r.logo = "mazda"; break;
    case 's': r.logo = "subaru"; break;
    case 'l': r.logo = "aston"; break;
    case 'd': r.logo = "dodge"; break;
    case 'c': r.logo = "chevrolet"; break;
    case 'v': r.logo = "tvr"; break;
    }
    r.ok = !r.name.empty();
    return r;
}

FeGtCar gt_current_car() {
    int n = mem_r16(0x8009B90A), cur = (int16_t)mem_r16(0x8009B908);
    int count = n >= 0 && n <= 100 ? n : 0;
    FeGtCar r;
    if (cur >= 0 && cur < 100 && count) r = gt_car(mem_r16(0x8009BA9Cu + 96u * (uint32_t)cur) & 0xFFF);
    r.count = count;
    return r;
}
}  // namespace
FeGtCar fe_gt_car(int id) { return gt_car(id); }
FeGtCar fe_gt_current_car() { return gt_current_car(); }
int fe_gt_car_id(const std::string& code) {
    uint32_t base = mem_r32(0x800805F8);
    if (!ram_ptr(base) || code.size() != 5) return -1;
    uint32_t res = base + mem_r32(base + 12 * 13 + 16);
    if (!ram_ptr(res + 24 + 424 * 178)) return -1;
    for (int i = 0; i < 178; i++) {
        uint32_t rec = res + 24 + 424u * (uint32_t)i;
        int k = 0;
        while (k < 5 && mem_r8(rec + (uint32_t)k) == (uint8_t)code[k]) k++;
        if (k == 5) return i;
    }
    return -1;
}

#ifdef GT_HEADLESS_ONLY
bool fe_build(std::vector<FeOp>&, int, int) { return false; }
bool fe_gate_hides_game(bool, bool) { return false; }
bool fe_gate_build(std::vector<FeOp>&, int, int, bool) { return false; }
#else
#include "ui.h"

// ---- drawing kit ----------------------------------------------------------------

using namespace fe;

FeCanvas::FeCanvas(std::vector<FeOp>& o, int w, int h) : ops(&o), W((float)w), H((float)h) {
    // narrower than 16:9 (a resized window): lay out in a 16:9 band, so nothing
    // runs off the sides; fe_build moves it down to the middle of the output
    if (W * 9.0f < H * 16.0f) {
        H = W * 9.0f / 16.0f;
        OY = ((float)h - H) * 0.5f;
    }
    u = H / 1080.0f;
    float bw = std::min(W, H * 16.0f / 9.0f);
    X0 = (W - bw) * 0.5f;
    X1 = X0 + bw;
    t = vblank();
    layer();
}

void FeCanvas::layer() {
    for (int k = 0; k < 3; k++) {
        FeOp op;
        op.kind = FeOp::UI;
        op.font = k == 2 ? 1 : 0;
        ops->push_back(std::move(op));
    }
}
static FeOp& slot(std::vector<FeOp>& ops, int which) {
    // the last three ops are the current layer: shapes, italic text, upright text
    size_t n = ops.size();
    if (n < 3 || ops[n - 3].kind != FeOp::UI || ops[n - 2].kind != FeOp::UI || ops[n - 1].kind != FeOp::UI) {
        for (int k = 0; k < 3; k++) {
            FeOp op;
            op.font = k == 2 ? 1 : 0;
            ops.push_back(std::move(op));
        }
        n = ops.size();
    }
    return ops[n - 3 + (size_t)which];
}
void FeCanvas::shape(const UiItem& it) { slot(*ops, 0).ui.push_back(it); }
void FeCanvas::rect(float x0, float y0, float x1, float y1, uint32_t c0, uint32_t c1) {
    UiItem it;
    it.kind = UiItem::RECT; it.x0 = x0; it.y0 = y0; it.x1 = x1; it.y1 = y1; it.c0 = c0; it.c1 = c1;
    shape(it);
}
void FeCanvas::rrect(float x0, float y0, float x1, float y1, float r, uint32_t c0, uint32_t c1) {
    UiItem it;
    it.kind = UiItem::RRECT; it.x0 = x0; it.y0 = y0; it.x1 = x1; it.y1 = y1; it.r = r; it.c0 = c0; it.c1 = c1;
    shape(it);
}
void FeCanvas::quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, uint32_t c0, uint32_t c1,
                    float feather) {
    UiItem it;
    it.kind = UiItem::QUAD;
    it.pts = {ax, ay, bx, by, cx, cy, dx, dy};
    it.c0 = c0; it.c1 = c1; it.outline = feather;
    shape(it);
}
void FeCanvas::slant(float x0, float y0, float x1, float y1, float lean, uint32_t c0, uint32_t c1, float feather) {
    quad(x0 + lean, y0, x1 + lean, y0, x1, y1, x0, y1, c0, c1, feather);
}
void FeCanvas::line(float x0, float y0, float x1, float y1, float w, uint32_t c) {
    UiItem it;
    it.kind = UiItem::LINE; it.x0 = x0; it.y0 = y0; it.x1 = x1; it.y1 = y1; it.r = w; it.c0 = it.c1 = c;
    shape(it);
}
void FeCanvas::disc(float x, float y, float r, uint32_t c0, uint32_t c1) {
    UiItem it;
    it.kind = UiItem::DISC; it.x0 = x; it.y0 = y; it.r = r; it.c0 = c0; it.c1 = c1;
    shape(it);
}
float FeCanvas::text(const std::string& s, float x, float y, float cap, uint32_t c0, uint32_t c1, int align, int font,
                     float outline, float shadow) {
    if (s.empty()) return 0;
    UiItem it;
    it.kind = UiItem::TEXT; it.x0 = x; it.y0 = y; it.r = cap; it.c0 = c0; it.c1 = c1; it.align = align;
    it.outline = outline; it.shadow = shadow; it.text = s;
    slot(*ops, font ? 2 : 1).ui.push_back(it);
    return text_w(s, cap, font);
}
float FeCanvas::text_w(const std::string& s, float cap, int font) const { return ui_text_width_font(s, cap, font); }
void FeCanvas::image(const std::string& name, float x0, float y0, float x1, float y1, uint32_t tint, float u0, float v0,
                     float u1, float v1) {
    FeOp op;
    op.kind = FeOp::IMAGE;
    op.image = name;
    op.tint = tint;
    op.s[0] = u0; op.s[1] = v0; op.s[2] = u1; op.s[3] = v1;
    op.d[0] = x0; op.d[1] = y0; op.d[2] = x1; op.d[3] = y1;
    ops->push_back(std::move(op));
    layer();
}
void FeCanvas::game(float sx0, float sy0, float sx1, float sy1, float dx0, float dy0, float dx1, float dy1) {
    FeOp op;
    op.kind = FeOp::GAME;
    op.s[0] = sx0; op.s[1] = sy0; op.s[2] = sx1; op.s[3] = sy1;
    op.d[0] = dx0; op.d[1] = dy0; op.d[2] = dx1; op.d[3] = dy1;
    ops->push_back(std::move(op));
    layer();
}
void FeCanvas::video(const std::string& course, float x0, float y0, float x1, float y1) {
    FeOp op;
    op.kind = FeOp::VIDEO;
    op.image = course;
    op.d[0] = x0; op.d[1] = y0; op.d[2] = x1; op.d[3] = y1;
    ops->push_back(std::move(op));
    layer();
}

void FeCanvas::sprite(float sx0, float sy0, float sx1, float sy1, float dx0, float dy0, float dx1, float dy1, int page,
                      bool clip, const float* skip) {
    FeOp op;
    op.kind = FeOp::SPRITE;
    op.page = page;
    op.clip = clip;
    if (skip) for (int i = 0; i < 4; i++) op.skip[i] = skip[i];
    op.s[0] = sx0; op.s[1] = sy0; op.s[2] = sx1; op.s[3] = sy1;
    op.d[0] = dx0; op.d[1] = dy0; op.d[2] = dx1; op.d[3] = dy1;
    ops->push_back(std::move(op));
    layer();
}

void FeCanvas::backdrop(const char* img, float dim) {
    // fallback colour under the art (and the whole picture when the art is missing)
    rect(0, 0, W, H, rgba(20, 24, 34), rgba(4, 5, 8));
    // the art covers the whole output, cropped to its aspect (16:9 images)
    float iw = (H + 2 * OY) * 16.0f / 9.0f, ih = H + 2 * OY;
    if (iw < W) { iw = W; ih = W * 9.0f / 16.0f; }
    image(img, (W - iw) * 0.5f, (H - ih) * 0.5f, (W + iw) * 0.5f, (H + ih) * 0.5f);
    if (dim > 0) rect(0, 0, W, H, rgba(0, 0, 0, (int)(dim * 255)), rgba(0, 0, 0, (int)(dim * 255)));
}

void FeCanvas::header(const std::string& crumb, const std::string& title, const std::string& right) {
    rect(0, 0, W, 200 * u, rgba(0, 0, 0, 190), rgba(0, 0, 0, 0));
    float x = X0 + 96 * u;
    slant(x - 34 * u, 52 * u, x - 22 * u, 140 * u, 16 * u, ACCENT, ACCENT_D);
    text(crumb, x, 66 * u, 22 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    text(title, x - 4 * u, 116 * u, 52 * u, WHITE, rgba(206, 214, 230), -1, 0, 0, 3 * u);
    if (!right.empty()) text(right, X1 - 96 * u, 70 * u, 24 * u, SOFT, DIM, 1, 1);
}

void FeCanvas::button(int which, float cx, float cy, float r) {
    int style = prompt_style();
    uint32_t base = rgba(30, 32, 40, 240);
    if (which == 5) {   // square (Xbox X)
        disc(cx, cy, r, style == 1 ? rgba(52, 120, 230) : base, style == 1 ? rgba(52, 120, 230) : base);
        if (style == 1) {
            text("X", cx, cy, r * 1.0f, WHITE, WHITE, 0, 1);
        } else {
            uint32_t c = rgba(240, 130, 220);
            float d = r * 0.4f, t = r * 0.16f;
            rect(cx - d, cy - d, cx + d, cy - d + t, c, c);
            rect(cx - d, cy + d - t, cx + d, cy + d, c, c);
            rect(cx - d, cy - d, cx - d + t, cy + d, c, c);
            rect(cx + d - t, cy - d, cx + d, cy + d, c, c);
        }
        return;
    }
    if (which == 6) {   // the shoulder buttons: a pill
        float w = r * 1.9f;
        rrect(cx - w, cy - r * 0.8f, cx + w, cy + r * 0.8f, r * 0.5f, base, base);
        text(style == 1 ? "LB RB" : "L1 R1", cx, cy, r * 0.62f, SOFT, SOFT, 0, 1);
        return;
    }
    if (which >= 2) {   // d-pad: left-right or up-down
        disc(cx, cy, r, base, base);
        float a = r * 0.42f, b = r * 0.2f;
        uint32_t c = SOFT;
        if (which == 2) {
            quad(cx - a - b, cy, cx - b, cy - a, cx - b, cy + a, cx - a - b, cy, c, c);
            quad(cx + a + b, cy, cx + b, cy + a, cx + b, cy - a, cx + a + b, cy, c, c);
        } else if (which == 3) {
            quad(cx, cy - a - b, cx + a, cy - b, cx - a, cy - b, cx, cy - a - b, c, c);
            quad(cx, cy + a + b, cx - a, cy + b, cx + a, cy + b, cx, cy + a + b, c, c);
        } else {
            text(style == 1 ? "=" : "S", cx, cy, r * 0.9f, c, c, 0, 1);
        }
        return;
    }
    if (style == 1) {
        uint32_t col = which == 0 ? rgba(84, 182, 62) : rgba(214, 58, 52);
        disc(cx, cy, r, col, col);
        text(which == 0 ? "A" : "B", cx, cy, r * 1.0f, WHITE, WHITE, 0, 1);
    } else {
        disc(cx, cy, r, base, base);
        if (which == 0) {
            uint32_t c = rgba(124, 168, 255);
            float d = r * 0.42f;
            line(cx - d, cy - d, cx + d, cy + d, r * 0.22f, c);
            line(cx - d, cy + d, cx + d, cy - d, r * 0.22f, c);
        } else {
            uint32_t c = rgba(255, 102, 112);
            disc(cx, cy, r * 0.52f, c, c);
            disc(cx, cy, r * 0.31f, base, base);
        }
    }
}

void FeCanvas::footer(const std::vector<std::pair<int, std::string>>& prompts) {
    rect(0, H - 150 * u, W, H, rgba(0, 0, 0, 0), rgba(0, 0, 0, 200));
    float x = X1 - 96 * u, y = H - 62 * u, cap = 22 * u, r = 19 * u;
    for (auto it = prompts.rbegin(); it != prompts.rend(); ++it) {
        float w = text_w(it->second, cap, 1);
        text(it->second, x, y, cap, SOFT, SOFT, 1, 1);
        float hw = it->first == 6 ? r * 1.9f : r;   // the shoulder pill is wider
        x -= w + 12 * u + hw;
        button(it->first, x, y, r);
        x -= hw + 44 * u;
    }
    // GT stripes at the bottom left
    float bx = X0 + 96 * u;
    for (int i = 0; i < 3; i++)
        slant(bx + i * 26 * u, H - 74 * u, bx + i * 26 * u + 14 * u, H - 50 * u, 10 * u,
              i == 0 ? ACCENT : rgba(255, 255, 255, 110 - 40 * i), i == 0 ? ACCENT_D : rgba(255, 255, 255, 110 - 40 * i));
    text(brand, bx + 96 * u, H - 62 * u, 18 * u, DIM, DIM, -1, 1);
}

void FeCanvas::card(float x0, float y0, float x1, float y1, bool sel, bool locked, uint32_t accent) {
    float h = y1 - y0, lean = h * 0.22f;
    if (sel) {
        // glow, the card, an accent edge
        slant(x0 - 6 * u, y0 - 6 * u, x1 + 6 * u, y1 + 6 * u, lean, rgba(255, 112, 28, 60), rgba(255, 112, 28, 30), 10 * u);
        slant(x0, y0, x1, y1, lean, rgba(250, 251, 255, 250), rgba(212, 218, 232, 250), 1.2f * u);
        slant(x0, y1 - 6 * u, x1, y1, 6 * u * 0.22f, ACCENT, ACCENT_D);
    } else {
        slant(x0, y0, x1, y1, lean, locked ? rgba(10, 12, 16, 170) : PANEL, locked ? rgba(6, 7, 10, 170) : PANEL_D, 1.2f * u);
    }
    // colour stripe
    float sw = 14 * u;
    slant(x0 + 10 * u, y0 + 10 * u, x0 + 10 * u + sw, y1 - 10 * u, (h - 20 * u) * 0.22f, accent, accent);
}

void FeCanvas::meter(float x0, float y0, float x1, float y1, float v, int steps, uint32_t on) {
    float gap = 6 * u, w = (x1 - x0 - gap * (steps - 1)) / steps;
    for (int i = 0; i < steps; i++) {
        float a = x0 + i * (w + gap);
        float fill = std::clamp(v * steps - i, 0.0f, 1.0f);
        slant(a, y0, a + w, y1, (y1 - y0) * 0.3f, rgba(255, 255, 255, 34), rgba(255, 255, 255, 24));
        if (fill > 0) slant(a, y0, a + w * fill, y1, (y1 - y0) * 0.3f, on, on);
    }
}

void FeCanvas::arrows(float cx, float cy, float half_w, float size, bool on) {
    uint32_t c = on ? WHITE : rgba(255, 255, 255, 90);
    float wob = on ? std::sin((float)t * 0.12f) * 4 * u : 0;
    float lx = cx - half_w - wob, rx = cx + half_w + wob;
    quad(lx - size, cy, lx, cy - size, lx, cy + size, lx - size, cy, c, c, 1.2f * u);
    quad(rx + size, cy, rx, cy + size, rx, cy - size, rx + size, cy, c, c, 1.2f * u);
}

void FeCanvas::logo(const char* key, float cx, float cy, float size, uint32_t tint) {
    if (!key) return;
    float h = size * 0.5f;
    image(std::string("logo_") + key, cx - h, cy - h, cx + h, cy + h, tint);
}

void FeCanvas::stat(float x0, float x1, float y, const std::string& label, const std::string& value, float cap) {
    text(label, x0, y, cap * 0.78f, DIM, DIM, -1, 1);
    text(value, x1, y, cap, WHITE, SOFT, 1, 1);
    rect(x0, y + cap * 1.05f, x1, y + cap * 1.05f + 1.5f * u, rgba(255, 255, 255, 28), rgba(255, 255, 255, 28));
}

namespace {

// Word wrap to a width (upright face).
std::vector<std::string> wrap(const std::string& s, float cap, float width) {
    std::vector<std::string> out;
    std::string line, word;
    auto flush_word = [&]() {
        if (word.empty()) return;
        std::string t = line.empty() ? word : line + " " + word;
        if (!line.empty() && ui_text_width_font(t, cap, 1) > width) { out.push_back(line); line = word; }
        else line = t;
        word.clear();
    };
    for (char ch : s) {
        if (ch == ' ') flush_word();
        else word += ch;
    }
    flush_word();
    if (!line.empty()) out.push_back(line);
    return out;
}

std::string upper(std::string s) {
    for (char& c : s) c = (char)toupper((unsigned char)c);
    return s;
}
std::string title_case(const std::string& s) {
    std::string o = s;
    bool start = true;
    for (char& c : o) {
        if (isalpha((unsigned char)c)) { c = start ? (char)toupper((unsigned char)c) : (char)tolower((unsigned char)c); start = false; }
        else start = c == ' ' || c == '-' || c == '(';
    }
    return o;
}

const char* mode_name() {
    switch (mem_r8(ARC_MODE)) {
    case 0: return "SINGLE RACE";
    case 1: return "TIME TRIAL";
    case 2: return "2 PLAYER BATTLE";
    }
    return "ARCADE";
}
const char* diff_name() {
    switch (mem_r8(ARC_DIFF)) {
    case 0: return "EASY";
    case 1: return "NORMAL";
    case 2: return "DIFFICULT";
    }
    return "";
}
std::string crumb(const char* last = nullptr) {
    std::string s = std::string("ARCADE  /  ") + mode_name();
    if (last) s += std::string("  /  ") + last;
    return s;
}

// ---- Arcade menu -------------------------------------------------------------------

struct MenuItem { std::string label; bool locked; };
std::vector<MenuItem> menu_items(uint32_t menu, int stride, int label_off) {
    std::vector<MenuItem> v;
    int n = mem_r8(menu);
    uint32_t items = mem_r32(menu + (stride == 8 ? 4u : 8u));
    if (!ram_ptr(items) || n <= 0 || n > 16) return v;
    for (int i = 0; i < n; i++) {
        uint32_t it = items + (uint32_t)(stride * i);
        uint32_t flags = mem_r32(it);
        v.push_back({read_str(mem_r32(it + (uint32_t)label_off)), (flags & 0x40) != 0});
    }
    return v;
}

void arcade_menu(FeCanvas& c) {
    c.backdrop("fe_menu");
    // darken the left third for the list
    c.rect(0, 0, c.X0 + 900 * c.u, c.H, rgba(0, 0, 0, 0), rgba(0, 0, 0, 0));
    c.quad(0, 0, c.X0 + 1100 * c.u, 0, c.X0 + 820 * c.u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * c.u);
    c.header("GRAN TURISMO", "ARCADE MODE");
    std::vector<MenuItem> items = menu_items(MENU_ARCADE, 8, 4);
    int cur = mem_r8(MENU_ARCADE + 1);
    // accent colours by item (Custom Race sits third, under Time Trial)
    auto accent = [&](size_t i) {
        static const struct { const char* key; uint32_t col; } kA[] = {
            {"Single Race", rgba(0, 168, 168)}, {"Time Trial", rgba(214, 34, 34)}, {"Custom Race", ACCENT},
            {"2 Player Battle", rgba(255, 156, 0)}, {"Bonus Items", rgba(112, 112, 214)}, {"Load Game", rgba(140, 140, 150)},
            {"Save Game", rgba(86, 86, 96)},
        };
        for (auto& k : kA)
            if (i < items.size() && items[i].label == k.key) return k.col;
        return rgba(200, 200, 200);
    };
    float u = c.u, x0 = c.X0 + 96 * u, x1 = x0 + 660 * u, rh = 84 * u, gap = 16 * u;
    float y = 236 * u;
    for (size_t i = 0; i < items.size(); i++) {
        bool sel = (int)i == cur;
        float y0 = y, y1 = y + rh;
        float shift = sel ? 26 * u : 0;
        c.card(x0 + shift, y0, x1 + shift, y1, sel, items[i].locked, accent(i));
        char num[8];
        snprintf(num, sizeof num, "%02d", (int)i + 1);
        c.text(num, x0 + shift + 58 * u, (y0 + y1) * 0.5f, 22 * u, sel ? rgba(30, 32, 40) : DIM, sel ? rgba(30, 32, 40) : DIM, -1, 1);
        uint32_t tc = sel ? rgba(16, 18, 24) : items[i].locked ? FAINT : WHITE;
        c.text(upper(items[i].label), x0 + shift + 112 * u, (y0 + y1) * 0.5f, 34 * u, tc, tc, -1, 0);
        y += rh + gap;
    }
    // the selected item, described at the right
    static const struct { const char* key; const char* title; const char* desc; } kDesc[] = {
        {"Single Race", "SINGLE RACE", "Two laps against five rivals on the course of your choice. Win at every difficulty to open the bonus courses."},
        {"Time Trial", "TIME TRIAL", "The course to yourself: set the total record and the fastest lap, kept for every course and car."},
        {"2 Player Battle", "2 PLAYER BATTLE", "Head to head on a split screen. Plug in a second controller."},
        {"Bonus Items", "BONUS ITEMS", "Rewards for clearing the Arcade: extra courses, cars and the Hi-Fi demo."},
        {"Load Game", "LOAD GAME", "Load your Arcade progress and records from a memory card."},
        {"Save Game", "SAVE GAME", "Save your Arcade progress and records to a memory card."},
        {"Custom Race", "CUSTOM RACE", "Any of the game's cars, race cars too, on any circuit, forwards or reversed. Choose your rivals' pace, the gearbox and paint, then the course and laps."},
    };
    if (cur >= 0 && cur < (int)items.size()) {
        const char* title = nullptr; const char* desc = "";
        for (auto& d : kDesc)
            if (items[(size_t)cur].label == d.key) { title = d.title; desc = d.desc; }
        // everything is open with unlock_all: no bonus courses left to win
        std::string desc_s = desc;
        if (g_cfg.unlock_all_tracks) {
            size_t w = desc_s.find(" Win at every difficulty");
            if (w != std::string::npos) desc_s.erase(w);
        }
        // the panel grows upwards to hold every line (its bottom edge stays put)
        float px1 = c.X1 - 96 * u, px0 = px1 - 600 * u;
        std::vector<std::string> lines = wrap(desc_s, 22 * u, px1 - px0 - 80 * u);
        float ph = std::max(250 * u, 108 * u + (float)lines.size() * 40 * u + 2 * u);
        float py0 = c.H - 170 * u - ph;
        c.slant(px0, py0, px1, py0 + ph, 0, PANEL, PANEL_D, 1.5f * u);
        c.rect(px0, py0, px0 + 8 * u, py0 + ph, accent((size_t)cur), accent((size_t)cur));
        c.text(title ? title : upper(items[(size_t)cur].label), px0 + 40 * u, py0 + 52 * u, 30 * u, WHITE, SOFT, -1, 0);
        float ty = py0 + 108 * u;
        for (const std::string& l : lines) {
            c.text(l, px0 + 40 * u, ty, 22 * u, SOFT, SOFT, -1, 1);
            ty += 40 * u;
        }
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// ---- difficulty -------------------------------------------------------------------

void difficulty(FeCanvas& c) {
    c.backdrop("fe_menu", 0.25f);
    c.quad(0, 0, c.X0 + 1100 * c.u, 0, c.X0 + 820 * c.u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * c.u);
    c.header(crumb(), "DIFFICULTY");
    int cur = mem_r8(MENU_DIFF + 1);
    static const struct { const char* name; uint32_t col; const char* desc; int dots; } kD[3] = {
        {"EASY", rgba(40, 110, 255), "Rivals give you room to learn the courses.", 1},
        {"NORMAL", rgba(255, 186, 0), "The standard field: quick, but beatable.", 2},
        {"DIFFICULT", rgba(226, 28, 28), "The fastest rivals, and the best rewards.", 3},
    };
    float u = c.u, x0 = c.X0 + 96 * u, x1 = x0 + 800 * u, rh = 150 * u, gap = 24 * u, y = 300 * u;
    for (int i = 0; i < 3; i++) {
        bool sel = i == cur;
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

// ---- manufacturer -----------------------------------------------------------------

void maker_screen(FeCanvas& c) {
    c.backdrop("fe_garage");
    c.quad(0, 0, c.X0 + 1000 * c.u, 0, c.X0 + 760 * c.u, c.H, 0, c.H, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170), 160 * c.u);
    c.header(crumb(), "MANUFACTURER", std::string(diff_name()));
    int n = std::clamp((int)mem_r8(MENU_MAKER), 1, 10), cur = mem_r8(MENU_MAKER + 1);
    float u = c.u, x0 = c.X0 + 96 * u, x1 = x0 + 600 * u;
    float rh = n > 7 ? 60 * u : 74 * u, gap = n > 7 ? 10 * u : 14 * u, y = 230 * u;
    for (int i = 0; i < n; i++) {
        bool sel = i == cur;
        float shift = sel ? 26 * u : 0;
        c.card(x0 + shift, y, x1 + shift, y + rh, sel, false, sel ? ACCENT : rgba(255, 255, 255, 60));
        uint32_t tc = sel ? rgba(16, 18, 24) : WHITE;
        // the emblem on a dark disc (it is made for dark panels), then the name
        float lx = x0 + shift + 80 * u + rh * 0.11f, ly = y + rh * 0.5f;
        c.disc(lx, ly, rh * 0.46f, rgba(16, 18, 24, 235), rgba(8, 9, 12, 235));
        c.logo(fe_maker_logo(kMakers[i].name), lx, ly, rh * 0.78f);
        c.text(kMakers[i].name, lx + rh * 0.62f, ly, rh * 0.42f, tc, tc, -1, 0);
        y += rh + gap;
    }
    // the maker's line-up
    if (cur >= 0 && cur < 10) {
        float px1 = c.X1 - 96 * u, px0 = px1 - 700 * u, py0 = 250 * u;
        int cars = kCarCount[cur];
        float ph = 150 * u + cars * 104 * u;
        c.slant(px0, py0, px1, py0 + ph, 0, PANEL, PANEL_D, 1.5f * u);
        c.rect(px0, py0, px1, py0 + 6 * u, ACCENT, ACCENT_D);
        c.logo(fe_maker_logo(kMakers[cur].name), px0 + 92 * u, py0 + 72 * u, 104 * u);
        c.text(kMakers[cur].name, px0 + 166 * u, py0 + 56 * u, 40 * u, WHITE, SOFT, -1, 0);
        c.text(kMakers[cur].country, px0 + 168 * u, py0 + 98 * u, 20 * u, DIM, DIM, -1, 1);
        float ry = py0 + 140 * u;
        for (int k = 0; k < cars; k++) {
            ArcRec r = arc_rec(cur, k);
            c.text(kCars[cur][k].name, px0 + 40 * u, ry, 28 * u, SOFT, SOFT, -1, 0);
            char b[32];
            snprintf(b, sizeof b, "%d hp", hp_of(r.ps));
            c.text(b, px1 - 40 * u, ry, 26 * u, WHITE, WHITE, 1, 1);
            c.meter(px0 + 40 * u, ry + 30 * u, px0 + 340 * u, ry + 42 * u, (r.top + r.accel + r.handling) / 15.0f, 10, ACCENT);
            c.text(kCars[cur][k].drive, px1 - 40 * u, ry + 36 * u, 18 * u, DIM, DIM, 1, 1);
            ry += 104 * u;
        }
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// ---- car ----------------------------------------------------------------------------

void car_screen(FeCanvas& c) {
    c.backdrop("fe_garage");
    int maker = std::clamp((int)mem_r8(ARC_MAKER), 0, 9);
    int n = std::clamp((int)mem_r8(MENU_CAR), 1, 4), car = std::clamp((int)mem_r8(MENU_CAR + 1), 0, 3);
    int step = (int8_t)mem_r8(CAR_STEP);
    const ArcCar& ac = kCars[maker][car];
    ArcRec r = arc_rec(maker, car);
    float u = c.u;
    c.header(crumb(kMakers[maker].name), "CAR", std::string(diff_name()));
    // the car: the game's 3D layer, enlarged into the middle of the picture
    float k = 4.1f, sw = 280, sh = 118;
    float dw = sw * k * u, dh = sh * k * u;
    float cx = c.X0 + 700 * u, dy0 = 340 * u;
    c.game(20, 104, 20 + sw, 104 + sh, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    // name over the car
    c.layer();
    c.logo(fe_maker_logo(badge(maker, car)), c.X0 + 160 * u, 262 * u, 128 * u);
    c.text(badge(maker, car), c.X0 + 246 * u, 226 * u, 24 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    c.text(ac.name, c.X0 + 242 * u, 286 * u, 64 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 4 * u);
    char b[64];
    int col = mem_r8(CAR_COLOUR), cols = std::max(1, (int)mem_r8(CAR_COLOURS));
    if (step == 1) {
        // car n of m, colour
        c.arrows(cx, dy0 + dh * 0.45f, dw * 0.5f + 10 * u, 22 * u, n > 1);
        float by = dy0 + dh + 24 * u;
        for (int i = 0; i < n; i++) {
            float x = cx + (i - (n - 1) * 0.5f) * 40 * u;
            uint32_t cc = i == car ? ACCENT : rgba(255, 255, 255, 80);
            c.slant(x - 12 * u, by - 4 * u, x + 12 * u, by + 4 * u, 3 * u, cc, cc);
        }
        snprintf(b, sizeof b, "COLOUR  %d / %d", col + 1, cols);
        float w = c.text_w(b, 20 * u, 1);
        c.text(b, cx + dw * 0.5f - 20 * u, by, 20 * u, SOFT, SOFT, 1, 1);
        if (cols > 1) c.button(3, cx + dw * 0.5f - 20 * u - w - 26 * u, by, 15 * u);
    }
    // stats
    float px1 = c.X1 - 96 * u, px0 = px1 - 520 * u, py0 = 250 * u;
    int ps = 0, kg = 0;
    bool have_kg = custom_race_car_info(ac.id, ps, kg) && kg > 0;
    // class row, power, (weight, weight / power), gap, three bars, margin
    float ph = 60 * u + 80 * u + 62 * u + (have_kg ? 124 * u : 0) + 20 * u + 2 * 74 * u + 40 * u + 40 * u;
    c.slant(px0, py0, px1, py0 + ph, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, ACCENT, ACCENT_D);
    float y = py0 + 60 * u, cap = 26 * u;
    snprintf(b, sizeof b, "Class %c", ac.cls);
    c.text(b, px0 + 40 * u, y, 30 * u, WHITE, SOFT, -1, 0);
    c.text(ac.drive, px1 - 40 * u, y, 30 * u, ACCENT, ACCENT, 1, 0);
    y += 80 * u;
    snprintf(b, sizeof b, "%d hp  /  %d PS", hp_of(r.ps), r.ps);
    c.stat(px0 + 40 * u, px1 - 40 * u, y, "POWER", b, cap);
    y += 62 * u;
    if (have_kg) {
        snprintf(b, sizeof b, "%d kg", kg);
        c.stat(px0 + 40 * u, px1 - 40 * u, y, "WEIGHT", b, cap);
        y += 62 * u;
        snprintf(b, sizeof b, "%.2f kg / PS", (double)kg / std::max(1, r.ps));
        c.stat(px0 + 40 * u, px1 - 40 * u, y, "WEIGHT / POWER", b, cap);
        y += 62 * u;
    }
    y += 20 * u;
    const char* kM[3] = {"TOP SPEED", "ACCELERATION", "HANDLING"};
    int mv[3] = {r.top, r.accel, r.handling};
    for (int i = 0; i < 3; i++) {
        c.text(kM[i], px0 + 40 * u, y, 18 * u, DIM, DIM, -1, 1);
        c.meter(px0 + 40 * u, y + 22 * u, px1 - 40 * u, y + 40 * u, mv[i] / 5.0f, 5,
                i == 0 ? rgba(255, 70, 50) : i == 1 ? ACCENT : rgba(255, 186, 0));
        y += 74 * u;
    }

    // driving style / transmission: a choice under the car
    if (step == 2 || step == 24) {
        bool style = step == 2;
        int sel = (int)mem_r32((style ? MENU_STYLE : MENU_TRANS) + 12) & 1;
        const char* title = style ? "DRIVING STYLE" : "TRANSMISSION";
        const char* opt[2] = {style ? "STANDARD" : "AUTOMATIC", style ? "DRIFT" : "MANUAL"};
        const char* desc[2] = {style ? "Grip driving: the car holds its line." : "The car shifts for you.",
                               style ? "A looser rear for sliding through the corners." : "You shift up and down yourself."};
        float bw = 940 * u, bx0 = cx - bw * 0.5f, by0 = c.H - 330 * u, bh = 190 * u;
        c.slant(bx0, by0, bx0 + bw, by0 + bh, 0, rgba(14, 16, 22, 236), rgba(6, 7, 10, 244), 1.5f * u);
        c.rect(bx0, by0, bx0 + bw, by0 + 6 * u, ACCENT, ACCENT_D);
        c.text(title, bx0 + 40 * u, by0 + 44 * u, 22 * u, ACCENT, ACCENT, -1, 1);
        c.text(desc[sel], bx0 + bw - 40 * u, by0 + 44 * u, 20 * u, SOFT, SOFT, 1, 1);
        for (int i = 0; i < 2; i++) {
            float ox0 = bx0 + 40 * u + i * (bw - 80 * u) * 0.5f, ox1 = ox0 + (bw - 80 * u) * 0.5f - 24 * u;
            bool s = i == sel;
            c.card(ox0, by0 + 84 * u, ox1, by0 + 156 * u, s, false, s ? ACCENT : rgba(255, 255, 255, 60));
            uint32_t tc = s ? rgba(16, 18, 24) : WHITE;
            c.text(opt[i], ox0 + 52 * u, by0 + 120 * u, 30 * u, tc, tc, -1, 0);
        }
        c.footer({{2, "Choose"}, {0, "Select"}, {1, "Back"}});
    } else {
        c.footer({{2, "Car"}, {3, "Colour"}, {0, "Select"}, {1, "Back"}});
    }
}

// ---- course -----------------------------------------------------------------------

void course_screen(FeCanvas& c) {
    c.backdrop("fe_course");
    float u = c.u;
    int maker = std::clamp((int)mem_r8(ARC_MAKER), 0, 9), car = std::clamp((int)mem_r8(ARC_CAR), 0, 3);
    c.header(crumb(kCars[maker][car].name), "COURSE", std::string(diff_name()));
    int n = std::clamp((int)mem_r8(MENU_COURSE), 1, 16), cur = mem_r8(MENU_COURSE + 1);
    std::vector<MenuItem> items = menu_items(MENU_COURSE, 12, 8);
    bool locked = cur >= 0 && cur < (int)items.size() && items[(size_t)cur].locked;
    // what the game printed: name (big), length ("mi"), the records panel
    // (kind 0: the screen's strings; 1 / 2: the records panel's text / times, at y 176 and 200)
    std::string name, len, rec[2][2];   // [total / fastest][time / car]
    for (const Str& s : g_str_shown) {
        if (s.font == 0) {
            bool is_len = s.s.size() < 10 && s.s.find("mi") != std::string::npos && isdigit((unsigned char)s.s[0]);
            if (is_len) len = s.s;
            else if (name.empty() && s.s != "Course" && s.s.size() > 2) name = s.s;
            continue;
        }
        if (s.s == "TOTAL RECORD" || s.s == "FASTEST LAP" || s.s.empty()) continue;
        int row = s.y < 170 ? -1 : s.y < 196 ? 0 : s.y < 222 ? 1 : -1;
        if (row < 0) continue;
        std::string& f = rec[row][s.font == 2 || s.s == "No Records" ? 0 : 1];
        if (f.empty()) f = s.s;
    }
    auto rec_text = [&](int r) {
        if (rec[r][0].empty()) return std::string("-");
        if (rec[r][0] == "No Records") return std::string("No record");
        return rec[r][0] + (rec[r][1].empty() ? "" : "   " + rec[r][1]);
    };
    // the game prints the old course's name and length for a few frames after a change
    static int last_cur = -1;
    static uint64_t changed_at = 0;
    if (cur != last_cur) { last_cur = cur; changed_at = c.t; }
    static std::string known_name[16], known_len[16];   // as the game printed them once settled
    if (cur >= 0 && cur < 16) {
        if (c.t - changed_at >= 16) {
            if (!name.empty()) known_name[cur] = name;
            if (!len.empty()) known_len[cur] = len;
        } else {
            name = known_name[cur];
            len = known_len[cur];
        }
    }
    if (name.empty() && cur >= 0 && cur < (int)items.size()) name = upper(items[(size_t)cur].label);
    // title strip: number, name, length, arrows
    float cy = 262 * u, cx = c.X0 + 960 * u;
    char num[8];
    snprintf(num, sizeof num, "%d", cur + 1);
    float nw = c.text_w(name, 60 * u);
    float tx = cx - nw * 0.5f + 40 * u;
    c.slant(tx - 112 * u, cy - 40 * u, tx - 36 * u, cy + 40 * u, 16 * u, ACCENT, ACCENT_D);
    c.text(num, tx - 66 * u, cy, 44 * u, WHITE, WHITE, 0, 0);
    c.text(name, tx, cy, 60 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 4 * u);
    if (!len.empty()) c.text(len, cx, cy + 72 * u, 26 * u, SOFT, DIM, 0, 1);
    c.arrows(cx, cy, std::max(nw * 0.5f + 150 * u, 600 * u), 26 * u, n > 1);
    // map (left) and the preview video (right), each on a panel
    float top = 380 * u, ph = 420 * u;
    float mx0 = c.X0 + 120 * u, mx1 = mx0 + 640 * u;
    float vx1 = c.X1 - 120 * u, vx0 = mx1 + 40 * u, vh = std::min(ph, (vx1 - vx0) * 0.5f);
    vx1 = vx0 + vh * 2.0f;
    float shift = (c.X1 - 120 * u - vx1) * 0.5f;   // centre the pair
    mx0 += shift; mx1 += shift; vx0 += shift; vx1 += shift;
    c.slant(mx0, top, mx1, top + vh, 0, PANEL, PANEL_D, 1.5f * u);
    c.text("LAYOUT", mx0 + 30 * u, top + 34 * u, 18 * u, DIM, DIM, -1, 1);
    if (!fe_course_map(c, arcade_course_file(cur), mx0, top + 40 * u, mx1, top + vh - 10 * u, locked)) {
        // no outline for it: the game's map sprite (about 110 x 70 native at (20, 80)), proportions kept
        float bh = vh - 90 * u, bw = bh * 110.0f / 70.0f;
        if (bw > mx1 - mx0 - 60 * u) { bw = mx1 - mx0 - 60 * u; bh = bw * 70.0f / 110.0f; }
        float bx = (mx0 + mx1 - bw) * 0.5f, by = top + 60 * u + (vh - 60 * u - bh) * 0.5f;
        c.sprite(20, 78, 130, 148, bx, by, bx + bw, by + bh);
    }
    c.layer();
    c.rect(vx0 - 8 * u, top - 8 * u, vx1 + 8 * u, top + vh + 8 * u, PANEL, PANEL_D);
    // the preview stream's frame only (VRAM x 448, page 7): while the stream restarts the game draws
    // its course map sprite there
    c.sprite(144, 86, 306, 170, vx0, top, vx1, top + vh, 7);
    c.video(arcade_course_file(cur), vx0, top, vx1, top + vh);   // a remade preview over the game's, if there is one
    c.layer();
    if (locked) {
        c.rect(vx0, top, vx1, top + vh, rgba(0, 0, 0, 170), rgba(0, 0, 0, 170));
        c.text("LOCKED", (vx0 + vx1) * 0.5f, top + vh * 0.5f - 20 * u, 40 * u, WHITE, SOFT, 0, 0);
        c.text("Clear the course four places before at every difficulty", (vx0 + vx1) * 0.5f, top + vh * 0.5f + 34 * u, 20 * u,
               SOFT, SOFT, 0, 1);
    }
    // records, side by side under the panels
    float ry = top + vh + 52 * u, mid = (mx0 + vx1) * 0.5f;
    c.stat(mx0, mid - 30 * u, ry, "TOTAL RECORD", rec_text(0), 28 * u);
    c.stat(mid + 30 * u, vx1, ry, "FASTEST LAP", rec_text(1), 28 * u);
    // the course list as a strip of numbered tabs
    float sy = c.H - 140 * u, tw = 50 * u, tg = 10 * u, sx = cx - (n * tw + (n - 1) * tg) * 0.5f;
    for (int i = 0; i < n; i++) {
        bool s = i == cur, lk = i < (int)items.size() && items[(size_t)i].locked;
        float x = sx + i * (tw + tg);
        uint32_t f = s ? ACCENT : lk ? rgba(20, 22, 28, 200) : rgba(40, 44, 56, 220);
        c.slant(x, sy, x + tw, sy + 36 * u, 8 * u, f, s ? ACCENT_D : f);
        snprintf(num, sizeof num, "%d", i + 1);
        uint32_t tc = s ? WHITE : lk ? FAINT : SOFT;
        c.text(num, x + tw * 0.5f + 4 * u, sy + 18 * u, 18 * u, tc, tc, 0, 1);
    }
    c.footer({{2, "Course"}, {0, "Race"}, {1, "Back"}});
}

}  // namespace

// ---- loading screen ------------------------------------------------------------------
//
// Shown in place of the game's "Loading..." (GTMAIN's loading task draws it
// through 0x800288BC, hooked below) and while Custom Race sets a race up
// through the game's own screens. Animated: the picture drifts slowly, a rev
// counter revs and shifts up through the gears, GT stripes slide along the
// bottom, and a driving tip changes every few seconds.

void fe_loading_screen(FeCanvas& c, const std::string& kicker, const std::string& title, const std::string& sub) {
    // one animation from the Custom Race set-up through GTMAIN's loading
    static uint64_t t0 = 0, last = 0;
    if (c.t - last > 30 || c.t < last) t0 = c.t;
    last = c.t;
    float u = c.u;
    double t = (double)(c.t - t0) / 60.0;   // seconds on this screen
    // backdrop: a slow zoom and drift across the art
    c.rect(0, 0, c.W, c.H, rgba(10, 12, 18), rgba(2, 3, 5));
    {
        float iw = (c.H + 2 * c.OY) * 16.0f / 9.0f, ih = c.H + 2 * c.OY;
        if (iw < c.W) { iw = c.W; ih = c.W * 9.0f / 16.0f; }
        float z = 1.0f / (1.06f + 0.04f * (float)std::sin(t * 0.05));
        float cx = 0.5f + 0.02f * (float)std::sin(t * 0.031), cy = 0.5f + 0.012f * (float)std::cos(t * 0.027);
        c.image("fe_loading", (c.W - iw) * 0.5f, (c.H - ih) * 0.5f, (c.W + iw) * 0.5f, (c.H + ih) * 0.5f, 0xFFFFFFFF,
                cx - 0.5f * z, cy - 0.5f * z, cx + 0.5f * z, cy + 0.5f * z);
    }
    float fade = (float)std::min(1.0, t / 0.4);   // the text fades in
    int fa = (int)(255 * fade);
    c.rect(0, c.H * 0.45f, c.W, c.H, rgba(0, 0, 0, 0), rgba(0, 0, 0, 220));
    c.rect(0, 0, c.W, 120 * u, rgba(0, 0, 0, 140), rgba(0, 0, 0, 0));
    // title block, bottom left
    float x = c.X0 + 120 * u, y = c.H - 300 * u;
    // (the title's descenders reach ~0.35 cap below it: the sub-title sits clear of them)
    c.slant(x - 40 * u, y - 46 * u, x - 26 * u, y + 130 * u, 18 * u, ACCENT, ACCENT_D);
    c.text(kicker, x, y - 22 * u, 24 * u, rgba(255, 112, 28, fa), rgba(255, 150, 80, fa), -1, 1);
    c.text(title, x - 4 * u, y + 34 * u, 64 * u, rgba(255, 255, 255, fa), rgba(206, 214, 230, fa), -1, 0, 0, 4 * u);
    if (!sub.empty()) c.text(sub, x, y + 116 * u, 26 * u, rgba(214, 220, 232, fa), rgba(214, 220, 232, fa), -1, 1);
    // driving tips, changing every 7 s with a short fade
    static const char* kTips[] = {
        "Brake in a straight line, then turn in: tyres have only so much grip to share.",
        "Wide in, tight at the apex, wide out: the fastest line is the longest straight.",
        "Easy on the throttle out of slow corners, or the rear steps out.",
        "A late apex sets up the next straight; an early one runs you wide.",
        "Race cars only meet race cars in Custom Race. Their wheels are made for racing too.",
        "Slipstream a faster car down the straight, then pull out before the braking zone.",
        "Look where you want to go, not at the wall.",
    };
    constexpr int NT = (int)(sizeof kTips / sizeof kTips[0]);
    {
        int k = (int)(t / 7.0) + (int)(t0 % NT);
        double ph = std::fmod(t, 7.0);
        float a = (float)std::clamp(std::min(ph / 0.5, (7.0 - ph) / 0.5), 0.0, 1.0) * fade;
        int ta = (int)(a * 255);
        c.text("TIP", x, c.H - 132 * u, 18 * u, rgba(150, 158, 174, ta), rgba(150, 158, 174, ta), -1, 1);
        c.text(kTips[k % NT], x + 60 * u, c.H - 132 * u, 22 * u, rgba(214, 220, 232, ta), rgba(214, 220, 232, ta), -1, 1);
    }
    // the rev counter, bottom right: revs up, shifts, next gear
    float dcx = c.X1 - 230 * u, dcy = c.H - 250 * u, R = 120 * u;
    const double cycle = 1.15;                         // seconds per gear
    double g = t / cycle;
    int gear = 1 + (int)g % 6;
    double ph = g - std::floor(g);
    double rev = ph < 0.82 ? 0.42 + 0.58 * (1 - std::pow(1 - ph / 0.82, 1.7)) : 1.0 - (ph - 0.82) / 0.18 * 0.58;
    if (gear == 1 && ph < 0.82) rev = 0.12 + 0.88 * (1 - std::pow(1 - ph / 0.82, 1.7));
    const float a0 = 2.35f, a1 = 7.07f;   // 135 deg .. 405 deg (clockwise in screen space)
    c.disc(dcx, dcy, R + 16 * u, rgba(8, 9, 12, 210), rgba(2, 2, 4, 230));
    for (int i = 0; i <= 40; i++) {
        float f = i / 40.0f, a = a0 + (a1 - a0) * f;
        bool major = i % 5 == 0, red = f > 0.8f;
        float r0 = R - (major ? 22 : 12) * u, r1 = R - 2 * u;
        uint32_t col = red ? rgba(230, 40, 30, fa) : f <= rev ? rgba(255, 255, 255, fa) : rgba(120, 126, 140, fa);
        c.line(dcx + std::cos(a) * r0, dcy + std::sin(a) * r0, dcx + std::cos(a) * r1, dcy + std::sin(a) * r1,
               (major ? 4.0f : 2.2f) * u, col);
    }
    // lit arc up to the needle
    for (int i = 0; i < 60; i++) {
        float f0 = i / 60.0f, f1 = (i + 1) / 60.0f;
        if (f0 > rev) break;
        float b0 = a0 + (a1 - a0) * f0, b1 = a0 + (a1 - a0) * std::min(f1, (float)rev), r = R + 7 * u;
        c.line(dcx + std::cos(b0) * r, dcy + std::sin(b0) * r, dcx + std::cos(b1) * r, dcy + std::sin(b1) * r, 5 * u,
               f0 > 0.8f ? rgba(255, 60, 40, fa) : rgba(255, 112, 28, fa));
    }
    float na = a0 + (a1 - a0) * (float)rev;
    c.line(dcx - std::cos(na) * 16 * u, dcy - std::sin(na) * 16 * u, dcx + std::cos(na) * (R - 10 * u),
           dcy + std::sin(na) * (R - 10 * u), 5 * u, rgba(255, 70, 40, fa));
    c.disc(dcx, dcy, 14 * u, rgba(40, 42, 50, fa), rgba(20, 21, 26, fa));
    char gb[4];
    snprintf(gb, sizeof gb, "%d", gear);
    c.text(gb, dcx, dcy + 60 * u, 44 * u, rgba(255, 112, 28, fa), rgba(255, 150, 80, fa), 0, 0);
    // "LOADING" with running dots
    std::string ld = "LOADING";
    int dots = (int)(t * 2.5) % 4;
    c.text(ld, dcx - 30 * u, dcy + R + 62 * u, 26 * u, rgba(255, 255, 255, fa), rgba(214, 220, 232, fa), 0, 0, 0, 2 * u);
    float lw = c.text_w(ld, 26 * u, 0);
    for (int i = 0; i < 3; i++) {
        uint32_t dc = i < dots ? rgba(255, 112, 28, fa) : rgba(255, 255, 255, fa / 5);
        c.disc(dcx - 30 * u + lw * 0.5f + 16 * u + i * 16 * u, dcy + R + 72 * u, 4 * u, dc, dc);
    }
    // GT stripes sliding along the bottom edge
    float sy = c.H - 54 * u, sh = 10 * u, period = 260 * u;
    float off = (float)std::fmod(t * 220.0 * u, (double)period);
    for (float sx = -period + off; sx < c.W; sx += period) {
        c.slant(sx, sy, sx + 90 * u, sy + sh, 8 * u, rgba(255, 112, 28, fa / 2), rgba(214, 64, 10, fa / 2));
        c.slant(sx + 104 * u, sy, sx + 150 * u, sy + sh, 8 * u, rgba(255, 255, 255, fa / 5), rgba(255, 255, 255, fa / 5));
        c.slant(sx + 164 * u, sy, sx + 184 * u, sy + sh, 8 * u, rgba(255, 255, 255, fa / 9), rgba(255, 255, 255, fa / 9));
    }
}

namespace {
// The kicker / title / sub-title for GTMAIN's own loading screen.
void game_loading(FeCanvas& c) {
    const char* title = custom_race_title();
    if (title) {
        fe_loading_screen(c, "CUSTOM RACE", title_case(title), custom_race_subtitle());
        return;
    }
    fe_loading_screen(c, "GRAN TURISMO", "Get ready", "");
}
// Between the title and GT mode (detect: g_hold).
void hold_screen(FeCanvas& c) {
    if (g_hold == 1) fe_loading_screen(c, "GRAN TURISMO", "Simulation Mode", "Opening the garage doors");
    else fe_loading_screen(c, "SIMULATION MODE", "Main Menu", "");
}
}  // namespace

bool fe_title_quit_chosen();

// ---- title screen --------------------------------------------------------------------
//
// The title is a 24-bit movie with its four items uploaded over it every
// frame (336 x 40 each); redrawn: the city at night (tools/hd_boot.py), the
// GT emblem, the name, the four items and the copyright line. Cursor: GTOS
// 0x8004DACC (0 Arcade Mode, 1 Replay Theater, 2 Simulation Mode, 3 Options).

namespace {

// a little chequered flag, leaning like the type
void chequer(FeCanvas& c, float x, float y, float h, uint32_t a) {
    float s = h / 3.0f, lean = s * 0.28f;
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 5; k++) {
            bool dark = (r + k) & 1;
            uint32_t col = dark ? rgba(20, 20, 24, a) : rgba(250, 250, 255, a);
            float x0 = x + k * s + (2 - r) * lean, y0 = y + r * s;
            c.slant(x0, y0, x0 + s, y0 + s, lean, col, col);
        }
}

// ---- the title's news tile -----------------------------------------------------------
//
// Top right of the title: news and announcements from the recomps' news site
// (news.cpp), pinned first, then newest, turning every 8 s. Hidden until there is
// something to show (first run offline, or [news] enabled=0).

#ifndef GT_HEADLESS_ONLY
// Words that fit `width`, at most `max_lines`; the last one ends "..." if cut.
std::vector<std::string> wrap_lines(FeCanvas& c, const std::string& s, float cap, int font, float width, int max_lines) {
    std::vector<std::string> out;
    std::string line;
    bool cut = false;
    for (size_t i = 0; i < s.size() && !cut;) {
        size_t e = s.find(' ', i);
        if (e == std::string::npos) e = s.size();
        std::string w = s.substr(i, e - i);
        i = e + 1;
        if (w.empty()) continue;
        std::string longer = line.empty() ? w : line + " " + w;
        if (line.empty() || c.text_w(longer, cap, font) <= width) {
            line = longer;
            continue;
        }
        out.push_back(line);
        line = w;
        cut = (int)out.size() == max_lines;
    }
    if (!cut && !line.empty()) out.push_back(line);
    // a word wider than the box on its own: shortened
    for (std::string& l : out)
        while (l.size() > 4 && c.text_w(l, cap, font) > width) l.resize(l.size() - 4), l += "...";
    if (cut) {
        std::string& l = out.back();
        while (!l.empty() && c.text_w(l + "...", cap, font) > width) {
            size_t sp = l.find_last_of(' ');
            l.resize(sp == std::string::npos ? l.size() - 1 : sp);
        }
        l += "...";
    }
    return out;
}

bool news_tile_ready() {
    news_start();
    bool any = !news_items().empty();
    news_ui::shown = any;
    return any;
}

// The item the tile and the reader show: L1 / R1 (news_ui::step) and, while the
// tile is not selected, the next one every 8 s. `since`: when it came up (vblanks).
struct NewsView {
    int cur = 0;
    uint64_t since = 0;
    int top = 0;   // the reader's first entry shown
    uint64_t seen = 0;   // last drawn (vblanks)
};
NewsView g_news_view;

int news_current(FeCanvas& c, int n) {
    NewsView& v = g_news_view;
    const uint64_t kHold = 8 * 60;
    // back on the title (or first time): from the first item, its full time
    if (v.seen == 0 || c.t < v.seen || c.t - v.seen > 30 || v.cur >= n) v.cur = 0, v.since = c.t, v.top = 0;
    v.seen = c.t;
    if (news_ui::focus || news_ui::reading) v.since = c.t > 30 ? c.t - 30 : 0;   // its 8 s start again when let go
    if (int s = news_ui::step.exchange(0)) {
        v.cur = ((v.cur + s) % n + n) % n;
        v.since = c.t;
        v.top = 0;
    } else if (!news_ui::focus && !news_ui::reading && n > 1 && c.t - v.since >= kHold) {
        v.cur = (v.cur + 1) % n;
        v.since = c.t;
        v.top = 0;
    }
    return v.cur;
}

// A news picture faded: the renderer draws pictures at full, 1/2 or 1/4 opacity.
uint32_t news_pic_tint(int fa) { return fa >= 220 ? 0xFFFFFFFFu : fa >= 120 ? 0x80FFFFFFu : 0x40FFFFFFu; }

// The tabs on the tile's / reader's header, right-aligned at `pr`: L1, a dot per item, R1.
// How far the tabs reach left of pr (0 with one item).
float news_tabs_w(FeCanvas& c, int n, float s) {
    if (n < 2) return 0;
    bool xb = prompt_style() == 1;
    float pl = c.text_w(xb ? "LB" : "L1", 13 * s, 1) + 16 * s, pr = c.text_w(xb ? "RB" : "R1", 13 * s, 1) + 16 * s;
    return pr + 14 * s + n * 18 * s - 4 * s + pl;
}

// The header title at cap, made smaller if it would run into the tabs.
void news_title(FeCanvas& c, float px, float pr, float y, float cap, int n, float s) {
    float room = pr - news_tabs_w(c, n, s) - (n > 1 ? 18 * s : 0) - px;
    float w = c.text_w("NEWS & ANNOUNCEMENTS", cap, 1);
    if (w > room && room > 0) cap *= room / w;
    c.text("NEWS & ANNOUNCEMENTS", px, y, cap, ACCENT, ACCENT, -1, 1);
}

void news_tabs(FeCanvas& c, int n, int cur, float pr, float y, float s) {
    if (n < 2) return;
    float u = c.u;
    bool xb = prompt_style() == 1;
    auto pill = [&](const char* t, float x1) {
        float w = c.text_w(t, 13 * s, 1) + 16 * s;
        c.rrect(x1 - w, y - 12 * s, x1, y + 12 * s, 7 * s, rgba(255, 255, 255, 34), rgba(255, 255, 255, 34));
        c.text(t, x1 - w * 0.5f, y, 13 * s, SOFT, SOFT, 0, 1);
        return w;
    };
    float x = pr - pill(xb ? "RB" : "R1", pr) - 14 * s;
    for (int k = n - 1; k >= 0; k--) {
        bool on = k == cur;
        c.disc(x - 5 * s, y, (on ? 6 : 4.5f) * s, on ? WHITE : FAINT, on ? WHITE : FAINT);
        x -= 18 * s;
    }
    pill(xb ? "LB" : "L1", x + 4 * s);
    (void)u;
}

// Kind, PINNED / NEW and date on one row from (px, ty); returns where it ends.
float news_chips(FeCanvas& c, const NewsItem& it, float px, float ty, float s, int fa) {
    const char* kind = it.announcement ? "ANNOUNCEMENT" : "NEWS";
    float kcap = 15 * s, kw = c.text_w(kind, kcap, 1) + 22 * s;
    uint32_t kc = it.announcement ? rgba(255, 112, 28, fa) : rgba(96, 102, 118, fa);
    c.rrect(px, ty - 13 * s, px + kw, ty + 13 * s, 13 * s, kc, kc);
    float cx = px + kw + 12 * s;
    if (it.pinned) {
        float pw = c.text_w("PINNED", kcap, 1) + 22 * s;
        c.rrect(cx, ty - 13 * s, cx + pw, ty + 13 * s, 13 * s, rgba(255, 255, 255, fa * 40 / 255), rgba(255, 255, 255, fa * 40 / 255));
        c.layer();   // text over the chips
        c.text("PINNED", cx + pw * 0.5f, ty, kcap, rgba(236, 238, 246, fa), rgba(236, 238, 246, fa), 0, 1);
        cx += pw + 14 * s;
    } else {
        c.layer();
        if (news_is_recent(it.date))
            cx += c.text("NEW", cx, ty, kcap + 2 * s, rgba(255, 196, 64, fa), rgba(255, 160, 40, fa), -1, 1) + 14 * s;
    }
    c.text(kind, px + kw * 0.5f, ty, kcap, rgba(255, 255, 255, fa), rgba(255, 255, 255, fa), 0, 1);
    return cx + c.text(news_date_text(it.date), cx, ty, 17 * s, rgba(150, 158, 174, fa), rgba(150, 158, 174, fa), -1, 1);
}

// A picture fitted to `w` wide, at most `max_h` tall (cropped top and bottom to fit).
// Its height, or 0 while it is not ready.
float news_picture(FeCanvas& c, const std::string& url, float x, float y, float w, float max_h, uint32_t tint, bool draw = true) {
    int iw = 0, ih = 0;
    if (url.empty() || !news_image_size(url, iw, ih)) return 0;
    float h = w * (float)ih / (float)iw, v0 = 0, v1 = 1;
    if (h > max_h) {
        float keep = max_h / h;
        v0 = 0.5f - keep * 0.5f, v1 = 0.5f + keep * 0.5f;
        h = max_h;
    }
    if (draw) c.image("news:" + url, x, y, x + w, y + h, tint, 0, v0, 1, v1);
    return h;
}

// The tile; its height (it grows for a banner picture).
float news_tile(FeCanvas& c, float x0, float y0, float x1) {
    std::vector<NewsItem> items = news_items();
    if (items.empty()) return 0;
    float u = c.u;
    int n = std::min((int)items.size(), 8);
    int cur = news_current(c, n);
    const NewsItem& it = items[(size_t)cur];
    bool focus = news_ui::focus || news_ui::reading;
    double ph = (double)(c.t - g_news_view.since) / 60.0, left = 8.0 - ph;
    float fade = (float)std::clamp(ph / 0.3, 0.0, 1.0);
    if (n > 1 && !focus) fade = std::min(fade, (float)std::clamp(left / 0.3, 0.0, 1.0));
    int fa = (int)(255 * fade);

    float px = x0 + 26 * u, pr = x1 - 26 * u, tw = pr - px;
    float hy = y0 + 34 * u;
    float bh = news_picture(c, it.image, px, 0, tw, 118 * u, 0, false);
    float ty = bh > 0 ? hy + 40 * u + bh + 34 * u : hy + 58 * u;
    float y1 = ty + (bh > 0 ? 200 : 230) * u;   // clear of the name under the emblem

    // panel (lit round the edge while selected)
    if (focus) {
        float pulse = 0.5f + 0.5f * (float)std::sin((double)c.t / 60.0 * 5.0);
        int ga = (int)(150 + 105 * pulse);
        c.rrect(x0 - 4 * u, y0 - 4 * u, x1 + 4 * u, y1 + 4 * u, 18 * u, rgba(255, 112, 28, ga), rgba(214, 64, 10, ga));
    }
    c.rrect(x0, y0, x1, y1, 14 * u, rgba(14, 16, 22, 232), rgba(6, 7, 10, 242));
    c.rect(x0 + 14 * u, y0, x1 - 14 * u, y0 + 4 * u, ACCENT, ACCENT_D);
    // header: title, then the tabs
    news_title(c, px, pr, hy, 19 * u, n, u);
    news_tabs(c, n, cur, pr, hy, u);
    c.line(px, hy + 24 * u, pr, hy + 24 * u, 1.5f * u, rgba(255, 255, 255, 34));
    // the timer: the divider fills up until the next item comes round (not while selected)
    if (n > 1 && !focus) {
        float k = (float)std::clamp(ph / 8.0, 0.0, 1.0);
        if (k > 0) c.rect(px, hy + 22.5f * u, px + tw * k, hy + 25.5f * u, ACCENT_D, ACCENT);
    }
    if (bh > 0 && fa > 24) {
        c.layer();
        news_picture(c, it.image, px, hy + 40 * u, tw, 118 * u, news_pic_tint(fa));
    }

    // the item: kind and date, headline, summary
    news_chips(c, it, px, ty, u, fa);
    float hcap = 29 * u, hline = 40 * u;
    std::vector<std::string> head = wrap_lines(c, it.title, hcap, 0, tw, 2);
    float y = ty + 50 * u;
    for (const std::string& l : head) {
        c.text(l, px, y, hcap, rgba(255, 255, 255, fa), rgba(214, 220, 236, fa), -1, 0, 0, 2 * u);
        y += hline;
    }
    float scap = 20 * u, sline = 30 * u;
    y += 4 * u;
    float foot = y1 - 30 * u;   // the prompt's row
    int lines = (int)((foot - 22 * u - (y - scap * 0.5f)) / sline);
    if (lines > 0 && !it.summary.empty())
        for (const std::string& l : wrap_lines(c, it.summary, scap, 1, tw, lines)) {
            c.text(l, px, y, scap, rgba(214, 220, 232, fa), rgba(190, 198, 214, fa), -1, 1);
            y += sline;
        }
    // the prompt: Up selects the tile, then Cross reads the item
    c.layer();
    const char* p = focus ? "READ" : "SELECT";
    float pw = c.text(p, pr, foot, 17 * u, focus ? WHITE : DIM, focus ? WHITE : DIM, 1, 1);
    c.button(focus ? 0 : 3, pr - pw - 20 * u, foot, 13 * u);
    return y1 - y0;
}

// The reader: the whole item over the title, scrolled a line (or picture) at a time.
void news_reader(FeCanvas& c) {
    std::vector<NewsItem> items = news_items();
    if (items.empty()) return;
    float u = c.u;
    int n = std::min((int)items.size(), 8);
    int cur = news_current(c, n);
    const NewsItem& it = items[(size_t)cur];
    float cx = c.X0 + 960 * u;
    float x0 = cx - 720 * u, x1 = cx + 720 * u, y0 = 60 * u, y1 = c.H - 60 * u;
    float px = x0 + 60 * u, pr = x1 - 60 * u, tw = pr - px;

    c.rect(0, -c.OY, c.W, c.H + c.OY, rgba(0, 0, 0, 200), rgba(0, 0, 0, 200));
    c.rrect(x0, y0, x1, y1, 18 * u, rgba(16, 18, 25, 250), rgba(7, 8, 11, 252));
    c.rect(x0 + 18 * u, y0, x1 - 18 * u, y0 + 5 * u, ACCENT, ACCENT_D);
    float hy = y0 + 44 * u;
    news_title(c, px, pr, hy, 24 * u, n, 1.3f * u);
    news_tabs(c, n, cur, pr, hy, 1.3f * u);
    c.line(px, hy + 30 * u, pr, hy + 30 * u, 1.5f * u, rgba(255, 255, 255, 34));

    // the article as entries, each a line of text or a picture
    struct Entry {
        int kind;            // 0 text, 1 picture, 2 chips row
        std::string s;
        float h, gap;        // height, space above
        float cap = 0; int font = 1; float indent = 0; bool bullet = false;
        uint32_t c0 = 0, c1 = 0;
    };
    std::vector<Entry> es;
    auto text_block = [&](const std::string& s, float cap, int font, float line, float gap, uint32_t c0, uint32_t c1,
                          float indent = 0, bool bullet = false) {
        bool first = true;
        for (const std::string& l : wrap_lines(c, s, cap, font, tw - indent, 1000)) {
            Entry e{0, l, line, first ? gap : 0, cap, font, indent, bullet && first, c0, c1};
            es.push_back(e);
            first = false;
        }
    };
    auto picture = [&](const std::string& url, float max_h, float gap) {
        float h = news_picture(c, url, px, 0, tw, max_h, 0, false);
        if (h > 0) es.push_back(Entry{1, url, h, gap, max_h});
    };
    picture(it.image, 420 * u, 0);
    es.push_back(Entry{2, "", 30 * u, es.empty() ? 0 : 28 * u});
    text_block(it.title, 46 * u, 0, 60 * u, 22 * u, WHITE, rgba(214, 220, 236));
    for (size_t i = 0; i < it.body.size(); i++) {
        const NewsBlock& b = it.body[i];
        bool after_bullet = i > 0 && it.body[i - 1].kind == NewsBlock::BULLET;
        switch (b.kind) {
        case NewsBlock::HEAD: text_block(b.text, 31 * u, 0, 46 * u, 30 * u, ACCENT, ACCENT); break;
        case NewsBlock::BULLET:
            text_block(b.text, 24 * u, 1, 37 * u, after_bullet ? 4 * u : 18 * u, SOFT, rgba(190, 198, 214), 30 * u, true);
            break;
        case NewsBlock::IMAGE: picture(b.text, 520 * u, 22 * u); break;
        default: text_block(b.text, 24 * u, 1, 37 * u, 20 * u, SOFT, rgba(190, 198, 214)); break;
        }
    }

    // scrolling: the first entry shown; the last place is where the end just fits
    float top = hy + 56 * u, bot = y1 - 74 * u, room = bot - top;
    int last = (int)es.size() - 1;
    {
        float h = 0;
        int k = (int)es.size() - 1;
        for (; k >= 0; k--) {
            float add = es[(size_t)k].h + (h > 0 ? es[(size_t)k + 1].gap : 0);
            if (h + add > room) break;
            h += add;
        }
        last = std::max(0, k + 1);
    }
    NewsView& v = g_news_view;
    v.top = std::clamp(v.top + news_ui::scroll.exchange(0), 0, last);
    float y = top;
    int shown_to = v.top;
    for (int k = v.top; k < (int)es.size(); k++) {
        const Entry& e = es[(size_t)k];
        if (k > v.top) y += e.gap;
        if (y + e.h > bot + 0.5f) break;
        shown_to = k;
        if (e.kind == 1) {
            c.layer();
            news_picture(c, e.s, px, y, tw, e.cap, 0xFFFFFFFFu);
        } else if (e.kind == 2) {
            news_chips(c, it, px, y + e.h * 0.5f, 1.25f * u, 255);
            c.layer();
        } else {
            float my = y + e.h * 0.5f;
            if (e.bullet) c.disc(px + 10 * u, my, 4.5f * u, ACCENT, ACCENT);
            c.text(e.s, px + e.indent, my, e.cap, e.c0, e.c1, -1, e.font, 0, e.font == 0 ? 2 * u : 0);
        }
        y += e.h;
    }
    // scroll bar, when it does not all fit
    if (last > 0) {
        float sx = x1 - 26 * u, s0 = top, s1 = bot;
        c.rrect(sx - 3 * u, s0, sx + 3 * u, s1, 3 * u, rgba(255, 255, 255, 28), rgba(255, 255, 255, 28));
        float a = (float)v.top / (float)(es.size()), b = (float)(shown_to + 1) / (float)es.size();
        c.rrect(sx - 3 * u, s0 + (s1 - s0) * a, sx + 3 * u, s0 + (s1 - s0) * b, 3 * u, SOFT, SOFT);
    }
    // prompts
    c.layer();
    c.line(px, y1 - 64 * u, pr, y1 - 64 * u, 1.5f * u, rgba(255, 255, 255, 34));
    float fy = y1 - 34 * u, fx = pr;
    auto prompt = [&](int b, const char* label) {
        fx -= c.text(label, fx, fy, 20 * u, SOFT, SOFT, 1, 1);
        float r = 15 * u;
        c.button(b, fx - 12 * u - (b == 6 ? r * 1.9f : r), fy, r);
        fx -= 12 * u + (b == 6 ? r * 3.8f : 2 * r) + 34 * u;
    };
    prompt(1, "BACK");
    if (n > 1) prompt(6, "ARTICLE");
    if (last > 0) prompt(3, "SCROLL");
}
#endif

void title_screen(FeCanvas& c) {
    float u = c.u;
    double t = (double)c.t / 60.0;
    c.backdrop("fe_title");
    // darken the lower part for the items
    c.rect(0, c.H * 0.55f, c.W, c.H, rgba(0, 0, 0, 0), rgba(0, 0, 0, 200));
    float cx = c.X0 + 960 * u;
    // emblem, then the name under it
    float lh = 400 * u, lw = lh * 1586.0f / 976.0f;   // ui_gt_logo.png's proportions
    float ly = 92 * u;
    c.image("gt_logo", cx - lw * 0.5f, ly, cx + lw * 0.5f, ly + lh);
    c.layer();
    float ny = ly + lh + 70 * u;
    c.text("GRAN TURISMO ENHANCED", cx, ny, 90 * u, WHITE, rgba(214, 220, 236), 0, 0, 5 * u, 6 * u);
    c.text("THE REAL DRIVING SIMULATOR", cx, ny + 80 * u, 34 * u, WHITE, rgba(214, 220, 236), 0, 1, 3 * u);
    // the four items, two columns, and Quit Game under them (fe_title_pad)
    int cur = fe_title_quit_chosen() ? 4 : mem_r8(0x8004DACC) & 3;
    if (news_ui::focus || news_ui::reading) cur = -1;   // the news tile is selected
    static const struct { const char* label; int icon; } kItems[5] = {
        {"Arcade Mode", 0}, {"Replay Theater", 2}, {"Simulation Mode", 1}, {"Options", 2}, {"Quit Game", 3}};
    float colx[2] = {cx - 520 * u, cx + 160 * u}, rowy[3] = {c.H - 330 * u, c.H - 245 * u, c.H - 160 * u};
    float icap = 44 * u;
    float pulse = 0.5f + 0.5f * (float)std::sin(t * 5.0);
    for (int i = 0; i < 5; i++) {
        int col = i & 1, row = i >> 1;
        float x = colx[col], y = rowy[row];
        bool sel = i == cur;
        float ih = 52 * u;
        if (sel) {
            float w = c.text_w(kItems[i].label, icap, 0) + 150 * u;
            int ga = (int)(70 + 70 * pulse);
            c.slant(x - 24 * u, y - ih * 0.62f, x + w, y + ih * 0.62f, ih * 0.3f, rgba(255, 112, 28, ga), rgba(214, 64, 10, ga / 2),
                    14 * u);
            c.slant(x - 24 * u, y + ih * 0.52f, x + w, y + ih * 0.62f, 3 * u, ACCENT, ACCENT_D);
        }
        int a = sel ? 255 : 205;
        if (kItems[i].icon == 2) {
            chequer(c, x, y - 18 * u, 36 * u, (uint32_t)a);
        } else if (kItems[i].icon == 3) {   // a power sign
            float r = 17 * u, px = x + 42 * u;
            uint32_t ic = rgba(236, 238, 246, a);
            for (int k = 0; k < 28; k++) {
                float a0 = 0.75f + k * 0.17f, a1 = a0 + 0.17f;   // the ring, open at the top
                c.line(px + std::sin(a0) * r, y - std::cos(a0) * r, px + std::sin(a1) * r, y - std::cos(a1) * r, 4 * u, ic);
            }
            c.line(px, y - r - 4 * u, px, y - 2 * u, 4 * u, ic);
        } else {
            uint32_t ic = kItems[i].icon == 0 ? rgba(22, 56, 232, a) : rgba(214, 14, 20, a);
            c.slant(x, y - 20 * u, x + 84 * u, y + 20 * u, 16 * u, ic, ic, 1.5f * u);
        }
        uint32_t tc = sel ? WHITE : rgba(214, 220, 232, 225);
        c.text(kItems[i].label, x + 110 * u, y, icap, tc, sel ? rgba(255, 230, 210) : rgba(170, 178, 196, 225), -1, 0,
               4 * u, 4 * u);
    }
#ifndef GT_HEADLESS_ONLY
    bool news = news_tile_ready();
    if (news && !news_ui::reading) {   // top right, beside the emblem and above the name
        c.layer();
        news_tile(c, c.X1 - 580 * u, 50 * u, c.X1 - 60 * u);
        c.layer();
    }
#endif
    {   // copyright line, its sign drawn (the UI font has no copyright sign)
        std::string cr = "1997, 1998 Sony Computer Entertainment Inc.";
        float cap = 26 * u, w = c.text_w(cr, cap, 1), r = cap * 0.62f, x0 = cx - (w + 2 * r + 12 * u) * 0.5f, y = c.H - 74 * u;
        uint32_t col = rgba(230, 232, 240);
        for (int i = 0; i < 32; i++) {
            float a0 = i * 6.2832f / 32, a1 = (i + 1) * 6.2832f / 32;
            c.line(x0 + r + std::cos(a0) * r, y + std::sin(a0) * r, x0 + r + std::cos(a1) * r, y + std::sin(a1) * r, 2.2f * u, col);
        }
        c.text("C", x0 + r, y, cap * 0.62f, col, col, 0, 1);
        c.text(cr, x0 + 2 * r + 12 * u, y, cap, col, col, -1, 1, 2 * u);
    }
#ifndef GT_HEADLESS_ONLY
    if (news && news_ui::reading) {   // an item opened from the tile, over everything
        c.layer();
        news_reader(c);
        c.layer();
    }
#endif
}

// ---- GT mode home: the town map ---------------------------------------------------------
//
// GTMENU's town map redrawn: the town at night (tools/hd_fe.py gt_town, laid
// out in the game's 640 x 480 map space), every place as a new icon where the
// game keeps it, the game's arrow gliding between them, and a panel for the
// place under the arrow with the player's credits.

enum PlaceKind { P_HOME, P_EXIT, P_RACE, P_WASH, P_DEALER, P_TEST, P_LICENCE };
struct Place { const char* name; PlaceKind kind; const char* country; };
// GTMENU's location order (table *(0x800A7600))
const Place kPlaces[16] = {
    {"HOME", P_HOME, nullptr},          {"EXIT", P_EXIT, nullptr},        {"GO RACE", P_RACE, nullptr},
    {"CAR WASH", P_WASH, nullptr},      {"TOYOTA", P_DEALER, "Japan"},    {"NISSAN", P_DEALER, "Japan"},
    {"HONDA / ACURA", P_DEALER, "Japan"}, {"MAZDA", P_DEALER, "Japan"},   {"SUBARU", P_DEALER, "Japan"},
    {"ASTON MARTIN", P_DEALER, "England"}, {"DODGE", P_DEALER, "U.S.A."}, {"TVR", P_DEALER, "England"},
    {"MITSUBISHI", P_DEALER, "Japan"},  {"CHEVROLET", P_DEALER, "U.S.A."}, {"MACHINE TEST", P_TEST, nullptr},
    {"LICENSE", P_LICENCE, nullptr},
};

uint32_t place_colour(PlaceKind k) {
    switch (k) {
    case P_HOME: return rgba(40, 110, 255);
    case P_EXIT: return rgba(110, 116, 132);
    case P_RACE: return rgba(30, 32, 40);
    case P_WASH: return rgba(0, 168, 196);
    case P_DEALER: return rgba(255, 156, 0);
    case P_TEST: return rgba(140, 92, 230);
    case P_LICENCE: return rgba(226, 28, 28);
    }
    return WHITE;
}

// A place's icon: a round badge in its colour with a white glyph.
void place_icon(FeCanvas& c, PlaceKind k, float x, float y, float r, int a) {
    uint32_t col = place_colour(k), w = rgba(255, 255, 255, a), dark = rgba(10, 11, 15, a);
    c.disc(x, y + r * 0.12f, r * 1.12f, rgba(0, 0, 0, a * 120 / 255), rgba(0, 0, 0, 0));   // shadow
    c.disc(x, y, r, (col & 0x00FFFFFFu) | ((uint32_t)a << 24), (col & 0x00FFFFFFu) | ((uint32_t)(a * 220 / 255) << 24));
    float s = r * 0.5f, lw = r * 0.13f;
    switch (k) {
    case P_HOME:   // a house
        c.quad(x, y - s * 1.05f, x + s * 1.05f, y - s * 0.05f, x - s * 1.05f, y - s * 0.05f, x, y - s * 1.05f, w, w);
        c.rect(x - s * 0.72f, y - s * 0.1f, x + s * 0.72f, y + s * 0.85f, w, w);
        c.rect(x - s * 0.2f, y + s * 0.25f, x + s * 0.2f, y + s * 0.85f, (col & 0x00FFFFFFu) | ((uint32_t)a << 24),
               (col & 0x00FFFFFFu) | ((uint32_t)a << 24));
        break;
    case P_EXIT:   // a door with an arrow out of it
        c.line(x - s * 0.8f, y - s * 0.9f, x - s * 0.8f, y + s * 0.9f, lw, w);
        c.line(x - s * 0.8f, y - s * 0.9f, x + s * 0.1f, y - s * 0.9f, lw, w);
        c.line(x - s * 0.8f, y + s * 0.9f, x + s * 0.1f, y + s * 0.9f, lw, w);
        c.line(x - s * 0.3f, y, x + s * 0.75f, y, lw, w);
        c.quad(x + s * 1.05f, y, x + s * 0.55f, y + s * 0.42f, x + s * 0.55f, y - s * 0.42f, x + s * 1.05f, y, w, w);
        break;
    case P_RACE: {   // chequered flag, 4 x 4
        float q = s * 0.5f;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                uint32_t cc = ((i + j) & 1) ? dark : w;
                c.rect(x - 2 * q + j * q, y - 2 * q + i * q, x - q + j * q, y - q + i * q, cc, cc);
            }
        break;
    }
    case P_WASH:   // three drops
        for (int i = 0; i < 3; i++) {
            float dx = (i - 1) * s * 0.72f, dy = (i == 1 ? -0.25f : 0.2f) * s;
            c.disc(x + dx, y + dy + s * 0.22f, s * 0.3f, w, w);
            c.quad(x + dx, y + dy - s * 0.42f, x + dx + s * 0.29f, y + dy + s * 0.16f, x + dx - s * 0.29f, y + dy + s * 0.16f,
                   x + dx, y + dy - s * 0.42f, w, w);
        }
        break;
    case P_DEALER: {   // a steering wheel
        c.disc(x, y, s * 1.02f, w, w);
        uint32_t cb = (col & 0x00FFFFFFu) | ((uint32_t)a << 24);
        c.disc(x, y, s * 0.78f, cb, cb);
        c.disc(x, y, s * 0.24f, w, w);
        c.line(x - s * 0.8f, y - s * 0.05f, x + s * 0.8f, y - s * 0.05f, lw * 1.1f, w);
        c.line(x, y, x, y + s * 0.8f, lw * 1.1f, w);
        break;
    }
    case P_TEST: {   // a gauge
        for (int i = 0; i <= 6; i++) {
            float an = 3.6652f + i * (2.618f / 6.0f);
            c.line(x + std::cos(an) * s * 0.72f, y + 0.15f * s + std::sin(an) * s * 0.72f, x + std::cos(an) * s * 0.98f,
                   y + 0.15f * s + std::sin(an) * s * 0.98f, lw * 0.8f, w);
        }
        float an = 3.6652f + 0.75f * 2.618f;
        c.line(x, y + 0.15f * s, x + std::cos(an) * s * 0.85f, y + 0.15f * s + std::sin(an) * s * 0.85f, lw, w);
        c.disc(x, y + 0.15f * s, s * 0.17f, w, w);
        break;
    }
    case P_LICENCE:   // the letter L, as on a licence card
        c.text("L", x, y + s * 0.04f, s * 1.5f, w, w, 0, 1);
        break;
    }
}

// A place's badge: a dealer shows its maker's emblem on a dark disc in the
// dealer colour, the rest their icon.
void place_badge(FeCanvas& c, const Place& p, float x, float y, float r) {
    const char* key = p.kind == P_DEALER ? fe_maker_logo(p.name) : nullptr;
    if (!key) { place_icon(c, p.kind, x, y, r, 255); return; }
    c.disc(x, y + r * 0.12f, r * 1.12f, rgba(0, 0, 0, 120), rgba(0, 0, 0, 0));
    c.disc(x, y, r, place_colour(P_DEALER), rgba(214, 120, 0));
    c.disc(x, y, r * 0.86f, rgba(22, 24, 32), rgba(10, 11, 15));
    c.logo(key, x, y, r * 1.42f);
}

// GT mode's current car: GTMENU keeps the garage at 0x8009BA9C (96-byte
// entries, u16 & 0xFFF = car id), the car in use s16 0x8009B908 (-1 none),
// the number of cars u16 0x8009B90A. Car data is GTMENU resource 13
// (0x80012A04: *(0x800805F8) + its offset at +16 + 12 * 13): 424-byte records
// from +24 {+0 code (first letter the maker), +90 u16 kg, +392 / +396 name /
// grade as {group << 16 | index} into the strings at *(res + 16)}; a group
// is 2 bytes then {len, chars, 0} strings (0x80031FD4 walks them).
using GtCar = FeGtCar;

std::string credits_text(uint32_t cr) {
    std::string d = std::to_string(cr), o;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += ',';
        o += d[i];
    }
    return o + " Cr.";
}

void gt_home(FeCanvas& c) {
    float u = c.u;
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop("fe_course", 0.2f);
    c.header("GRAN TURISMO", "SIMULATION MODE");
    // the map: 4:3 at the left, in the game's 640 x 480 space
    float mx0 = c.X0 + 96 * u, my0 = 200 * u, mh = 716 * u, mw = mh * 4.0f / 3.0f, mx1 = mx0 + mw, my1 = my0 + mh;
    float k = mw / 640.0f;
    c.rect(mx0 - 6 * u, my0 - 6 * u, mx1 + 6 * u, my1 + 6 * u, rgba(0, 0, 0, 140), rgba(0, 0, 0, 170));
    c.image("gt_town", mx0, my0, mx1, my1);
    c.layer();
    c.rect(mx0, my0, mx1, my0 + 4 * u, ACCENT, ACCENT_D);
    int cur = (int)mem_r32(GT_LOC_CUR);
    uint32_t tab = mem_r32(GT_LOC_TABLE);
    auto centre = [&](int i, float& x, float& y) {
        uint32_t e = tab + 8u * (uint32_t)i;
        x = mx0 + ((float)mem_r16(e) + (float)mem_r16(e + 4) * 0.5f) * k;
        y = my0 + ((float)mem_r16(e + 2) + (float)mem_r16(e + 6) * 0.5f) * k;
    };
    double t = (double)c.t / 60.0;
    float pulse = 0.5f + 0.5f * (float)std::sin(t * 4.0);
    // every place: icon and label (the selected one on top, larger)
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < 16; i++) {
            bool sel = i == cur;
            if (sel != (pass == 1)) continue;
            float x, y;
            centre(i, x, y);
            const Place& p = kPlaces[i];
            float r = (p.kind == P_DEALER || p.kind == P_WASH || p.kind == P_TEST ? 21 : 25) * u * (sel ? 1.22f : 1.0f);
            if (sel) {
                c.disc(x, y, r * 2.1f, rgba(255, 112, 28, (int)(70 + 60 * pulse)), rgba(255, 112, 28, 0));
                c.disc(x, y, r + 5 * u, ACCENT, ACCENT);
            } else {
                c.disc(x, y, r + 2.5f * u, rgba(10, 11, 15, 220), rgba(10, 11, 15, 220));
            }
            place_badge(c, p, x, y, r);
            float ly = y + r + 18 * u, cap = sel ? 19 * u : 15 * u;
            if (sel) {
                float w = c.text_w(p.name, cap, 1) + 28 * u;
                c.slant(x - w * 0.5f, ly - 15 * u, x + w * 0.5f, ly + 15 * u, 6 * u, rgba(250, 251, 255, 245), rgba(212, 218, 232, 245));
                c.text(p.name, x, ly, cap, rgba(16, 18, 24), rgba(16, 18, 24), 0, 1);
            } else {
                c.text(p.name, x, ly, cap, WHITE, SOFT, 0, 1, 2.5f * u);
            }
        }
    {   // the game's arrow, gliding to the place: a pointer leaning in from the lower right
        float ax = mx0 + (float)(int32_t)mem_r32(GT_ARROW_X) * k, ay = my0 + (float)(int32_t)mem_r32(GT_ARROW_Y) * k;
        if (ax >= mx0 && ax <= mx1 && ay >= my0 && ay <= my1) {
            float s = 30 * u, ox = ax + 8 * u, oy = ay + 8 * u;
            c.quad(ox, oy, ox + s * 0.95f, oy + s * 0.42f, ox + s * 0.5f, oy + s * 0.5f, ox + s * 0.42f, oy + s * 0.95f,
                   rgba(0, 0, 0, 120), rgba(0, 0, 0, 120), 4 * u);
            c.quad(ox - 2 * u, oy - 2 * u, ox + s * 0.9f, oy + s * 0.36f, ox + s * 0.46f, oy + s * 0.46f, ox + s * 0.36f,
                   oy + s * 0.9f, rgba(255, 255, 255), rgba(214, 220, 232), 1.2f * u);
            c.quad(ox + 3 * u, oy + 3 * u, ox + s * 0.72f, oy + s * 0.34f, ox + s * 0.44f, oy + s * 0.44f, ox + s * 0.34f,
                   oy + s * 0.72f, ACCENT, ACCENT_D, 1.0f * u);
        }
    }
    // right: credits, then the place under the arrow
    float px0 = mx1 + 48 * u, px1 = c.X1 - 96 * u;
    c.slant(px0, my0, px1, my0 + 130 * u, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, my0, px0 + 8 * u, my0 + 130 * u, ACCENT, ACCENT_D);
    c.text("CREDITS", px0 + 40 * u, my0 + 40 * u, 18 * u, DIM, DIM, -1, 1);
    c.text(credits_text(mem_r32(GT_CREDITS)), px0 + 40 * u, my0 + 88 * u, 44 * u, WHITE, SOFT, -1, 0, 0, 3 * u);
    c.text("DAY", px1 - 40 * u, my0 + 40 * u, 18 * u, DIM, DIM, 1, 1);
    c.text(std::to_string(mem_r32(GT_DAYS)), px1 - 40 * u, my0 + 88 * u, 44 * u, WHITE, SOFT, 1, 0, 0, 3 * u);
    {   // the car in use, under the credits
        float cy0 = my0 + 150 * u, cy1 = cy0 + 200 * u;
        GtCar car = gt_current_car();
        c.slant(px0, cy0, px1, cy1, 0, PANEL, PANEL_D, 1.5f * u);
        c.rect(px0, cy0, px0 + 8 * u, cy1, ACCENT, ACCENT_D);
        c.text("YOUR CAR", px0 + 40 * u, cy0 + 40 * u, 18 * u, DIM, DIM, -1, 1);
        if (car.count > 0) {
            char b[32];
            snprintf(b, sizeof b, car.count == 1 ? "%d CAR IN GARAGE" : "%d CARS IN GARAGE", car.count);
            c.text(b, px1 - 40 * u, cy0 + 40 * u, 18 * u, DIM, DIM, 1, 1);
        }
        float tx = px0 + 40 * u;
        if (car.ok && car.logo) {
            float lc = px0 + 40 * u + 56 * u, ly = cy0 + 122 * u;
            c.disc(lc, ly, 58 * u, rgba(22, 24, 32), rgba(10, 11, 15));
            c.logo(car.logo, lc, ly, 92 * u);
            tx = lc + 82 * u;
        }
        if (car.ok) {
            float cap = 40 * u, room = px1 - 40 * u - tx;
            float w = c.text_w(car.name, cap, 0);
            if (w > room) cap *= room / w;
            c.text(car.name, tx, cy0 + 108 * u, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
            c.text(car.grade, tx + 2 * u, cy0 + 156 * u, 22 * u, SOFT, SOFT, -1, 1);
        } else {
            c.text("No car yet", tx, cy0 + 108 * u, 40 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
            c.text("Buy one at a dealer to enter the races.", tx + 2 * u, cy0 + 156 * u, 22 * u, SOFT, SOFT, -1, 1);
        }
    }
    if (cur >= 0 && cur < 16) {
        const Place& p = kPlaces[cur];
        static const char* kKind[] = {"YOUR GARAGE", "GRAN TURISMO", "RACES", "SERVICE", "DEALER", "TEST TRACK", "LICENSE CENTER"};
        static const char* kDesc[] = {
            "Your garage: choose the car you drive, and see your collection of every car in the game.",
            "Leave Gran Turismo mode for the title screen.",
            "The race series, from the Sunday Cup up. Your licences decide which you can enter.",
            "A wash and wax for the car you drive.",
            "",
            "Take the car you drive to the test course and measure it: acceleration, top speed and more.",
            "Pass the tests for the B, A and International A licenses: each opens more of the races.",
        };
        float py0 = my0 + 370 * u, py1 = my1;
        uint32_t col = place_colour(p.kind);
        c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
        c.rect(px0, py0, px1, py0 + 6 * u, col == place_colour(P_RACE) ? ACCENT : col, col == place_colour(P_RACE) ? ACCENT_D : col);
        place_badge(c, p, px1 - 80 * u, py0 + 84 * u, 40 * u);
        std::string kick = kKind[p.kind];
        if (p.country) kick += std::string("  /  ") + upper(p.country);
        c.text(kick, px0 + 40 * u, py0 + 50 * u, 20 * u, ACCENT, rgba(255, 150, 80), -1, 1);
        c.text(p.name, px0 + 38 * u, py0 + 104 * u, 46 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
        float ty = py0 + 178 * u;
        std::string desc = kDesc[p.kind];
        if (p.kind == P_DEALER) desc = std::string("The ") + title_case(p.name) + " showroom: look over the line-up and buy.";
        for (const std::string& l : wrap(desc, 24 * u, px1 - px0 - 80 * u)) {
            c.text(l, px0 + 40 * u, ty, 24 * u, SOFT, SOFT, -1, 1);
            ty += 42 * u;
        }
    }
    c.footer({{3, "Move"}, {0, "Enter"}});
}

// ---- screens of text and buttons: Options, Replay Theater, memory card ----------------
//
// The game runs these screens as they are; what they print (gt_hud.cpp
// hook_front_text: each string with its glyph box, cap height and colour,
// which also carries the highlight) and the untextured boxes they draw
// (buttons, the selected slot, value bars: render_d3d11.cpp fe_2d) are laid
// out again over the new backdrop: the native 320 x 240 picture is mapped
// into a 4:3 panel, the title becomes the header, colours keep their role.

uint32_t role_colour(uint32_t bgr, bool text) {
    int r = bgr & 255, g = (bgr >> 8) & 255, b = (bgr >> 16) & 255;
    if (text && std::max({r, g, b}) <= 0x80) r = std::min(255, r * 2), g = std::min(255, g * 2), b = std::min(255, b * 2);   // 0x80 = as drawn
    int mx = std::max({r, g, b}), mn = std::min({r, g, b});
    if (mx < 40) return text ? FAINT : rgba(10, 12, 16, 230);
    if (mx - mn < 40) return text ? (mx > 150 ? WHITE : SOFT) : rgba(255, 255, 255, 40);   // white / grey
    if (b > r && b > g) return text ? rgba(120, 170, 255) : ACCENT;                     // blue: the selection
    if (r > g * 2 && r > b * 2) return text ? ACCENT : rgba(214, 34, 34);                 // red
    if (r > b * 2 && g > b) return text ? rgba(255, 186, 0) : rgba(255, 186, 0);          // orange / yellow
    if (g > r && g > b) return text ? rgba(70, 210, 140) : rgba(40, 170, 110);            // green
    return text ? SOFT : rgba(255, 255, 255, 40);
}

// 2 player battle's car screen: both players choose on one screen, player 1
// above, player 2 below. Laid out the same way, over the showroom: the game's
// 3D cars, its maker emblems and car-name pictures (sprites that are not
// letters) re-placed with the picture, the letters in the HD font.
void two_player_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage", 0.25f);
    c.header("ARCADE  /  2 PLAYER BATTLE", "CARS");
    float k = 3.0f * u, cx = c.X0 + 960 * u, top = 205 * u;
    auto X = [&](float x) { return cx + (x - 160.0f) * k; };
    auto Y = [&](float y) { return top + y * k; };
    // a panel per player
    for (int pl = 0; pl < 2; pl++) {
        float y0 = Y(pl * 120.0f) + (pl ? 8 * u : 0), y1 = Y(pl * 120.0f + 120.0f) - (pl ? 0 : 8 * u);
        c.slant(X(0) - 30 * u, y0, X(320) + 30 * u, y1, 0, rgba(14, 16, 22, 150), rgba(6, 7, 10, 190), 1.5f * u);
        uint32_t col = pl ? rgba(40, 110, 255) : ACCENT;
        c.rect(X(0) - 30 * u, y0, X(0) - 22 * u, y1, col, col);
        c.text(pl ? "PLAYER 2" : "PLAYER 1", X(0) - 10 * u, y0 + 26 * u, 20 * u, col, col, -1, 1);
    }
    c.game(0, 0, 320, 240, X(0), Y(0), X(320), Y(240));   // the cars
    c.layer();
    for (const PBox& b : g_box_shown) {
        if (b.x1 - b.x0 > 300 || b.x1 - b.x0 < 1) continue;
        uint32_t col = role_colour(b.bgr, false);
        float x0 = X(b.x0), x1 = X(b.x1), y0 = Y(b.y0), y1 = Y(b.y1);
        if (y1 - y0 < 3 * u) { c.rect(x0, y0, x1, y0 + 2 * u, (col & 0x00FFFFFFu) | 0x80000000u, (col & 0x00FFFFFFu) | 0x30000000u); continue; }
        c.slant(x0, y0, x1, y1, (y1 - y0) * 0.22f, col, col, 1.2f * u);
    }
    // emblems, car names, arrows: the game's pictures where they were
    for (const PSpr& p : g_spr_shown) {
        if (p.x1 - p.x0 > 200 || p.y1 - p.y0 > 120 || p.x1 <= p.x0) continue;
        if (p.w <= 32 && p.h <= 32 && glyph_char(p.u, p.v, p.w, p.h)) continue;   // a letter: drawn as text
        bool in_text = false;   // a printed string's glyph
        for (const PStr& t : g_pstr_shown) in_text |= p.x0 >= t.x0 - 1 && p.x1 <= t.x1 + 1 && p.y0 >= t.y0 - 1 && p.y1 <= t.y1 + 1;
        if (in_text) continue;
        c.sprite(p.x0, p.y0, p.x1, p.y1, X(p.x0), Y(p.y0), X(p.x1), Y(p.y1));
    }
    c.layer();
    for (const PStr& p : g_pstr_shown) {
        if (p.s == "PLAYER 1" || p.s == "PLAYER 2") continue;
        float mid = (p.x0 + p.x1) * 0.5f, cap = std::max(14 * u, p.cap * k * 0.95f);
        uint32_t col = role_colour(p.bgr, true);
        float y = Y((p.y0 + p.y1) * 0.5f);
        if (std::fabs(mid - 160.0f) < 6.0f) c.text(p.s, X(mid), y, cap, col, col, 0, 1, 0, 2 * u);
        else c.text(p.s, X((float)p.x0), y, cap, col, col, -1, 1, 0, 2 * u);
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// Lays out what a text screen printed (native 320 x 240: strings and boxes) in
// a panel under the header; the mapping it used comes back.
FeTextPanel text_panel(FeCanvas& c, const std::vector<PStr>& strs, const std::vector<PBox>& boxes, const char* crumb,
                       const char* art, const std::string& fallback_title) {
    float u = c.u;
    c.backdrop(art, 0.35f);
    // the title: the biggest string near the top
    const PStr* title = nullptr;
    for (const PStr& p : strs)
        if (p.y0 < 44 && (!title || p.cap > title->cap)) title = &p;
    c.header(crumb, title ? upper(title->s) : fallback_title);
    // the native picture below the title, mapped into a panel
    FeTextPanel m;
    m.k = 3.4f * u; m.cx = c.X0 + 960 * u; m.u = u;
    auto X = [&](float x) { return m.X(x); };
    auto Y = [&](float y) { return m.Y(y); };
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (const PStr& p : strs) {
        if (&p == title) continue;
        bx0 = std::min(bx0, (float)p.x0); bx1 = std::max(bx1, (float)p.x1);
        by0 = std::min(by0, (float)p.y0); by1 = std::max(by1, (float)p.y1);
    }
    for (const PBox& b : boxes) {
        if (b.y1 < 44 || b.x1 - b.x0 > 300) continue;
        bx0 = std::min(bx0, b.x0); bx1 = std::max(bx1, b.x1);
        by0 = std::min(by0, b.y0); by1 = std::max(by1, b.y1);
    }
    if (bx1 > bx0) {
        float px0 = std::min(X(bx0) - 60 * u, m.cx - 560 * u), px1 = std::max(X(bx1) + 60 * u, m.cx + 560 * u);
        float py0 = Y(by0) - 40 * u, py1 = Y(by1) + 40 * u;
        c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
        c.rect(px0, py0, px0 + 8 * u, py1, ACCENT, ACCENT_D);
        m.x0 = px0; m.y0 = py0; m.x1 = px1; m.y1 = py1;
    }
    // boxes: the selection and buttons as cards, bars as segments
    for (const PBox& b : boxes) {
        if (b.y1 < 44 || b.x1 - b.x0 > 300 || b.x1 - b.x0 < 1) continue;
        uint32_t col = role_colour(b.bgr, false);
        float x0 = X(b.x0), x1 = X(b.x1), y0 = Y(b.y0), y1 = Y(b.y1);
        if (y1 - y0 < 3 * u) {   // a rule
            c.rect(x0, y0, x1, y0 + 2 * u, (col & 0x00FFFFFFu) | 0x80000000u, (col & 0x00FFFFFFu) | 0x30000000u);
            continue;
        }
        // a level bar's segment (Music, SE): lit white, unlit faint
        if (b.x1 - b.x0 <= 6 && b.y1 - b.y0 <= 14) {
            int r = b.bgr & 255, g = (b.bgr >> 8) & 255, bl = (b.bgr >> 16) & 255;
            if (std::max({r, g, bl}) - std::min({r, g, bl}) < 40)
                col = std::max({r, g, bl}) > 150 ? rgba(255, 255, 255, 225) : rgba(255, 255, 255, 40);
        }
        if (b.semi) col = (col & 0x00FFFFFFu) | 0x90000000u;
        c.slant(x0, y0, x1, y1, (y1 - y0) * 0.22f, col, col, 1.2f * u);
    }
    // the strings: centred ones stay centred
    for (const PStr& p : strs) {
        if (&p == title) continue;
        float mid = (p.x0 + p.x1) * 0.5f, cap = std::max(14 * u, p.cap * m.k * 0.95f);
        bool centred = std::fabs(mid - 160.0f) < 6.0f;
        uint32_t col = role_colour(p.bgr, true);
        float y = Y((p.y0 + p.y1) * 0.5f);
        if (centred) c.text(p.s, X(mid), y, cap, col, col, 0, 1, 0, 2 * u);
        else c.text(p.s, X((float)p.x0), y, cap, col, col, -1, 1, 0, 2 * u);
    }
    return m;
}

void text_screen(FeCanvas& c) {
    uint32_t ctx = mem_r32(OS_CTX_PTR);
    uint32_t top = ram_ptr(ctx) ? mem_r32(ctx + 192 + 4 * (uint32_t)std::clamp((int)(int8_t)mem_r8(ctx + 256), 0, 15)) : 0;
    if (top == SCR_2P_CARS) { two_player_screen(c); return; }
    if (top == SCR_OPTIONS && options_pages_active()) { options_pages_draw(c); return; }
    const char* crumb = top == SCR_OPTIONS ? "GRAN TURISMO" : top == SCR_REPLAY_THEATER ? "GRAN TURISMO" : "MEMORY CARD";
    std::vector<PStr> strs = g_pstr_shown;
    std::vector<PBox> boxes = g_box_shown;
    if (top == SCR_OPTIONS) options_pages_game_strings(c, strs, boxes);
    text_panel(c, strs, boxes, crumb, top == SCR_REPLAY_THEATER ? "fe_course" : "fe_menu",
               top == SCR_OPTIONS ? "OPTIONS" : "REPLAY THEATER");
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

}  // namespace

FeTextPanel fe_text_panel(FeCanvas& c, const std::vector<FeString>& strs, const std::vector<FeBox>& boxes, const char* crumb,
                          const char* art, const std::string& fallback_title) {
    return text_panel(c, strs, boxes, crumb, art, fallback_title);
}

// The Simulation Home screen's EXIT badge, for the other GT screens.
void fe_gt_exit_icon(FeCanvas& c, float x, float y, float r, int a) { place_icon(c, P_EXIT, x, y, r, a); }

const std::vector<FeString>& fe_strings() { return g_pstr_shown; }
const std::vector<FeBox>& fe_boxes() { return g_box_shown; }
const std::vector<FeSprite>& fe_sprites() { return g_spr_shown; }
char fe_glyph_char(int u, int v, int w, int h) { return glyph_char(u, v, w, h); }
std::vector<std::string> fe_wrap(const std::string& s, float cap, float width) { return wrap(s, cap, width); }
std::string fe_upper(std::string s) { return upper(std::move(s)); }
std::string fe_credits_text(uint32_t cr) { return credits_text(cr); }

// On an output narrower than 16:9 the screens were laid out in a 16:9 band
// (FeCanvas): move it down to the middle, and stretch fills and panels that
// reach the band's top or bottom (backdrop dims, header / footer shading,
// side panels) out to the output's edges.
static void fe_place_band(FeCanvas& c) {
    if (c.OY <= 0) return;
    const float oy = c.OY, H = c.H, e = 0.5f;
    auto edge = [&](float& y) { if (y <= e) y = -oy; else if (y >= H - e) y = H + oy; };
    for (FeOp& op : *c.ops) {
        for (UiItem& it : op.ui) {
            if (it.kind == UiItem::RECT) { edge(it.y0); edge(it.y1); }
            if (it.kind == UiItem::QUAD)
                for (size_t i = 1; i < it.pts.size(); i += 2) edge(it.pts[i]);
            it.y0 += oy;
            it.y1 += oy;
            for (size_t i = 1; i < it.pts.size(); i += 2) it.pts[i] += oy;
        }
        if (op.kind != FeOp::UI) { op.d[1] += oy; op.d[3] += oy; }
    }
}

bool fe_build(std::vector<FeOp>& ops, int out_w, int out_h) {
    int s = fe_screen();
    if (s == FE_NONE) return false;
    if (s == FE_KEEP) {
        // the held frame without what comes from the game's frame buffer now (the next page)
        for (const FeOp& op : g_keep_ops)
            if (op.kind == FeOp::UI || op.kind == FeOp::IMAGE) ops.push_back(op);
        return !ops.empty();
    }
    if (s == FE_FADE) {
        // the held frame going dark over 20 frames
        for (const FeOp& op : g_keep_ops)
            if (op.kind == FeOp::UI || op.kind == FeOp::IMAGE) ops.push_back(op);
        FeCanvas c(ops, out_w, out_h);
        int a = (int)std::min<uint64_t>(255, g_fade_t * 255 / 20);
        c.rect(-4 * c.W, -c.OY - c.H, 5 * c.W, 2 * c.H + c.OY, rgba(0, 0, 0, a), rgba(0, 0, 0, a));
        return true;
    }
    FeCanvas c(ops, out_w, out_h);
    switch (s) {
    case FE_ARCADE: arcade_menu(c); break;
    case FE_DIFFICULTY: difficulty(c); break;
    case FE_MAKER: maker_screen(c); break;
    case FE_CAR: car_screen(c); break;
    case FE_COURSE: course_screen(c); break;
    case FE_CUSTOM: {
        bool on = custom_race_fe_build(c);
        if (on) fe_place_band(c);
        return on;
    }
    case FE_LOADING: game_loading(c); break;
    case FE_TITLE: title_screen(c); break;
    case FE_GT_HOME: gt_home(c); break;
    case FE_HOLD: hold_screen(c); break;
    case FE_TEXTSCR: text_screen(c); break;
    case FE_GTSCR: gt_screen_build(c); break;
    case FE_GTBRIEF: gt_brief_build(c); break;
    case FE_GTRESULT: gt_result_build(c); break;
    case FE_GTPRIZE: gt_prize_build(c); break;
    case FE_GTRPRIZE: gt_race_prize_build(c); break;
    case FE_GTCHAMP: gt_champion_build(c); break;
    case FE_GTNEWCAR: gt_new_car_build(c); break;
    case FE_GTPOST: gt_post_build(c); break;
    case FE_GTRECORDS: gt_records_build(c); break;
    case FE_GTCARD: gt_card_build(c); break;
    case FE_GTFILES: gt_files_build(c); break;
    case FE_GTKEYS: gt_keyboard_build(c); break;
    case FE_GTPRE: gt_prerace_build(c); break;
    default: return false;
    }
    gt_rail_flush(c);
    fe_place_band(c);
    if (s == FE_GT_HOME || s == FE_GTSCR || s == FE_TEXTSCR || s == FE_ARCADE) g_keep_ops = ops;
    g_gate_ops = ops;
    g_gate_built = vblank();
    return true;
}

// ---- Enhanced Mode: the game's own menus are never shown ----------------------
//
// The redrawn screens fall back to the game's frame whenever they don't
// recognise the screen, so a hitch (a page change, a screen not redrawn yet)
// used to show the old menu. In Enhanced Mode the gate turns that round:
// outside the race (and the movies) the game's frame is never presented.
// What stands in its place: for a short gap the last redrawn frame held, then
// the front end's backdrop, and if it lasts a card naming the screen. The game
// keeps running behind it.
namespace {
uint64_t g_gate_since = ~0ull, g_gate_last = ~0ull;

// where the game is, for the card and GT_GATELOG
std::string gate_where() {
    const char* m = module();
    char b[64];
    if (!strcmp(m, "gtos")) {
        uint32_t ctx = mem_r32(OS_CTX_PTR);
        int depth = ram_ptr(ctx) ? (int8_t)mem_r8(ctx + 256) : -1;
        uint32_t top = depth >= 1 && depth <= 15 ? mem_r32(ctx + 192 + 4 * (uint32_t)depth) : 0;
        snprintf(b, sizeof b, "gtos %08X", top);
    } else if (!strcmp(m, "gtmenu")) {
        snprintf(b, sizeof b, "gtmenu %X", mem_r32(GT_SCR_ID));
    } else {
        snprintf(b, sizeof b, "%s", m);
    }
    return b;
}
}  // namespace

bool fe_gate_hides_game(bool depth24, bool scene3d) {
    if (g_cfg.headless || g_cfg.original_game) return false;
    static const int force = [] {
        const char* e = dev_env("GT_GATE");   // debug: 0 off, 1 on (default on in Enhanced Mode), 2 everything
        return e && *e ? atoi(e) : -1;
    }();
    static const bool on = config_int("video.front_end", 1) != 0 && config_int("video.menu_art", 1) != 0;
    if (force == 0 || (force < 0 && !on)) return false;
    if (depth24) return false;                 // the movies (intro, title, endings) play as they are
    const char* m = module();
    bool hide = !strcmp(m, "gtos") || !strcmp(m, "gtmenu") ||   // the title, Arcade menus, GT Mode
                (!strcmp(m, "gtmain") && !scene3d);             // GTMAIN's 2D screens (the race and replay are 3D)
    if (force == 2) hide = true;                            // debug: every program, the race too (to see the card)
    static const bool glog = dev_env("GT_GATELOG") != nullptr;
    static std::string last;
    if (glog) {
        std::string now = hide ? gate_where() : std::string();
        if (now != last) rt_log(0, "gate %s at %llu", hide ? now.c_str() : "off", (unsigned long long)vblank());
        last = now;
    }
    return hide;
}

bool fe_gate_build(std::vector<FeOp>& ops, int out_w, int out_h, bool drew) {
    uint64_t now = vblank();
    if (g_gate_last == ~0ull || now - g_gate_last > 30) g_gate_since = now;   // (a 30 fps race presents every other vblank, menus less steadily)
    g_gate_last = now;
    uint64_t t = now - g_gate_since;
    // (a 30 fps screen presents each frame twice, the second time with nothing new drawn)
    static uint64_t drew_at = ~0ull;
    if (drew) drew_at = now;
    // a short gap right after a redrawn screen: that screen stays up (its own art and text,
    // without what comes from the game's frame buffer now)
    if (t < 45 && g_gate_built != ~0ull && now - g_gate_built < 45 + t) {
        for (const FeOp& op : g_gate_ops)
            if (op.kind == FeOp::UI || op.kind == FeOp::IMAGE || op.kind == FeOp::VIDEO) ops.push_back(op);
        if (!ops.empty()) return true;
    }
    if (drew_at == ~0ull || now - drew_at > 8) {   // the game shows nothing: black, as it is (the card counts from what it draws)
        g_gate_since = now;
        return false;
    }
    FeCanvas c(ops, out_w, out_h);
    // the game is loading (before and after the opening movie, between programs):
    // the loading screen, its text and animation included
    fe_loading_screen(c, "GRAN TURISMO", "Get ready", "");
    if (t >= 180) {   // still here after 3 s (hand-offs take ~100 frames): say so, softly
        int a = (int)std::min<uint64_t>(255, (t - 180) * 255 / 20);
        float u = c.u, cw = 900 * u, ch = 190 * u, cx = (c.W - cw) * 0.5f, cy = (c.H - ch) * 0.5f;
        c.rrect(cx, cy, cx + cw, cy + ch, 18 * u, rgba(14, 16, 22, a * 214 / 255), rgba(6, 7, 10, a * 228 / 255));
        c.slant(cx + 40 * u, cy + 40 * u, cx + 52 * u, cy + ch - 40 * u, 12 * u, rgba(255, 112, 28, a), rgba(214, 64, 10, a));
        c.text("GRAN TURISMO", cx + 84 * u, cy + 56 * u, 22 * u, rgba(255, 112, 28, a), rgba(255, 150, 80, a), -1, 1);
        c.text("This screen hasn't been redrawn yet", cx + 80 * u, cy + 104 * u, 40 * u, rgba(255, 255, 255, a),
               rgba(206, 214, 230, a), -1, 0, 0, 3 * u);
        c.text("The game is running behind it (" + gate_where() + "). Back / Triangle usually leaves it.", cx + 84 * u,
               cy + 150 * u, 20 * u, rgba(190, 196, 210, a), rgba(160, 166, 180, a), -1, 1);
    }
    return true;
}
#endif
