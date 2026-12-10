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
    if (const char* prev = dev_env("GT_PREVIEW_NEWCAR"); prev && *prev && strcmp(module(), "gtmenu") == 0)
        return FE_GTNEWCAR;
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
#include "gt_vec_art.inc"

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
void FeCanvas::stroke(const std::vector<float>& pts, bool closed, float w, uint32_t c, float feather) {
    if (pts.size() < 4) return;
    UiItem it;
    it.kind = UiItem::STROKE;
    it.pts = pts;
    it.align = closed ? 1 : 0;
    it.r = w;
    it.outline = feather * u;
    it.c0 = c;
    it.c1 = c & 0x00FFFFFFu;
    shape(it);
}
void FeCanvas::ring(float cx, float cy, float r, float w, uint32_t c) {
    constexpr int N = 48;
    std::vector<float> pts;
    pts.reserve(N * 2);
    for (int i = 0; i < N; i++) {
        float a = i * 6.2831853f / N;
        pts.push_back(cx + std::cos(a) * r);
        pts.push_back(cy + std::sin(a) * r);
    }
    stroke(pts, true, w, c);
}
void FeCanvas::rrect_line(float x0, float y0, float x1, float y1, float r, float w, uint32_t c) {
    r = std::min({r, (x1 - x0) * 0.5f, (y1 - y0) * 0.5f});
    if (r <= 0.5f) {
        box_line(x0, y0, x1, y1, w, c);
        return;
    }
    std::vector<float> pts;
    pts.reserve(56);
    const float cxs[4] = {x1 - r, x0 + r, x0 + r, x1 - r}, cys[4] = {y0 + r, y0 + r, y1 - r, y1 - r};
    for (int corner = 0; corner < 4; corner++)
        for (int k = 0; k <= 6; k++) {
            float a = (corner * 90 + k * 15) * 3.14159265f / 180.0f;
            pts.push_back(cxs[corner] + std::cos(a) * r);
            pts.push_back(cys[corner] - std::sin(a) * r);
        }
    stroke(pts, true, w, c);
}
void FeCanvas::box_line(float x0, float y0, float x1, float y1, float w, uint32_t c) {
    stroke({x0, y0, x1, y0, x1, y1, x0, y1}, true, w, c, 0.8f);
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
float FeCanvas::tracked_text(const std::string& s, float x, float y, float cap, float track, uint32_t c0, uint32_t c1,
                             int align, int font) {
    if (s.empty()) return 0;
    std::vector<float> cw(s.size());
    float total = 0;
    for (size_t i = 0; i < s.size(); i++) {
        cw[i] = s[i] == ' ' ? cap * 0.42f : text_w(std::string(1, s[i]), cap, font);
        total += cw[i] + (i + 1 < s.size() ? track : 0);
    }
    float pen = align < 0 ? x : align > 0 ? x - total : x - total * 0.5f;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != ' ') text(std::string(1, s[i]), pen, y, cap, c0, c1, -1, font);
        pen += cw[i] + track;
    }
    return total;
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
    // Pure #000000 pitch-black canvas on every menu & showroom screen (authentic GT1).
    // Only the Title Screen retains the dark night-city skyline behind the GT emblem.
    rect(0, -OY, W, H + OY, GT_BLACK, GT_BLACK);
    if (img && strcmp(img, "fe_title") == 0) {
        float iw = (H + 2 * OY) * 16.0f / 9.0f, ih = H + 2 * OY;
        if (iw < W) { iw = W; ih = W * 9.0f / 16.0f; }
        image(img, (W - iw) * 0.5f, (H - ih) * 0.5f, (W + iw) * 0.5f, (H + ih) * 0.5f);
        float d = std::max(dim, 0.22f);
        rect(0, -OY, W, H + OY, rgba(0, 0, 0, (int)(d * 255)), rgba(0, 0, 0, (int)(d * 255)));
    }
}

void FeCanvas::header(const std::string& crumb, const std::string& title, const std::string& right) {
    bool is_arc = crumb.rfind("ARCADE", 0) == 0 || title == "ARCADE MODE" || crumb.find("CUSTOM") != std::string::npos;
    if (is_arc) {
        // Authentic GT1 Arcade Mode header: mode-colored top horizontal band + centered upright title + crimson underline
        uint32_t band = rgba(58, 58, 62);
        if (title != "ARCADE MODE") {
            if (crumb.find("CUSTOM") != std::string::npos) band = rgba(176, 108, 0);
            else {
                int m = mem_r8(ARC_MODE);
                band = m == 1 ? rgba(164, 22, 26) : m == 2 ? rgba(192, 118, 0) : rgba(10, 128, 134);
            }
        }
        rect(0, -OY, W, 64 * u, band, band);
        float rw = 0.0f;
        if (!right.empty()) {
            rw = tracked_text(fe_upper(right), X1 - 88 * u, 32 * u, 15 * u, 2.0f * u, WHITE, WHITE, 1, 1);
        }
        if (title != "ARCADE MODE") {
            std::string uc = fe_upper(crumb);
            float ccap = 15 * u, ctrk = 1.8f * u;
            float cavail = (X1 - X0 - 176 * u) - (rw > 0.0f ? rw + 40 * u : 0.0f);
            float cw = text_w(uc, ccap, 1) + (uc.size() > 1 ? (float)(uc.size() - 1) * ctrk : 0.0f);
            if (cw > cavail && cw > 0.0f) {
                float sc = cavail / cw;
                ccap *= sc;
                ctrk *= sc;
            }
            tracked_text(uc, X0 + 88 * u, 32 * u, ccap, ctrk, rgba(235, 240, 242), rgba(235, 240, 242), -1, 1);
        }
        // Title case matching original GT1 ("Arcade Mode", "Difficulty", "Manufacturer", "Car", "Course")
        std::string disp = title;
        bool st = true;
        for (char& ch : disp) {
            if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
                ch = st ? (char)toupper((unsigned char)ch) : (char)tolower((unsigned char)ch);
                st = false;
            } else {
                st = (ch == ' ' || ch == '-' || ch == '/');
            }
        }
        if (title == "2P CARS") disp = "2 Player Battle";
        float cx = (X0 + X1) * 0.5f, ty = 104 * u, tcap = 50 * u;
        float dw = text_w(disp, tcap, 1), davail = X1 - X0 - 176 * u;
        if (dw > davail && dw > 0.0f) tcap *= davail / dw;
        float tw = text(disp, cx, ty, tcap, WHITE, WHITE, 0, 1, 2.5f * u);
        line(cx - tw * 0.5f - 6 * u, ty + 34 * u, cx + tw * 0.5f + 6 * u, ty + 34 * u, 3.6f * u, rgba(220, 20, 20));
        return;
    }
    // Non-Arcade (Options, Replay Theater, Memory Card, Simulation Mode): pure black + silver hairline rule
    float lx = X0 + 88 * u, rw = 0.0f;
    if (!crumb.empty()) tracked_text(fe_upper(crumb), lx, 30 * u, 15 * u, 2.2f * u, GT_AMBER, GT_AMBER, -1, 1);
    if (!right.empty()) rw = tracked_text(fe_upper(right), X1 - 88 * u, 54 * u, 18 * u, 1.8f * u, GT_SILVER, GT_SILVER, 1, 1);
    float tcap = 36 * u, tavail = std::max(200.0f * u, (X1 - 88 * u) - lx - (rw > 0.0f ? rw + 40 * u : 0.0f));
    float tw = text_w(title, tcap, 1);
    if (tw > tavail && tw > 0.0f) tcap *= tavail / tw;
    text(title, lx, 66 * u, tcap, WHITE, WHITE, -1, 1);
    line(lx, 96 * u, X1 - 88 * u, 96 * u, 2.5f * u, GT_RULE);
}

void FeCanvas::button(int which, float cx, float cy, float r) {
    int style = prompt_style();
    uint32_t rim = GT_AMBER, ink = GT_RULE;
    if (which == 5) {   // square (Xbox X)
        disc(cx, cy, r, GT_BLACK, GT_BLACK);
        ring(cx, cy, r, 2.0f * u, GT_SILVER);
        if (style == 1) {
            text("X", cx, cy, r * 0.92f, ink, ink, 0, 1);
        } else {
            float d = r * 0.38f;
            box_line(cx - d, cy - d, cx + d, cy + d, 2.0f * u, ink);
        }
        return;
    }
    if (which == 6) {   // shoulder buttons
        float w = r * 1.9f;
        rrect(cx - w, cy - r * 0.8f, cx + w, cy + r * 0.8f, r * 0.42f, GT_BLACK, GT_BLACK);
        rrect_line(cx - w, cy - r * 0.8f, cx + w, cy + r * 0.8f, r * 0.42f, 1.8f * u, GT_SILVER);
        text(style == 1 ? "LB RB" : "L1 R1", cx, cy, r * 0.62f, ink, ink, 0, 1);
        return;
    }
    if (which >= 2) {   // d-pad: left-right or up-down
        disc(cx, cy, r, GT_BLACK, GT_BLACK);
        ring(cx, cy, r, 1.8f * u, GT_GREY);
        float a = r * 0.40f, b = r * 0.18f;
        if (which == 2) {
            quad(cx - a - b, cy, cx - b, cy - a, cx - b, cy + a, cx - a - b, cy, ink, ink);
            quad(cx + a + b, cy, cx + b, cy + a, cx + b, cy - a, cx + a + b, cy, ink, ink);
        } else if (which == 3) {
            quad(cx, cy - a - b, cx + a, cy - b, cx - a, cy - b, cx, cy - a - b, ink, ink);
            quad(cx, cy + a + b, cx - a, cy + b, cx + a, cy + b, cx, cy + a + b, ink, ink);
        } else {
            text(style == 1 ? "=" : "S", cx, cy, r * 0.86f, ink, ink, 0, 1);
        }
        return;
    }
    // Primary accept (amber outline) and back (silver outline): crisp vector rings, no candy blobs
    disc(cx, cy, r, GT_BLACK, GT_BLACK);
    ring(cx, cy, r, 2.2f * u, which == 0 ? rim : GT_GREY);
    if (style == 1) {
        text(which == 0 ? "A" : "B", cx, cy, r * 0.92f, which == 0 ? GT_AMBER_HI : ink, which == 0 ? GT_AMBER_HI : ink, 0, 1);
    } else {
        if (which == 0) {
            float d = r * 0.38f;
            line(cx - d, cy - d, cx + d, cy + d, r * 0.20f, GT_AMBER_HI);
            line(cx - d, cy + d, cx + d, cy - d, r * 0.20f, GT_AMBER_HI);
        } else {
            ring(cx, cy, r * 0.44f, r * 0.18f, ink);
        }
    }
}

void FeCanvas::footer(const std::vector<std::pair<int, std::string>>& prompts) {
    bool sim = brand && strncmp(brand, "GRAN TURISMO  SIMULATION", 24) == 0;
    if (!sim) line(X0 + 88 * u, 954 * u, X1 - 88 * u, 954 * u, 2.0f * u, GT_RULE);
    float x = X1 - 88 * u, y = 1016 * u, cap = 18 * u, r = 16 * u;
    for (auto it = prompts.rbegin(); it != prompts.rend(); ++it) {
        std::string lab = fe_upper(it->second);
        float w = text_w(lab, cap, 1);
        text(lab, x, y, cap, GT_SILVER, GT_SILVER, 1, 1);
        float hw = it->first == 6 ? r * 1.9f : r;
        x -= w + 10 * u + hw;
        button(it->first, x, y, r);
        x -= hw + 32 * u;
    }
    if (!sim && brand && *brand) {
        tracked_text(brand, X0 + 88 * u, 1016 * u, 16 * u, 2.2f * u, GT_GREY, GT_GREY, -1, 1);
    }
}

void FeCanvas::card(float x0, float y0, float x1, float y1, bool sel, bool locked, uint32_t accent) {
    // Upright GT1 rectangular vector row: pure black unselected, warm maroon-amber selected, crisp square badge
    float h = y1 - y0;
    if (sel) {
        rect(x0, y0, x1, y1, rgba(74, 20, 12, 244), rgba(52, 14, 8, 244));
        box_line(x0, y0, x1, y1, 2.2f * u, GT_AMBER_HI);
    } else {
        rect(x0, y0, x1, y1, rgba(6, 6, 6, 238), rgba(0, 0, 0, 245));
        box_line(x0, y0, x1, y1, 1.4f * u, locked ? rgba(48, 48, 48) : rgba(86, 86, 86));
    }
    if (accent != 0) {
        float sq = std::min(26 * u, h * 0.46f);
        float sx = x0 + 18 * u, sy = (y0 + y1 - sq) * 0.5f;
        rect(sx, sy, sx + sq, sy + sq, accent, accent);
        box_line(sx, sy, sx + sq, sy + sq, 1.5f * u, sel ? WHITE : GT_BLACK);
    }
}

void FeCanvas::meter(float x0, float y0, float x1, float y1, float v, int steps, uint32_t on) {
    // Upright GT1 rectangular segmented bar meter (car_select_original.jpg)
    float gap = 4 * u, w = (x1 - x0 - gap * (steps - 1)) / steps;
    for (int i = 0; i < steps; i++) {
        float a = x0 + i * (w + gap);
        float fill = std::clamp(v * steps - i, 0.0f, 1.0f);
        rect(a, y0, a + w, y1, rgba(38, 38, 38), rgba(30, 30, 30));
        if (fill > 0) rect(a, y0, a + w * fill, y1, on, on);
        box_line(a, y0, a + w, y1, 1.0f * u, rgba(16, 16, 16));
    }
}

void FeCanvas::arrows(float cx, float cy, float half_w, float size, bool on) {
    // Authentic GT1 orange vector carousel triangles
    uint32_t c = on ? rgba(232, 108, 12) : rgba(78, 78, 78);
    float wob = on ? std::sin((float)t * 0.12f) * 3 * u : 0;
    float lx = cx - half_w - wob, rx = cx + half_w + wob;
    quad(lx - size * 0.85f, cy, lx, cy - size, lx, cy + size, lx - size * 0.85f, cy, c, c, 0.9f * u);
    quad(rx + size * 0.85f, cy, rx, cy + size, rx, cy - size, rx + size * 0.85f, cy, c, c, 0.9f * u);
}

void FeCanvas::logo(const char* key, float cx, float cy, float size, uint32_t tint) {
    if (!key) return;
    float h = size * 0.5f;
    image(std::string("logo_") + key, cx - h, cy - h, cx + h, cy + h, tint);
}

void FeCanvas::stat(float x0, float x1, float y, const std::string& label, const std::string& value, float cap) {
    float lw = text(label, x0, y, cap * 0.78f, GT_SILVER, GT_SILVER, -1, 1);
    float avail = std::max(48.0f * u, (x1 - x0) - lw - 24.0f * u);
    float vcap = cap, vw = text_w(value, vcap, 1);
    if (vw > avail && vw > 0.0f) vcap *= avail / vw;
    text(value, x1, y, vcap, WHITE, WHITE, 1, 1);
    line(x0, y + cap * 1.02f, x1, y + cap * 1.02f, 1.2f * u, rgba(64, 64, 64));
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
    c.header("GRAN TURISMO", "ARCADE MODE");
    std::vector<MenuItem> items = menu_items(MENU_ARCADE, 8, 4);
    int cur = mem_r8(MENU_ARCADE + 1);
    // Authentic GT1 square item colours (arcade_menu_original.jpg)
    auto accent = [&](size_t i) {
        static const struct { const char* key; uint32_t col; } kA[] = {
            {"Single Race", rgba(10, 134, 140)}, {"Time Trial", rgba(196, 26, 28)}, {"Custom Race", GT_AMBER},
            {"2 Player Battle", rgba(244, 152, 0)}, {"Bonus Items", rgba(92, 92, 174)}, {"Load Game", rgba(118, 118, 124)},
            {"Save Game", rgba(62, 62, 68)},
        };
        for (auto& k : kA)
            if (i < items.size() && items[i].label == k.key) return k.col;
        return GT_SILVER;
    };
    float u = c.u, x0 = c.X0 + 112 * u, x1 = x0 + 700 * u, rh = 80 * u, gap = 16 * u;
    float y = 216 * u;
    for (size_t i = 0; i < items.size(); i++) {
        bool sel = (int)i == cur;
        float y0 = y, y1 = y + rh;
        c.card(x0, y0, x1, y1, sel, items[i].locked, accent(i));
        uint32_t tc = sel ? GT_AMBER_HI : items[i].locked ? rgba(92, 92, 92) : WHITE;
        c.text(items[i].label, x0 + 72 * u, (y0 + y1) * 0.5f, 34 * u, tc, tc, -1, 1);
        y += rh + gap;
    }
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
        std::string desc_s = desc;
        if (g_cfg.unlock_all_tracks) {
            size_t w = desc_s.find(" Win at every difficulty");
            if (w != std::string::npos) desc_s.erase(w);
        }
        float px1 = c.X1 - 112 * u, px0 = px1 - 800 * u, py0 = 216 * u;
        std::vector<std::string> lines = wrap(desc_s, 22 * u, px1 - px0 - 76 * u);
        float ph = std::max(280 * u, 138 * u + (float)lines.size() * 40 * u + 24 * u);
        c.rect(px0, py0, px1, py0 + ph, GT_BLACK, GT_BLACK);
        c.box_line(px0, py0, px1, py0 + ph, 1.8f * u, GT_AMBER);
        uint32_t ac = accent((size_t)cur);
        c.rect(px0 + 18 * u, py0 + 22 * u, px0 + 42 * u, py0 + 46 * u, ac, ac);
        c.box_line(px0 + 18 * u, py0 + 22 * u, px0 + 42 * u, py0 + 46 * u, 1.4f * u, WHITE);
        c.tracked_text(title ? title : upper(items[(size_t)cur].label), px0 + 58 * u, py0 + 34 * u, 24 * u, 1.8f * u, WHITE, WHITE, -1, 1);
        c.line(px0 + 18 * u, py0 + 68 * u, px1 - 18 * u, py0 + 68 * u, 1.5f * u, GT_AMBER_DIM);
        float ty = py0 + 112 * u;
        for (const std::string& l : lines) {
            c.text(l, px0 + 36 * u, ty, 22 * u, GT_RULE, GT_RULE, -1, 1);
            ty += 40 * u;
        }
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// ---- difficulty -------------------------------------------------------------------

void difficulty(FeCanvas& c) {
    c.backdrop("fe_menu");
    c.header(crumb(), "DIFFICULTY");
    int cur = mem_r8(MENU_DIFF + 1);
    static const struct { const char* name; uint32_t col; const char* desc; int dots; } kD[3] = {
        {"EASY", rgba(28, 108, 226), "Rivals give you room to learn the courses.", 1},
        {"NORMAL", GT_AMBER_HI, "The standard field: quick, but beatable.", 2},
        {"DIFFICULT", rgba(218, 24, 24), "The fastest rivals, and the best rewards.", 3},
    };
    float u = c.u, cx = (c.X0 + c.X1) * 0.5f, x0 = cx - 460 * u, x1 = cx + 460 * u, rh = 148 * u, gap = 24 * u, y = 256 * u;
    for (int i = 0; i < 3; i++) {
        bool sel = i == cur;
        c.card(x0, y, x1, y + rh, sel, false, kD[i].col);
        uint32_t tc = sel ? GT_AMBER_HI : WHITE, dc = sel ? GT_RULE : GT_SILVER;
        c.text(kD[i].name, x0 + 68 * u, y + 50 * u, 40 * u, tc, tc, -1, 1);
        c.text(kD[i].desc, x0 + 68 * u, y + 104 * u, 21 * u, dc, dc, -1, 1);
        for (int k = 0; k < 3; k++) {
            float bx = x1 - 64 * u - (2 - k) * 32 * u;
            uint32_t col = k < kD[i].dots ? kD[i].col : rgba(48, 48, 48);
            c.rect(bx, y + 36 * u, bx + 22 * u, y + 60 * u, col, col);
            c.box_line(bx, y + 36 * u, bx + 22 * u, y + 60 * u, 1.2f * u, rgba(16, 16, 16));
        }
        y += rh + gap;
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// ---- manufacturer -----------------------------------------------------------------

void maker_screen(FeCanvas& c) {
    c.backdrop("fe_garage");
    c.header(crumb(), "MANUFACTURER", std::string(diff_name()));
    int n = std::clamp((int)mem_r8(MENU_MAKER), 1, 10), cur = mem_r8(MENU_MAKER + 1);
    float u = c.u, x0 = c.X0 + 96 * u, x1 = x0 + 620 * u;
    float rh = n > 7 ? 62 * u : 76 * u, gap = n > 7 ? 10 * u : 14 * u, y = 200 * u;
    for (int i = 0; i < n; i++) {
        bool sel = i == cur;
        c.card(x0, y, x1, y + rh, sel, false, 0);
        uint32_t tc = sel ? GT_AMBER_HI : WHITE;
        float lx = x0 + 46 * u, ly = y + rh * 0.5f;
        c.logo(fe_maker_logo(kMakers[i].name), lx, ly, rh * 0.72f);
        c.text(kMakers[i].name, x0 + 96 * u, ly, rh * 0.42f, tc, tc, -1, 1);
        c.text(kMakers[i].country, x1 - 24 * u, ly, 16 * u, sel ? GT_RULE : GT_GREY, sel ? GT_RULE : GT_GREY, 1, 1);
        y += rh + gap;
    }
    if (cur >= 0 && cur < 10) {
        float px1 = c.X1 - 96 * u, px0 = px1 - 980 * u, py0 = 200 * u;
        int cars = kCarCount[cur];
        float ph = 148 * u + cars * 124 * u;
        c.rect(px0, py0, px1, py0 + ph, GT_BLACK, GT_BLACK);
        c.box_line(px0, py0, px1, py0 + ph, 1.8f * u, GT_AMBER);
        c.logo(fe_maker_logo(kMakers[cur].name), px0 + 72 * u, py0 + 66 * u, 92 * u);
        c.text(kMakers[cur].name, px0 + 140 * u, py0 + 52 * u, 36 * u, WHITE, WHITE, -1, 1);
        c.tracked_text(fe_upper(kMakers[cur].country), px0 + 142 * u, py0 + 92 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
        c.line(px0 + 24 * u, py0 + 124 * u, px1 - 24 * u, py0 + 124 * u, 1.5f * u, GT_RULE);
        float ry = py0 + 170 * u;
        for (int k = 0; k < cars; k++) {
            ArcRec r = arc_rec(cur, k);
            // GT1 royal-blue drivetrain badge + Class + HP
            float dbw = 82 * u, dbx = px1 - 36 * u - 148 * u - dbw;
            float ncap = 28 * u, navail = std::max(120.0f * u, dbx - (px0 + 36 * u) - 24 * u);
            float nw = c.text_w(kCars[cur][k].name, ncap, 1);
            if (nw > navail && nw > 0.0f) ncap *= navail / nw;
            c.text(kCars[cur][k].name, px0 + 36 * u, ry, ncap, WHITE, WHITE, -1, 1);
            c.rect(dbx, ry - 16 * u, dbx + dbw, ry + 16 * u, rgba(16, 108, 220), rgba(16, 108, 220));
            c.text(kCars[cur][k].drive, dbx + dbw * 0.5f, ry, 20 * u, GT_BLACK, GT_BLACK, 0, 1);
            char b[32];
            snprintf(b, sizeof b, "%dHP", hp_of(r.ps));
            c.text(b, px1 - 36 * u, ry, 26 * u, WHITE, WHITE, 1, 1);
            snprintf(b, sizeof b, "Class %c", kCars[cur][k].cls);
            c.text(b, px0 + 36 * u, ry + 42 * u, 18 * u, GT_SILVER, GT_SILVER, -1, 1);
            c.meter(px0 + 160 * u, ry + 32 * u, px0 + 480 * u, ry + 50 * u, (r.top + r.accel + r.handling) / 15.0f, 5, rgba(224, 18, 22));
            if (k + 1 < cars) c.line(px0 + 36 * u, ry + 78 * u, px1 - 36 * u, ry + 78 * u, 1.0f * u, rgba(58, 58, 58));
            ry += 124 * u;
        }
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// ---- car (car_select_original.jpg) ------------------------------------------------

void car_screen(FeCanvas& c) {
    c.backdrop("fe_garage");
    int maker = std::clamp((int)mem_r8(ARC_MAKER), 0, 9);
    int n = std::clamp((int)mem_r8(MENU_CAR), 1, 4), car = std::clamp((int)mem_r8(MENU_CAR + 1), 0, 3);
    int step = (int8_t)mem_r8(CAR_STEP);
    const ArcCar& ac = kCars[maker][car];
    ArcRec r = arc_rec(maker, car);
    float u = c.u, cx = (c.X0 + c.X1) * 0.5f;
    c.header(crumb(kMakers[maker].name), "CAR", std::string(diff_name()));

    // Centered GT1 manufacturer plate + large upright model title + orange carousel arrows
    const char* mname = badge(maker, car);
    float mw = c.tracked_text(mname, 0, -200 * u, 26 * u, 2.2f * u, 0, 0, -1, 1);
    float plate_w = mw + 116 * u, px0 = cx - plate_w * 0.5f, py0 = 162 * u, py1 = 216 * u;
    c.rect(px0, py0, px0 + plate_w, py1, rgba(10, 20, 118), rgba(10, 20, 118));
    c.box_line(px0, py0, px0 + plate_w, py1, 1.5f * u, rgba(46, 68, 196));
    c.rect(px0 + 4 * u, py0 + 4 * u, px0 + 68 * u, py1 - 4 * u, GT_BLACK, GT_BLACK);
    c.logo(fe_maker_logo(mname), px0 + 36 * u, (py0 + py1) * 0.5f, 44 * u);
    c.tracked_text(mname, px0 + 84 * u, (py0 + py1) * 0.5f, 26 * u, 2.2f * u, WHITE, WHITE, -1, 1);

    float name_y = 266 * u, ncap = 52 * u, ntrk = 2.4f * u;
    std::string unm = fe_upper(ac.name);
    float max_nw = c.X1 - c.X0 - 340 * u;
    float est_nw = c.text_w(unm, ncap, 1) + (unm.size() > 1 ? (float)(unm.size() - 1) * ntrk : 0.0f);
    if (est_nw > max_nw && est_nw > 0.0f) {
        float sc = max_nw / est_nw;
        ncap *= sc;
        ntrk *= sc;
    }
    float nw = c.tracked_text(unm, cx, name_y, ncap, ntrk, WHITE, WHITE, 0, 1);
    if (step == 1) c.arrows(cx, name_y, std::max(nw * 0.5f + 80 * u, 480 * u), 24 * u, n > 1);

    // Rotating 3D car on pure #000000 pitch-black turntable studio
    float k = 4.2f, sw = 280, sh = 118;
    float dw = sw * k * u, dh = sh * k * u;
    float dy0 = 312 * u;
    c.game(20, 104, 20 + sw, 104 + sh, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();

    // Bottom GT1 spec dashboard (car_select_original.jpg) or Driving Style / Transmission modal
    char b[64];
    int col = mem_r8(CAR_COLOUR), cols = std::max(1, (int)mem_r8(CAR_COLOURS));
    if (step == 2 || step == 24) {
        bool style = step == 2;
        int sel = (int)mem_r32((style ? MENU_STYLE : MENU_TRANS) + 12) & 1;
        const char* title = style ? "DRIVING STYLE" : "TRANSMISSION";
        const char* opt[2] = {style ? "STANDARD" : "AUTOMATIC", style ? "DRIFT" : "MANUAL"};
        const char* desc[2] = {style ? "Grip driving: the car holds its line." : "The car shifts for you.",
                               style ? "A looser rear for sliding through the corners." : "You shift up and down yourself."};
        float bw = 880 * u, bx0 = cx - bw * 0.5f, by0 = 736 * u, bh = 188 * u;
        c.rect(bx0, by0, bx0 + bw, by0 + bh, rgba(0, 0, 0, 250), rgba(0, 0, 0, 250));
        c.box_line(bx0, by0, bx0 + bw, by0 + bh, 2.2f * u, GT_AMBER);
        c.tracked_text(title, bx0 + 36 * u, by0 + 36 * u, 20 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
        c.text(desc[sel], bx0 + bw - 36 * u, by0 + 36 * u, 19 * u, GT_RULE, GT_RULE, 1, 1);
        c.line(bx0 + 28 * u, by0 + 64 * u, bx0 + bw - 28 * u, by0 + 64 * u, 1.4f * u, GT_AMBER_DIM);
        for (int i = 0; i < 2; i++) {
            float ox0 = bx0 + 36 * u + i * (bw - 72 * u) * 0.5f, ox1 = ox0 + (bw - 72 * u) * 0.5f - 20 * u;
            bool s = i == sel;
            c.card(ox0, by0 + 86 * u, ox1, by0 + 162 * u, s, false, s ? GT_AMBER_HI : GT_GREY);
            uint32_t tc = s ? GT_AMBER_HI : WHITE;
            c.text(opt[i], ox0 + 64 * u, by0 + 124 * u, 28 * u, tc, tc, -1, 1);
        }
        c.footer({{2, "Choose"}, {0, "Select"}, {1, "Back"}});
    } else {
        float lx = c.X0 + 180 * u;
        uint32_t oc = cols > 1 ? rgba(232, 108, 12) : rgba(78, 78, 78);
        float tcx = lx + 34 * u, cy_col = 776 * u;
        c.quad(tcx, cy_col - 40 * u, tcx + 18 * u, cy_col - 22 * u, tcx - 18 * u, cy_col - 22 * u, tcx, cy_col - 40 * u, oc, oc);
        c.quad(tcx, cy_col + 40 * u, tcx - 18 * u, cy_col + 22 * u, tcx + 18 * u, cy_col + 22 * u, tcx, cy_col + 40 * u, oc, oc);
        snprintf(b, sizeof b, "Change Color  (%d/%d)", col + 1, cols);
        c.text(b, lx, cy_col, 22 * u, GT_SILVER, GT_SILVER, -1, 1);

        float sy = 880 * u;
        c.text("Class", lx, sy + 6 * u, 34 * u, GT_GREY, GT_GREY, -1, 1);
        char cls_s[2] = {ac.cls, 0};
        c.text(cls_s, lx + 124 * u, sy - 4 * u, 68 * u, WHITE, WHITE, -1, 1);

        float dx0 = lx + 206 * u, dx1 = dx0 + 152 * u;
        c.rect(dx0, sy - 24 * u, dx1, sy + 24 * u, rgba(16, 108, 220), rgba(16, 108, 220));
        c.tracked_text(ac.drive, (dx0 + dx1) * 0.5f, sy, 32 * u, 1.5f * u, GT_BLACK, GT_BLACK, 0, 1);

        snprintf(b, sizeof b, "%dHP", hp_of(r.ps));
        c.text(b, dx1 + 22 * u, sy, 46 * u, WHITE, WHITE, -1, 1);
        int ps_i = 0, kg_i = 0;
        if (custom_race_car_info(ac.id, ps_i, kg_i) && kg_i > 0) {
            snprintf(b, sizeof b, "%d kg", kg_i);
            c.text(b, dx1 + 24 * u, sy + 36 * u, 17 * u, GT_GREY, GT_GREY, -1, 1);
        }

        const char* kM[3] = {"Max  Speed", "Acceleration", "Handling"};
        int mv[3] = {r.top, r.accel, r.handling};
        float mx1 = c.X1 - 180 * u, mx0 = mx1 - 210 * u, ml0 = mx0 - 270 * u;
        for (int i = 0; i < 3; i++) {
            float my = 808 * u + i * 38 * u;
            c.text(kM[i], ml0, my, 24 * u, GT_GREY, GT_GREY, -1, 1);
            c.meter(mx0, my - 13 * u, mx1, my + 13 * u, mv[i] / 5.0f, 5, rgba(224, 18, 22));
        }
        c.footer({{2, "Car"}, {3, "Color"}, {0, "Select"}, {1, "Back"}});
    }
}

// ---- course (course_select_original.jpg) ------------------------------------------

void course_screen(FeCanvas& c) {
    c.backdrop("fe_course");
    float u = c.u, cx = (c.X0 + c.X1) * 0.5f;
    int maker = std::clamp((int)mem_r8(ARC_MAKER), 0, 9), car = std::clamp((int)mem_r8(ARC_CAR), 0, 3);
    c.header(crumb(kCars[maker][car].name), "COURSE", std::string(diff_name()));
    int n = std::clamp((int)mem_r8(MENU_COURSE), 1, 16), cur = mem_r8(MENU_COURSE + 1);
    std::vector<MenuItem> items = menu_items(MENU_COURSE, 12, 8);
    bool locked = cur >= 0 && cur < (int)items.size() && items[(size_t)cur].locked;

    std::string name, len, rec[2][2];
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
        if (rec[r][0].empty()) return std::string("No Records");
        if (rec[r][0] == "No Records") return std::string("No Records");
        return rec[r][0] + (rec[r][1].empty() ? "" : "   " + rec[r][1]);
    };
    static int last_cur = -1;
    static uint64_t changed_at = 0;
    if (cur != last_cur) { last_cur = cur; changed_at = c.t; }
    static std::string known_name[16], known_len[16];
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

    // Authentic GT1 title strip: hollow silver square [1] + upright course name + mileage underneath + orange arrows
    float cy = 224 * u;
    char num[8];
    snprintf(num, sizeof num, "%d", cur + 1);
    float nw = c.text_w(name, 52 * u, 1);
    float box_s = 58 * u, total_w = box_s + 18 * u + nw;
    float bx0 = cx - total_w * 0.5f;
    c.box_line(bx0, cy - box_s * 0.5f, bx0 + box_s, cy + box_s * 0.5f, 2.2f * u, GT_SILVER);
    c.text(num, bx0 + box_s * 0.5f, cy, 40 * u, WHITE, WHITE, 0, 1);
    c.text(name, bx0 + box_s + 18 * u, cy, 52 * u, WHITE, WHITE, -1, 1);
    if (!len.empty()) c.text(len, cx, cy + 56 * u, 36 * u, WHITE, WHITE, 0, 1);
    c.arrows(cx, cy + 16 * u, std::max(total_w * 0.5f + 120 * u, 580 * u), 26 * u, n > 1);

    // Left: yellow-gold vector course outline on pure black; Right: course preview video in crisp frame
    float top = 334 * u, vh = 376 * u;
    float mx0 = cx - 720 * u, mx1 = cx - 60 * u;
    float vx0 = cx - 20 * u, vx1 = vx0 + vh * 2.0f;
    if (!fe_course_map(c, arcade_course_file(cur), mx0, top, mx1, top + vh, locked)) {
        float bh = vh - 40 * u, bw = bh * 110.0f / 70.0f;
        if (bw > mx1 - mx0 - 40 * u) { bw = mx1 - mx0 - 40 * u; bh = bw * 70.0f / 110.0f; }
        float bx = (mx0 + mx1 - bw) * 0.5f, by = top + (vh - bh) * 0.5f;
        c.sprite(20, 78, 130, 148, bx, by, bx + bw, by + bh);
    }
    c.layer();
    c.box_line(vx0 - 2 * u, top - 2 * u, vx1 + 2 * u, top + vh + 2 * u, 1.8f * u, GT_AMBER_DIM);
    c.sprite(144, 86, 306, 170, vx0, top, vx1, top + vh, 7);
    c.video(arcade_course_file(cur), vx0, top, vx1, top + vh);
    c.layer();
    if (locked) {
        c.rect(vx0, top, vx1, top + vh, rgba(0, 0, 0, 200), rgba(0, 0, 0, 200));
        c.box_line(vx0, top, vx1, top + vh, 2.0f * u, GT_SILVER);
        c.tracked_text("LOCKED", (vx0 + vx1) * 0.5f, top + vh * 0.5f - 18 * u, 36 * u, 3.0f * u, WHITE, WHITE, 0, 1);
        c.text("Clear the course four places before at every difficulty", (vx0 + vx1) * 0.5f, top + vh * 0.5f + 30 * u, 19 * u,
               GT_SILVER, GT_SILVER, 0, 1);
    }

    // Authentic GT1 record lines: periwinkle-lavender labels + warm orange-amber times (course_select_original.jpg)
    uint32_t kLav = rgba(154, 142, 224), kRec = rgba(228, 108, 16);
    float rx0 = cx - 640 * u, rx_val = rx0 + 430 * u;
    c.tracked_text("TOTAL  RECORD", rx0, 768 * u, 28 * u, 1.6f * u, kLav, kLav, -1, 1);
    c.text(rec_text(0), rx_val, 768 * u, 28 * u, kRec, kRec, -1, 1);
    c.tracked_text("FASTEST  LAP", rx0, 826 * u, 28 * u, 1.6f * u, kLav, kLav, -1, 1);
    c.text(rec_text(1), rx_val, 826 * u, 28 * u, kRec, kRec, -1, 1);

    // Upright rectangular course number tabs along the bottom
    float sy = 890 * u, tw = 46 * u, tg = 8 * u, sx = cx - (n * tw + (n - 1) * tg) * 0.5f;
    for (int i = 0; i < n; i++) {
        bool s = i == cur, lk = i < (int)items.size() && items[(size_t)i].locked;
        float x = sx + i * (tw + tg);
        c.rect(x, sy, x + tw, sy + 34 * u, s ? rgba(74, 20, 12) : GT_BLACK, s ? rgba(74, 20, 12) : GT_BLACK);
        c.box_line(x, sy, x + tw, sy + 34 * u, s ? 2.0f * u : 1.2f * u, s ? GT_AMBER_HI : lk ? rgba(48, 48, 48) : rgba(96, 96, 96));
        snprintf(num, sizeof num, "%d", i + 1);
        uint32_t tc = s ? GT_AMBER_HI : lk ? rgba(78, 78, 78) : GT_SILVER;
        c.text(num, x + tw * 0.5f, sy + 17 * u, 17 * u, tc, tc, 0, 1);
    }
    c.footer({{2, "Course"}, {0, "Race"}, {1, "Back"}});
}

}  // namespace

// ---- loading screen ------------------------------------------------------------------

void fe_loading_screen(FeCanvas& c, const std::string& kicker, const std::string& title, const std::string& sub) {
    static uint64_t t0 = 0, last = 0;
    if (c.t - last > 30 || c.t < last) t0 = c.t;
    last = c.t;
    float u = c.u;
    double t = (double)(c.t - t0) / 60.0;
    float fade = (float)std::min(1.0, t / 0.35);
    int fa = (int)(255 * fade);

    // Pure #000000 black GT1 telemetry loading canvas + top/bottom silver rules
    c.rect(0, -c.OY, c.W, c.H + c.OY, GT_BLACK, GT_BLACK);
    c.line(c.X0 + 88 * u, 96 * u, c.X1 - 88 * u, 96 * u, 2.2f * u, rgba(216, 216, 216, fa));
    c.line(c.X0 + 88 * u, 954 * u, c.X1 - 88 * u, 954 * u, 2.2f * u, rgba(216, 216, 216, fa));
    c.tracked_text("GRAN TURISMO", c.X0 + 88 * u, 54 * u, 18 * u, 2.5f * u, rgba(224, 146, 0, fa), rgba(224, 146, 0, fa), -1, 1);

    // Left block: amber L-bracket framing the upright event title & subtitle
    float x = c.X0 + 116 * u, y = c.H - 320 * u;
    c.stroke({x - 28 * u, y - 36 * u, x - 28 * u, y + 122 * u, x + 520 * u, y + 122 * u}, false, 2.2f * u, rgba(224, 146, 0, fa));
    c.tracked_text(fe_upper(kicker), x, y - 16 * u, 18 * u, 2.2f * u, rgba(224, 146, 0, fa), rgba(224, 146, 0, fa), -1, 1);
    c.text(fe_upper(title), x, y + 40 * u, 52 * u, rgba(255, 255, 255, fa), rgba(255, 255, 255, fa), -1, 1);
    if (!sub.empty()) c.text(sub, x, y + 92 * u, 24 * u, rgba(186, 186, 186, fa), rgba(186, 186, 186, fa), -1, 1);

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
        c.box_line(c.X0 + 88 * u, 998 * u, c.X0 + 150 * u, 1030 * u, 1.4f * u, rgba(224, 146, 0, ta));
        c.text("TIP", c.X0 + 119 * u, 1014 * u, 15 * u, rgba(224, 146, 0, ta), rgba(224, 146, 0, ta), 0, 1);
        c.text(kTips[k % NT], c.X0 + 172 * u, 1014 * u, 20 * u, rgba(186, 186, 186, ta), rgba(186, 186, 186, ta), -1, 1);
    }

    // Precision GT1 analog vector tachometer, bottom right
    float dcx = c.X1 - 240 * u, dcy = c.H - 290 * u, R = 132 * u;
    const double cycle = 1.15;
    double g = t / cycle;
    int gear = 1 + (int)g % 6;
    double ph = g - std::floor(g);
    double rev = ph < 0.82 ? 0.42 + 0.58 * (1 - std::pow(1 - ph / 0.82, 1.7)) : 1.0 - (ph - 0.82) / 0.18 * 0.58;
    if (gear == 1 && ph < 0.82) rev = 0.12 + 0.88 * (1 - std::pow(1 - ph / 0.82, 1.7));
    const float a0 = 2.3562f, a1 = 7.0686f;
    c.ring(dcx, dcy, R + 10 * u, 2.0f * u, rgba(224, 146, 0, fa));
    for (int i = 0; i <= 45; i++) {
        float f = i / 45.0f, a = a0 + (a1 - a0) * f;
        bool major = i % 5 == 0, red = i >= 35;
        float r0 = R - (major ? 22 : 11) * u, r1 = R - 2 * u;
        uint32_t col = red ? rgba(220, 24, 24, fa) : f <= rev ? rgba(255, 255, 255, fa) : rgba(112, 112, 112, fa);
        c.line(dcx + std::cos(a) * r0, dcy + std::sin(a) * r0, dcx + std::cos(a) * r1, dcy + std::sin(a) * r1,
               (major ? 3.2f : 1.6f) * u, col);
        if (major) {
            char nb[4];
            snprintf(nb, sizeof nb, "%d", i / 5);
            float nr = R - 38 * u;
            c.text(nb, dcx + std::cos(a) * nr, dcy + std::sin(a) * nr, 16 * u,
                   red ? rgba(220, 24, 24, fa) : rgba(216, 216, 216, fa),
                   red ? rgba(220, 24, 24, fa) : rgba(216, 216, 216, fa), 0, 1);
        }
    }
    float na = a0 + (a1 - a0) * (float)rev;
    c.line(dcx - std::cos(na) * 18 * u, dcy - std::sin(na) * 18 * u, dcx + std::cos(na) * (R - 8 * u),
           dcy + std::sin(na) * (R - 8 * u), 4.0f * u, rgba(228, 28, 24, fa));
    c.disc(dcx, dcy, 11 * u, rgba(20, 20, 20, fa), rgba(20, 20, 20, fa));
    c.ring(dcx, dcy, 11 * u, 2.0f * u, rgba(186, 186, 186, fa));

    // Amber-bordered digital gear readout box
    c.box_line(dcx - 24 * u, dcy + 42 * u, dcx + 24 * u, dcy + 90 * u, 1.8f * u, rgba(224, 146, 0, fa));
    char gb[4];
    snprintf(gb, sizeof gb, "%d", gear);
    c.text(gb, dcx, dcy + 66 * u, 32 * u, rgba(255, 186, 32, fa), rgba(255, 186, 32, fa), 0, 1);

    // Upright tracked "NOW LOADING" indicator at bottom-right
    int dots = (int)(t * 2.5) % 4;
    std::string ld = "NOW LOADING";
    float lx = c.X1 - 138 * u;
    c.tracked_text(ld, lx, 1014 * u, 20 * u, 2.2f * u, rgba(255, 255, 255, fa), rgba(255, 255, 255, fa), 1, 1);
    for (int i = 0; i < 3; i++) {
        uint32_t dc = i < dots ? rgba(224, 146, 0, fa) : rgba(80, 80, 80, fa);
        c.rect(lx + 10 * u + i * 14 * u, 1010 * u, lx + 18 * u + i * 14 * u, 1018 * u, dc, dc);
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

// Authentic GT1 title-screen chequered flag badge (title_original.jpg: 3 x 5 slanted parallelogram with black outline)
void chequer(FeCanvas& c, float x, float y, float h, uint32_t a) {
    float s = h / 3.0f, lean = s * 0.24f, total_lean = h * 0.24f;
    c.slant(x - 2 * c.u, y - 2 * c.u, x + 5 * s + 2 * c.u, y + h + 2 * c.u, total_lean, rgba(0, 0, 0, a), rgba(0, 0, 0, a));
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 5; k++) {
            bool dark = (r + k) & 1;
            uint32_t col = dark ? rgba(12, 12, 14, a) : rgba(248, 248, 250, a);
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

void news_tabs(FeCanvas& c, int n, int cur, float pr, float y, float s) {
    if (n < 2) return;
    bool xb = prompt_style() == 1;
    auto pill = [&](const char* t, float x1) {
        float w = c.text_w(t, 13 * s, 1) + 16 * s;
        c.box_line(x1 - w, y - 11 * s, x1, y + 11 * s, 1.3f * s, GT_GREY);
        c.text(t, x1 - w * 0.5f, y, 13 * s, GT_SILVER, GT_SILVER, 0, 1);
        return w;
    };
    float x = pr - pill(xb ? "RB" : "R1", pr) - 14 * s;
    for (int k = n - 1; k >= 0; k--) {
        bool on = k == cur;
        c.rect(x - 10 * s, y - 4 * s, x - 2 * s, y + 4 * s, on ? GT_AMBER_HI : rgba(70, 70, 70), on ? GT_AMBER_HI : rgba(70, 70, 70));
        x -= 15 * s;
    }
    pill(xb ? "LB" : "L1", x + 4 * s);
}

// Kind, PINNED / NEW and date on one row from (px, ty); returns where it ends.
float news_chips(FeCanvas& c, const NewsItem& it, float px, float ty, float s, int fa) {
    const char* kind = it.announcement ? "ANNOUNCEMENT" : "NEWS";
    float kcap = 14 * s, kw = c.text_w(kind, kcap, 1) + 20 * s;
    uint32_t kc = it.announcement ? rgba(224, 146, 0, fa) : rgba(80, 80, 80, fa);
    c.rect(px, ty - 12 * s, px + kw, ty + 12 * s, kc, kc);
    float cx = px + kw + 12 * s;
    if (it.pinned) {
        float pw = c.text_w("PINNED", kcap, 1) + 20 * s;
        c.box_line(cx, ty - 12 * s, cx + pw, ty + 12 * s, 1.3f * s, rgba(186, 186, 186, fa));
        c.layer();
        c.text("PINNED", cx + pw * 0.5f, ty, kcap, rgba(216, 216, 216, fa), rgba(216, 216, 216, fa), 0, 1);
        cx += pw + 14 * s;
    } else {
        c.layer();
        if (news_is_recent(it.date))
            cx += c.text("NEW", cx, ty, kcap + 2 * s, rgba(255, 186, 32, fa), rgba(255, 186, 32, fa), -1, 1) + 14 * s;
    }
    uint32_t kt = it.announcement ? rgba(0, 0, 0, fa) : rgba(255, 255, 255, fa);
    c.text(kind, px + kw * 0.5f, ty, kcap, kt, kt, 0, 1);
    return cx + c.text(news_date_text(it.date), cx, ty, 16 * s, rgba(160, 160, 160, fa), rgba(160, 160, 160, fa), -1, 1);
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

    float px = x0 + 22 * u, pr = x1 - 22 * u, tw = pr - px;
    float hy = y0 + 30 * u;
    float bh = news_picture(c, it.image, px, 0, tw, 102 * u, 0, false);
    float ty = bh > 0 ? hy + 36 * u + bh + 30 * u : hy + 52 * u;
    float y1 = ty + (bh > 0 ? 182 : 208) * u;

    // Pure black GT1 amber-wireframe news tile
    c.rect(x0, y0, x1, y1, rgba(0, 0, 0, 242), rgba(0, 0, 0, 246));
    c.box_line(x0, y0, x1, y1, focus ? 2.4f * u : 1.6f * u, focus ? GT_AMBER_HI : GT_AMBER);
    c.tracked_text("NEWS", px, hy, 15 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    news_tabs(c, n, cur, pr, hy, 0.94f * u);
    c.line(px, hy + 22 * u, pr, hy + 22 * u, 1.5f * u, rgba(90, 90, 90));
    if (n > 1 && !focus) {
        float k = (float)std::clamp(ph / 8.0, 0.0, 1.0);
        if (k > 0) c.rect(px, hy + 20.5f * u, px + tw * k, hy + 23.5f * u, GT_AMBER, GT_AMBER_HI);
    }
    if (bh > 0 && fa > 24) {
        c.layer();
        news_picture(c, it.image, px, hy + 36 * u, tw, 102 * u, news_pic_tint(fa));
    }

    news_chips(c, it, px, ty, 0.90f * u, fa);
    float hcap = 24 * u, hline = 33 * u;
    std::vector<std::string> head = wrap_lines(c, it.title, hcap, 1, tw, 2);
    float y = ty + 44 * u;
    for (const std::string& l : head) {
        c.text(l, px, y, hcap, rgba(255, 255, 255, fa), rgba(255, 255, 255, fa), -1, 1);
        y += hline;
    }
    float scap = 18 * u, sline = 27 * u;
    y += 4 * u;
    float foot = y1 - 26 * u;
    int lines = (int)((foot - 22 * u - (y - scap * 0.5f)) / sline);
    if (lines > 0 && !it.summary.empty())
        for (const std::string& l : wrap_lines(c, it.summary, scap, 1, tw, lines)) {
            c.text(l, px, y, scap, rgba(200, 200, 200, fa), rgba(200, 200, 200, fa), -1, 1);
            y += sline;
        }
    c.layer();
    const char* p = focus ? "READ" : "SELECT";
    float pw = c.text(p, pr, foot, 16 * u, focus ? GT_AMBER_HI : GT_SILVER, focus ? GT_AMBER_HI : GT_SILVER, 1, 1);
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

    c.rect(0, -c.OY, c.W, c.H + c.OY, rgba(0, 0, 0, 220), rgba(0, 0, 0, 220));
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.2f * u, GT_AMBER);
    float hy = y0 + 44 * u;
    c.tracked_text("NEWS & ANNOUNCEMENTS", px, hy, 21 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    news_tabs(c, n, cur, pr, hy, 1.3f * u);
    c.line(px, hy + 30 * u, pr, hy + 30 * u, 1.8f * u, GT_RULE);

    struct Entry {
        int kind;
        std::string s;
        float h, gap;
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
    text_block(it.title, 42 * u, 1, 56 * u, 22 * u, WHITE, WHITE);
    for (size_t i = 0; i < it.body.size(); i++) {
        const NewsBlock& b = it.body[i];
        bool after_bullet = i > 0 && it.body[i - 1].kind == NewsBlock::BULLET;
        switch (b.kind) {
        case NewsBlock::HEAD: text_block(b.text, 28 * u, 1, 44 * u, 28 * u, GT_AMBER_HI, GT_AMBER_HI); break;
        case NewsBlock::BULLET:
            text_block(b.text, 23 * u, 1, 36 * u, after_bullet ? 4 * u : 18 * u, GT_RULE, GT_RULE, 30 * u, true);
            break;
        case NewsBlock::IMAGE: picture(b.text, 520 * u, 22 * u); break;
        default: text_block(b.text, 23 * u, 1, 36 * u, 20 * u, GT_RULE, GT_RULE); break;
        }
    }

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
            if (e.bullet) c.rect(px + 6 * u, my - 4 * u, px + 14 * u, my + 4 * u, GT_AMBER, GT_AMBER);
            c.text(e.s, px + e.indent, my, e.cap, e.c0, e.c1, -1, e.font);
        }
        y += e.h;
    }
    if (last > 0) {
        float sx = x1 - 24 * u, s0 = top, s1 = bot;
        c.rect(sx - 3 * u, s0, sx + 3 * u, s1, rgba(48, 48, 48), rgba(48, 48, 48));
        float a = (float)v.top / (float)(es.size()), b = (float)(shown_to + 1) / (float)es.size();
        c.rect(sx - 3 * u, s0 + (s1 - s0) * a, sx + 3 * u, s0 + (s1 - s0) * b, GT_AMBER, GT_AMBER);
    }
    c.layer();
    c.line(px, y1 - 64 * u, pr, y1 - 64 * u, 1.5f * u, rgba(90, 90, 90));
    float fy = y1 - 34 * u, fx = pr;
    auto prompt = [&](int b, const char* label) {
        fx -= c.text(label, fx, fy, 19 * u, GT_SILVER, GT_SILVER, 1, 1);
        float r = 15 * u;
        c.button(b, fx - 12 * u - (b == 6 ? r * 1.9f : r), fy, r);
        fx -= 12 * u + (b == 6 ? r * 3.8f : 2 * r) + 34 * u;
    };
    prompt(1, "BACK");
    if (n > 1) prompt(6, "ARTICLE");
    if (last > 0) prompt(3, "SCROLL");
}
#endif

// Draw 100% pure flat geometric vector GT emblem + interlocking GRAN TURISMO / THE REAL DRIVING SIMULATOR lockup
void gt_draw_title_logo(FeCanvas& c, float cx, float oy, float S) {
    float u = c.u, ox = cx - 0.811f * S;
    auto emit_tris = [&](const float (*tris)[6], size_t n, uint32_t col) {
        UiItem m;
        m.kind = UiItem::MESH;
        m.pts.reserve(n * 8);
        m.cols.reserve(n * 2);
        for (size_t i = 0; i < n; i++) {
            float ax = ox + tris[i][0] * S, ay = oy + tris[i][1] * S;
            float bx = ox + tris[i][2] * S, by = oy + tris[i][3] * S;
            float dx = ox + tris[i][4] * S, dy = oy + tris[i][5] * S;
            m.pts.insert(m.pts.end(), {ax, ay, bx, by, dx, dy, dx, dy});
            m.cols.push_back(col);
            m.cols.push_back(col);
        }
        c.shape(m);
    };
    auto emit_outline = [&](const float (*poly)[2], size_t n, float w, uint32_t col) {
        std::vector<float> pts;
        pts.reserve(n * 2);
        for (size_t i = 0; i < n; i++) {
            pts.push_back(ox + poly[i][0] * S);
            pts.push_back(oy + poly[i][1] * S);
        }
        c.stroke(pts, true, w, col, 1.1f);
    };
    // Flat GT1 electric blue (#0018F8) and GT1 crimson (#D00C10) with crisp black contour (title_original.jpg)
    emit_tris(kGtLogoBlueTris, sizeof(kGtLogoBlueTris) / sizeof(kGtLogoBlueTris[0]), rgba(0, 24, 248));
    emit_tris(kGtLogoRedTris, sizeof(kGtLogoRedTris) / sizeof(kGtLogoRedTris[0]), rgba(208, 12, 16));
    emit_outline(kGtLogoGArc, sizeof(kGtLogoGArc) / sizeof(kGtLogoGArc[0]), 4.5f * u, GT_BLACK);
    emit_outline(kGtLogoGBar, sizeof(kGtLogoGBar) / sizeof(kGtLogoGBar[0]), 4.5f * u, GT_BLACK);
    emit_outline(kGtLogoT, sizeof(kGtLogoT) / sizeof(kGtLogoT[0]), 4.5f * u, GT_BLACK);

    // Interlocking "GRAN TURISMO" + "TM" + "THE REAL DRIVING SIMULATOR" nested cleanly inside the G-tail notch:
    // Fit gcap so "GRAN TURISMO" aligns flush with the right edge of the red T (1.565*S, with "TM" directly
    // beneath the T's 1.622*S tip, matching title_original.jpg) and keeps clean vertical air above the subtitle.
    float tx0 = ox + 0.366f * S, max_gw = 1.200f * S;
    float gcap = S * 0.120f;
    float probe_w = c.text_w("GRAN TURISMO", gcap, 0);
    if (probe_w > max_gw && probe_w > 0) gcap *= max_gw / probe_w;
    float ty = oy + 0.904f * S;
    float gw = c.text("GRAN TURISMO", tx0, ty, gcap, WHITE, WHITE, -1, 0, 3.6f * u, 2.5f * u);
    c.text("TM", tx0 + gw + 10 * u, ty - gcap * 0.34f, S * 0.032f, WHITE, WHITE, -1, 0, 1.8f * u);
    // Track "THE REAL DRIVING SIMULATOR" across the exact measured width of "GRAN TURISMO"
    std::string sub = "THE REAL DRIVING SIMULATOR";
    float scap = S * 0.037f;
    float raw_w = 0;
    for (char ch : sub) raw_w += ch == ' ' ? scap * 0.42f : c.text_w(std::string(1, ch), scap, 1);
    float trk = std::max(0.5f * u, (gw - raw_w) / std::max<size_t>(1, sub.size() - 1));
    float pen = tx0, sy = oy + 1.010f * S;
    for (char ch : sub) {
        float cw = ch == ' ' ? scap * 0.42f : c.text_w(std::string(1, ch), scap, 1);
        if (ch != ' ') c.text(std::string(1, ch), pen, sy, scap, WHITE, WHITE, -1, 1, 2.4f * u, 1.8f * u);
        pen += cw + trk;
    }
}

void title_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_title");
    c.rect(0, c.H * 0.52f, c.W, c.H + c.OY, rgba(0, 0, 0, 0), rgba(0, 0, 0, 215));
    float cx = (c.X0 + c.X1) * 0.5f;

    // Centered GT1 emblem sized (S = 452*u, half-width = 366*u -> [594..1334] including TM at 1080p) so it sits
    // cleanly above the highway horizon (y = 66..532) and leaves a full +78*u vertical gutter before the News card.
    gt_draw_title_logo(c, cx, 66 * u, 452 * u);

    // Dynamically measured 2x2 menu layout + Quit Game underneath — guaranteed non-overlapping columns
    int cur = fe_title_quit_chosen() ? 4 : mem_r8(0x8004DACC) & 3;
    if (news_ui::focus || news_ui::reading) cur = -1;
    static const struct { const char* label; int icon; } kItems[5] = {
        {"Arcade Mode", 0}, {"Replay Theater", 2}, {"Simulation Mode", 1}, {"Options", 2}, {"Quit Game", 3}};
    float icap = 40 * u, label_off = 96 * u, col_gutter = 118 * u;
    float col0_w = label_off + std::max({c.text_w(kItems[0].label, icap, 0),
                                         c.text_w(kItems[2].label, icap, 0),
                                         c.text_w(kItems[4].label, icap, 0)});
    float col1_w = label_off + std::max(c.text_w(kItems[1].label, icap, 0),
                                        c.text_w(kItems[3].label, icap, 0));
    float total_w = col0_w + col_gutter + col1_w;
    float colx[2] = {cx - total_w * 0.5f, cx - total_w * 0.5f + col0_w + col_gutter};
    float rowy[3] = {694 * u, 784 * u, 874 * u};
    for (int i = 0; i < 5; i++) {
        int col = i & 1, row = i >> 1;
        float x = colx[col], y = rowy[row];
        bool sel = i == cur;
        int a = sel ? 255 : 135;
        if (kItems[i].icon == 2) {
            chequer(c, x + 4 * u, y - 17 * u, 34 * u, (uint32_t)a);
        } else if (kItems[i].icon == 3) {
            // GT1 hollow amber EXIT-style ring icon centered on the left column's icon axis (x + 38*u)
            float r = 18 * u, px = x + 38 * u;
            c.disc(px, y, r, rgba(0, 0, 0, a), rgba(0, 0, 0, a));
            c.ring(px, y, r, 2.4f * u, sel ? GT_AMBER_HI : GT_AMBER_DIM);
            c.line(px - 6 * u, y, px + 7 * u, y, 2.4f * u, sel ? WHITE : GT_GREY);
            c.quad(px + 10 * u, y, px + 3 * u, y - 6 * u, px + 3 * u, y + 6 * u, px + 10 * u, y,
                   sel ? WHITE : GT_GREY, sel ? WHITE : GT_GREY);
        } else {
            // Flat GT1 blue / red parallelogram with crisp black outline
            uint32_t ic = kItems[i].icon == 0
                              ? (sel ? rgba(8, 28, 244) : rgba(10, 22, 118))
                              : (sel ? rgba(214, 14, 18) : rgba(118, 12, 16));
            c.slant(x - 2 * u, y - 19 * u, x + 68 * u, y + 19 * u, 11 * u, GT_BLACK, GT_BLACK);
            c.slant(x, y - 17 * u, x + 66 * u, y + 17 * u, 10 * u, ic, ic);
        }
        uint32_t tc = sel ? WHITE : rgba(142, 146, 154);
        float tw = c.text(kItems[i].label, x + label_off, y, icap, tc, tc, -1, 0, 3.6f * u, 2.8f * u);
        if (sel) {
            c.line(x + label_off - 2 * u, y + 26 * u, x + label_off + tw, y + 26 * u, 3.0f * u, GT_AMBER_HI);
        }
    }
#ifndef GT_HEADLESS_ONLY
    bool news = news_tile_ready();
    if (news && !news_ui::reading) {
        c.layer();
        news_tile(c, c.X1 - 512 * u, 44 * u, c.X1 - 44 * u);
        c.layer();
    }
#endif
    {   // Authentic copyright footer
        std::string cr = "1997, 1998  Sony Computer Entertainment Inc.";
        float cap = 23 * u, w = c.text_w(cr, cap, 1), r = cap * 0.58f, x0 = cx - (w + 2 * r + 12 * u) * 0.5f, y = c.H - 56 * u;
        uint32_t col = rgba(224, 224, 228);
        c.ring(x0 + r, y, r, 2.0f * u, col);
        c.text("C", x0 + r, y, cap * 0.62f, col, col, 0, 1);
        c.text(cr, x0 + 2 * r + 12 * u, y, cap, col, col, -1, 1, 2.2f * u);
    }
#ifndef GT_HEADLESS_ONLY
    if (news && news_ui::reading) {
        c.layer();
        news_reader(c);
        c.layer();
    }
#endif
}

// ---- GT mode home: the town map (town_map_original.jpg) ---------------------------------

enum PlaceKind { P_HOME, P_EXIT, P_RACE, P_WASH, P_DEALER, P_TEST, P_LICENCE };
struct Place { const char* name; PlaceKind kind; const char* country; };
const Place kPlaces[16] = {
    {"HOME", P_HOME, nullptr},          {"EXIT", P_EXIT, nullptr},        {"GO RACE", P_RACE, nullptr},
    {"CAR WASH", P_WASH, nullptr},      {"TOYOTA", P_DEALER, "Japan"},    {"NISSAN", P_DEALER, "Japan"},
    {"HONDA/ACURA", P_DEALER, "Japan"}, {"MAZDA", P_DEALER, "Japan"},     {"SUBARU", P_DEALER, "Japan"},
    {"ASTON MARTIN", P_DEALER, "England"}, {"DODGE", P_DEALER, "U.S.A."}, {"TVR", P_DEALER, "England"},
    {"MITSUBISHI", P_DEALER, "Japan"},  {"CHEVROLET", P_DEALER, "U.S.A."}, {"MACHINE TEST", P_TEST, nullptr},
    {"LICENSE", P_LICENCE, nullptr},
};

uint32_t place_colour(PlaceKind k) {
    switch (k) {
    case P_HOME: return rgba(192, 12, 16);      // GT1 crimson square
    case P_EXIT: return GT_AMBER;               // GT1 hollow amber ring
    case P_RACE: return rgba(204, 204, 204);    // GT1 silver chequered square
    case P_WASH: return rgba(208, 134, 0);      // GT1 amber 6-drop square
    case P_DEALER: return rgba(208, 134, 0);    // GT1 amber steering-wheel square
    case P_TEST: return rgba(208, 134, 0);      // GT1 amber gauge square
    case P_LICENCE: return rgba(192, 12, 16);   // GT1 crimson L square
    }
    return GT_AMBER;
}

// Authentic 1997 GT1 rounded-square vector pictogram badges (town_map_original.jpg)
void place_icon(FeCanvas& c, PlaceKind k, float x, float y, float r, int a) {
    float u = c.u;
    uint32_t blk = rgba(0, 0, 0, a), amb = rgba(212, 136, 0, a), crim = rgba(192, 12, 16, a), silv = rgba(208, 208, 208, a);
    if (k == P_EXIT) {
        c.disc(x, y, r, blk, blk);
        c.ring(x, y, r, std::max(2.2f * u, r * 0.11f), rgba(224, 146, 0, a));
        c.tracked_text("EXIT", x, y, r * 0.36f, r * 0.04f, rgba(224, 146, 0, a), rgba(224, 146, 0, a), 0, 1);
        return;
    }
    float cr = r * 0.22f;
    uint32_t bg = (k == P_HOME || k == P_LICENCE) ? crim : (k == P_RACE ? silv : amb);
    c.rrect(x - r + 2 * u, y - r + 2.5f * u, x + r + 2 * u, y + r + 2.5f * u, cr, rgba(0, 0, 0, a * 180 / 255), rgba(0, 0, 0, a * 180 / 255));
    c.rrect(x - r, y - r, x + r, y + r, cr, bg, bg);
    c.rrect_line(x - r, y - r, x + r, y + r, cr, 1.3f * u, blk);

    switch (k) {
    case P_HOME: {   // Black house silhouette on crimson rounded square
        float s = r * 0.68f;
        c.quad(x, y - s * 1.02f, x + s * 1.04f, y - s * 0.04f, x - s * 1.04f, y - s * 0.04f, x, y - s * 1.02f, blk, blk);
        c.rect(x - s * 0.68f, y - s * 0.08f, x + s * 0.68f, y + s * 0.94f, blk, blk);
        c.rect(x - s * 0.19f, y + s * 0.24f, x + s * 0.19f, y + s * 0.95f, bg, bg);
        break;
    }
    case P_RACE: {   // 4 x 4 black & silver chequered flag inside silver frame
        float pad = r * 0.14f, q = (2 * (r - pad)) / 4.0f;
        float x0 = x - r + pad, y0 = y - r + pad;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                uint32_t cc = ((i + j) & 1) ? blk : silv;
                c.rect(x0 + j * q, y0 + i * q, x0 + (j + 1) * q, y0 + (i + 1) * q, cc, cc);
            }
        break;
    }
    case P_WASH: {   // 2 rows x 3 black water droplets on amber rounded square (town_map_original.jpg)
        for (int row = 0; row < 2; row++)
            for (int col = 0; col < 3; col++) {
                float dx = (col - 1) * r * 0.52f, dy = (row == 0 ? -0.38f : 0.42f) * r;
                float dr = r * 0.155f;
                c.disc(x + dx, y + dy + dr * 0.4f, dr, blk, blk);
                c.quad(x + dx, y + dy - dr * 1.45f, x + dx + dr * 0.96f, y + dy + dr * 0.2f,
                       x + dx - dr * 0.96f, y + dy + dr * 0.2f, x + dx, y + dy - dr * 1.45f, blk, blk);
            }
        break;
    }
    case P_DEALER: {   // Authentic GT1 3-spoke black steering wheel on amber rounded square
        float wr = r * 0.72f;
        c.disc(x, y, wr + r * 0.08f, blk, blk);
        c.disc(x, y, wr - r * 0.12f, bg, bg);
        // Horizontal spoke bar + center hub + vertical lower spoke
        c.rect(x - wr, y - r * 0.14f, x + wr, y + r * 0.10f, blk, blk);
        c.rect(x - r * 0.14f, y, x + r * 0.14f, y + wr, blk, blk);
        c.disc(x, y + r * 0.02f, r * 0.22f, blk, blk);
        break;
    }
    case P_TEST: {   // Black circular speedometer dial with amber ticks & needle on amber rounded square
        float gr = r * 0.76f;
        c.disc(x, y, gr, blk, blk);
        for (int i = 0; i < 7; i++) {
            float an = 2.55f + i * (4.30f / 6.0f);
            c.line(x + std::cos(an) * gr * 0.66f, y + std::sin(an) * gr * 0.66f,
                   x + std::cos(an) * gr * 0.88f, y + std::sin(an) * gr * 0.88f, std::max(1.4f * u, r * 0.08f), bg);
        }
        float na = -0.68f;
        c.line(x, y + gr * 0.08f, x + std::cos(na) * gr * 0.72f, y + gr * 0.08f + std::sin(na) * gr * 0.72f,
               std::max(1.8f * u, r * 0.11f), bg);
        c.disc(x, y + gr * 0.08f, r * 0.12f, bg, bg);
        break;
    }
    case P_LICENCE: {   // Bold black italic 'L' on crimson rounded square
        c.text("L", x - r * 0.04f, y + r * 0.04f, r * 1.28f, blk, blk, 0, 0);
        break;
    }
    default: break;
    }
}

void place_badge(FeCanvas& c, const Place& p, float x, float y, float r) {
    place_icon(c, p.kind, x, y, r, 255);
}

// 100% pure GPU vector rendering of the authentic 1997 GT1 640x480 Town Map
void gt_draw_town_map(FeCanvas& c, float mx0, float my0, float mx1, float my1) {
    float k = (mx1 - mx0) / 640.0f;
    // Charcoal land mass
    c.rect(mx0, my0, mx1, my1, rgba(54, 54, 54), rgba(54, 54, 54));
    auto emit_tris = [&](const float (*tris)[6], size_t n, uint32_t col) {
        UiItem m;
        m.kind = UiItem::MESH;
        m.pts.reserve(n * 8);
        m.cols.reserve(n * 2);
        for (size_t i = 0; i < n; i++) {
            float ax = mx0 + tris[i][0] * k, ay = my0 + tris[i][1] * k;
            float bx = mx0 + tris[i][2] * k, by = my0 + tris[i][3] * k;
            float dx = mx0 + tris[i][4] * k, dy = my0 + tris[i][5] * k;
            m.pts.insert(m.pts.end(), {ax, ay, bx, by, dx, dy, dx, dy});
            m.cols.push_back(col);
            m.cols.push_back(col);
        }
        c.shape(m);
    };
    // Teal-green parks (#00746B) and pure #000000 black river & harbor bay
    emit_tris(kTownParkTris, sizeof(kTownParkTris) / sizeof(kTownParkTris[0]), rgba(0, 116, 107));
    emit_tris(kTownWaterTris, sizeof(kTownWaterTris) / sizeof(kTownWaterTris[0]), GT_BLACK);
    // Arterial highways & secondary street network
    for (const TownRoadSeg& rd : kTownRoads) {
        std::vector<float> pts;
        pts.reserve((size_t)rd.n * 2);
        for (int i = 0; i < rd.n; i++) {
            pts.push_back(mx0 + rd.pts[i][0] * k);
            pts.push_back(my0 + rd.pts[i][1] * k);
        }
        uint32_t rcol = rd.w >= 5.0f ? rgba(98, 98, 98) : rgba(80, 80, 80);
        c.stroke(pts, false, rd.w * k, rcol, 0.7f);
    }
    // Crisp micro district labels (G.S HILL, MEDICAL CENTER, CS FILDS, DOROLES PARK, etc.)
    for (const TownDistrictLabel& lb : kTownLabels) {
        c.tracked_text(lb.s, mx0 + lb.x * k, my0 + lb.y * k, 7.6f * k, 0.7f * k, rgba(164, 164, 164), rgba(164, 164, 164), 0, 1);
    }
    c.box_line(mx0, my0, mx1, my1, 1.8f * c.u, GT_AMBER_DIM);
}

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
    c.backdrop("fe_course");
    c.header("GRAN TURISMO", "Simulation Mode");

    // Bottom Simulation Mode status bar matching gt_screens.cpp::status()
    c.line(c.X0 + 88 * u, 954 * u, c.X1 - 88 * u, 954 * u, 2.5f * u, GT_RULE);
    {
        float y = 1016 * u, lx = c.X0 + 88 * u;
        c.text("Day", lx, y, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
        float dw = c.text(std::to_string(mem_r32(GT_DAYS)), lx + 64 * u, y, 26 * u, WHITE, WHITE, -1, 1);
        float crx = lx + 64 * u + dw + 46 * u;
        c.disc(crx, y, 16 * u, GT_AMBER, GT_AMBER);
        c.text("Cr", crx, y, 16 * u, GT_BLACK, GT_BLACK, 0, 1);
        std::string crs = credits_text(mem_r32(GT_CREDITS));
        if (crs.size() > 4 && crs.substr(crs.size() - 4) == " Cr.") crs.resize(crs.size() - 4);
        const uint32_t CRED_YEL = rgba(242, 214, 32);
        float cw = c.text(crs, crx + 26 * u, y, 28 * u, CRED_YEL, CRED_YEL, -1, 1);
        float mx = std::max(crx + 26 * u + cw + 36 * u, c.X0 + 560 * u);
        c.rrect(mx, y - 16 * u, mx + 106 * u, y + 16 * u, 3 * u, GT_AMBER, GT_AMBER);
        c.text("My Car", mx + 53 * u, y, 18 * u, GT_BLACK, GT_BLACK, 0, 0);
        GtCar bar_car = gt_current_car();
        if (bar_car.ok) {
            float nx = mx + 124 * u;
            if (bar_car.logo) {
                c.logo(bar_car.logo, nx + 16 * u, y, 28 * u);
                nx += 44 * u;
            }
            float bcap = 22 * u, bavail = std::max(160.0f * u, (c.X1 - 460.0f * u) - nx);
            float bw = c.text_w(bar_car.name, bcap, 1);
            if (bw > bavail && bw > 0.0f) bcap *= bavail / bw;
            c.text(bar_car.name, nx, y, bcap, WHITE, WHITE, -1, 1);
        }
    }

    // 4:3 pure GPU vector GT1 Town Map on the left
    float mx0 = c.X0 + 88 * u, my0 = 122 * u, mh = 804 * u, mw = mh * 4.0f / 3.0f, mx1 = mx0 + mw, my1 = my0 + mh;
    float k = mw / 640.0f;
    gt_draw_town_map(c, mx0, my0, mx1, my1);

    int cur = (int)mem_r32(GT_LOC_CUR);
    uint32_t tab = mem_r32(GT_LOC_TABLE);
    auto centre = [&](int i, float& x, float& y) {
        uint32_t e = tab + 8u * (uint32_t)i;
        x = mx0 + ((float)mem_r16(e) + (float)mem_r16(e + 4) * 0.5f) * k;
        y = my0 + ((float)mem_r16(e + 2) + (float)mem_r16(e + 6) * 0.5f) * k;
    };

    // Every destination: authentic GT1 rounded-square vector badge + bold drop-shadowed label
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < 16; i++) {
            bool sel = i == cur;
            if (sel != (pass == 1)) continue;
            float x, y;
            centre(i, x, y);
            const Place& p = kPlaces[i];
            if (p.kind == P_EXIT) {
                float er = (sel ? 38 : 34) * u;
                place_icon(c, P_EXIT, x, y, er, 255);
                if (sel) c.ring(x, y, er + 5 * u, 2.2f * u, GT_AMBER_HI);
                continue;
            }
            float r = (p.kind == P_HOME ? 27 : p.kind == P_RACE ? 25 : 21) * u * (sel ? 1.12f : 1.0f);
            if (sel) {
                float cr = (r + 5 * u) * 0.22f;
                c.rrect_line(x - r - 5 * u, y - r - 5 * u, x + r + 5 * u, y + r + 5 * u, cr, 2.4f * u, GT_AMBER_HI);
            }
            place_badge(c, p, x, y, r);
            float ly = y + r + 18 * u, cap = sel ? 18.5f * u : 16.5f * u;
            uint32_t tc = sel ? GT_AMBER_HI : rgba(226, 226, 226);
            if (strcmp(p.name, "MACHINE TEST") == 0) {
                c.text("MACHINE", x, ly - 2 * u, cap, tc, tc, 0, 1, 2.2f * u, 2.2f * u);
                c.text("TEST", x, ly + cap + 1 * u, cap, tc, tc, 0, 1, 2.2f * u, 2.2f * u);
            } else {
                c.text(p.name, x, ly, cap, tc, tc, 0, 1, 2.2f * u, 2.2f * u);
            }
        }

    // Authentic GT1 crimson vector cursor arrow with sharp black outline (town_map_original.jpg)
    {
        float ax = mx0 + (float)(int32_t)mem_r32(GT_ARROW_X) * k, ay = my0 + (float)(int32_t)mem_r32(GT_ARROW_Y) * k;
        if (ax >= mx0 && ax <= mx1 && ay >= my0 && ay <= my1) {
            float s = 34 * u;
            uint32_t c0 = rgba(228, 18, 22), c1 = rgba(196, 12, 16);
            std::vector<float> arrow = {
                ax, ay,
                ax + s * 0.92f, ay + s * 0.34f,
                ax + s * 0.56f, ay + s * 0.48f,
                ax + s * 0.90f, ay + s * 0.82f,
                ax + s * 0.80f, ay + s * 0.92f,
                ax + s * 0.46f, ay + s * 0.58f,
                ax + s * 0.34f, ay + s * 0.92f
            };
            c.quad(ax, ay, ax + s * 0.92f, ay + s * 0.34f, ax + s * 0.56f, ay + s * 0.48f, ax, ay, c0, c1);
            c.quad(ax, ay, ax + s * 0.56f, ay + s * 0.48f, ax + s * 0.46f, ay + s * 0.58f, ax + s * 0.34f, ay + s * 0.92f, c0, c1);
            c.quad(ax + s * 0.56f, ay + s * 0.48f, ax + s * 0.90f, ay + s * 0.82f, ax + s * 0.80f, ay + s * 0.92f,
                   ax + s * 0.46f, ay + s * 0.58f, c0, c1);
            c.stroke(arrow, true, 2.2f * u, GT_BLACK, 0.8f);
        }
    }

    // Right side: pure #000000 GT_AMBER-framed vector telemetry cards (Selected Destination + Active Car)
    float px0 = mx1 + 40 * u, px1 = c.X1 - 88 * u;
    if (cur >= 0 && cur < 16) {
        const Place& p = kPlaces[cur];
        static const char* kKind[] = {"MY HOME", "SIMULATION MODE", "RACE EVENTS", "CAR SERVICE", "CAR DEALER", "TEST COURSE", "LICENSE CENTER"};
        static const char* kDesc[] = {
            "Your private garage: change the car you drive, inspect specifications, and browse your car collection.",
            "Return to the Gran Turismo main title screen.",
            "Official GT League championships, Special Events, Spot Races, and Time Trials.",
            "Wash and polish your active car at the service bay (5,000 Cr.).",
            "",
            "Measure 0-400m, 0-1000m, and Max Speed performance on the high-speed oval test course.",
            "Earn your B, A, and International A racing licenses to qualify for higher-tier championships.",
        };
        float py0 = my0, py1 = my0 + 436 * u;
        c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
        c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER);
        std::string kick = kKind[p.kind];
        if (p.country) kick += std::string("  ·  ") + upper(p.country);
        c.tracked_text(kick, px0 + 32 * u, py0 + 36 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);

        const char* mkey = p.kind == P_DEALER ? fe_maker_logo(p.name) : nullptr;
        if (mkey) {
            c.logo(mkey, px1 - 66 * u, py0 + 76 * u, 76 * u);
        } else {
            place_icon(c, p.kind, px1 - 62 * u, py0 + 76 * u, 28 * u, 255);
        }
        float name_cap = 36 * u, avail = px1 - px0 - 150 * u;
        float nw = c.text_w(p.name, name_cap, 1);
        if (nw > avail) name_cap *= avail / nw;
        c.text(p.name, px0 + 32 * u, py0 + 88 * u, name_cap, WHITE, WHITE, -1, 1);
        c.line(px0 + 28 * u, py0 + 132 * u, px1 - 28 * u, py0 + 132 * u, 1.4f * u, GT_AMBER_DIM);

        std::string desc = kDesc[p.kind];
        if (p.kind == P_DEALER) {
            std::string mname = strcmp(p.name, "HONDA/ACURA") == 0 ? "Honda / Acura" : strcmp(p.name, "TVR") == 0 ? "TVR" : title_case(p.name);
            desc = std::string("Official ") + mname + " showroom, used car lot, special models, and works tuning parts.";
        }
        float ty = py0 + 178 * u;
        for (const std::string& l : wrap(desc, 22 * u, px1 - px0 - 64 * u)) {
            c.text(l, px0 + 32 * u, ty, 22 * u, GT_RULE, GT_RULE, -1, 1);
            ty += 38 * u;
        }
    }

    // Active Car ("MY CAR") pure-black amber wireframe card
    {
        float cy0 = my0 + 464 * u, cy1 = my1;
        GtCar car = gt_current_car();
        c.rect(px0, cy0, px1, cy1, GT_BLACK, GT_BLACK);
        c.box_line(px0, cy0, px1, cy1, 1.8f * u, GT_AMBER);
        c.rrect(px0 + 28 * u, cy0 + 24 * u, px0 + 122 * u, cy0 + 52 * u, 4 * u, GT_AMBER, GT_AMBER);
        c.text("My Car", px0 + 75 * u, cy0 + 38 * u, 16 * u, GT_BLACK, GT_BLACK, 0, 0);
        if (car.count > 0) {
            char b[32];
            snprintf(b, sizeof b, car.count == 1 ? "1 CAR OWNED" : "%d CARS OWNED", car.count);
            c.tracked_text(b, px1 - 28 * u, cy0 + 38 * u, 15 * u, 1.6f * u, GT_SILVER, GT_SILVER, 1, 1);
        }
        c.line(px0 + 28 * u, cy0 + 72 * u, px1 - 28 * u, cy0 + 72 * u, 1.4f * u, GT_AMBER_DIM);
        if (car.ok) {
            float tx = px0 + 32 * u;
            if (car.logo) {
                c.logo(car.logo, px0 + 66 * u, cy0 + 128 * u, 64 * u);
                tx = px0 + 114 * u;
            }
            float room = px1 - 32 * u - tx;
            std::vector<std::string> clines = wrap(car.name, 26 * u, room);
            if (clines.size() <= 1) {
                float cap = 30 * u, w = c.text_w(car.name, cap, 1);
                if (w > room && w > 0.0f) cap *= room / w;
                c.text(car.name, tx, cy0 + 114 * u, cap, WHITE, WHITE, -1, 1);
                if (!car.grade.empty()) {
                    float gcap = 20 * u, gw = c.text_w(car.grade, gcap, 1);
                    if (gw > room && gw > 0.0f) gcap *= room / gw;
                    c.text(car.grade, tx, cy0 + 152 * u, gcap, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
                }
            } else {
                if (clines.size() > 2) {
                    for (size_t k = 2; k < clines.size(); k++) clines[1] += " " + clines[k];
                    clines.resize(2);
                }
                for (size_t k = 0; k < 2; k++) {
                    float cap = 24 * u, w = c.text_w(clines[k], cap, 1);
                    if (w > room && w > 0.0f) cap *= room / w;
                    c.text(clines[k], tx, cy0 + 102 * u + (float)k * 30 * u, cap, WHITE, WHITE, -1, 1);
                }
                if (!car.grade.empty()) {
                    float gcap = 18 * u, gw = c.text_w(car.grade, gcap, 1);
                    if (gw > room && gw > 0.0f) gcap *= room / gw;
                    c.text(car.grade, tx, cy0 + 166 * u, gcap, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
                }
            }

            static const char* kDrv[4] = {"FR", "FF", "4WD", "MR"};
            float sy = cy0 + 220 * u;
            char b[32];
            c.stat(px0 + 32 * u, px1 - 32 * u, sy, "DRIVETRAIN", (car.drive >= 0 && car.drive < 4) ? kDrv[car.drive] : "-", 21 * u);
            snprintf(b, sizeof b, car.ps > 0 ? "%d PS" : "-", car.ps);
            c.stat(px0 + 32 * u, px1 - 32 * u, sy + 50 * u, "MAX POWER", b, 21 * u);
            snprintf(b, sizeof b, car.kg > 0 ? "%d kg" : "-", car.kg);
            c.stat(px0 + 32 * u, px1 - 32 * u, sy + 100 * u, "WEIGHT", b, 21 * u);
        } else {
            c.text("NO ACTIVE CAR", px0 + 32 * u, cy0 + 132 * u, 28 * u, WHITE, WHITE, -1, 1);
            float ey = cy0 + 182 * u;
            for (const std::string& l : wrap("Visit a Used Car dealer to purchase your first car.", 20 * u, px1 - px0 - 64 * u)) {
                c.text(l, px0 + 32 * u, ey, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
                ey += 32 * u;
            }
        }
    }
    c.footer({{3, "Move"}, {0, "Enter"}});
}

// ---- screens of text and buttons: Options, Replay Theater, memory card ----------------

uint32_t role_colour(uint32_t bgr, bool text) {
    int r = bgr & 255, g = (bgr >> 8) & 255, b = (bgr >> 16) & 255;
    if (text && std::max({r, g, b}) <= 0x80) r = std::min(255, r * 2), g = std::min(255, g * 2), b = std::min(255, b * 2);
    int mx = std::max({r, g, b}), mn = std::min({r, g, b});
    if (mx < 40) return text ? GT_GREY : rgba(16, 16, 16, 235);
    if (mx - mn < 40) return text ? (mx > 150 ? WHITE : GT_SILVER) : rgba(72, 72, 72, 180);
    if (b > r && b > g) return text ? GT_AMBER_HI : rgba(74, 20, 12, 240);   // GT1 maroon-amber selection row
    if (r > g * 2 && r > b * 2) return text ? GT_AMBER : rgba(196, 22, 24);
    if (r > b * 2 && g > b) return text ? GT_AMBER : GT_AMBER;
    if (g > r && g > b) return text ? rgba(70, 210, 140) : rgba(40, 170, 110);
    return text ? GT_RULE : rgba(72, 72, 72, 180);
}

void two_player_screen(FeCanvas& c) {
    float u = c.u;
    c.backdrop("fe_garage");
    c.header("ARCADE  /  2 PLAYER BATTLE", "2P CARS");
    float k = 2.95f * u, cx = (c.X0 + c.X1) * 0.5f, top = 196 * u;
    auto X = [&](float x) { return cx + (x - 160.0f) * k; };
    auto Y = [&](float y) { return top + y * k; };
    for (int pl = 0; pl < 2; pl++) {
        float y0 = Y(pl * 120.0f) + (pl ? 8 * u : 0), y1 = Y(pl * 120.0f + 120.0f) - (pl ? 0 : 8 * u);
        uint32_t col = pl ? rgba(24, 108, 224) : GT_AMBER;
        c.rect(X(0) - 34 * u, y0, X(320) + 34 * u, y1, GT_BLACK, GT_BLACK);
        c.box_line(X(0) - 34 * u, y0, X(320) + 34 * u, y1, 1.8f * u, col);
        c.tracked_text(pl ? "PLAYER 2" : "PLAYER 1", X(0) - 12 * u, y0 + 24 * u, 18 * u, 1.8f * u, col, col, -1, 1);
    }
    c.game(0, 0, 320, 240, X(0), Y(0), X(320), Y(240));
    c.layer();
    for (const PBox& b : g_box_shown) {
        if (b.x1 - b.x0 > 300 || b.x1 - b.x0 < 1) continue;
        uint32_t col = role_colour(b.bgr, false);
        float x0 = X(b.x0), x1 = X(b.x1), y0 = Y(b.y0), y1 = Y(b.y1);
        if (y1 - y0 < 3 * u) { c.rect(x0, y0, x1, y0 + 2 * u, col, col); continue; }
        c.rect(x0, y0, x1, y1, col, col);
    }
    for (const PSpr& p : g_spr_shown) {
        if (p.x1 - p.x0 > 200 || p.y1 - p.y0 > 120 || p.x1 <= p.x0) continue;
        if (p.w <= 32 && p.h <= 32 && glyph_char(p.u, p.v, p.w, p.h)) continue;
        bool in_text = false;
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
        if (std::fabs(mid - 160.0f) < 6.0f) c.text(p.s, X(mid), y, cap, col, col, 0, 1);
        else c.text(p.s, X((float)p.x0), y, cap, col, col, -1, 1);
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

FeTextPanel text_panel(FeCanvas& c, const std::vector<PStr>& strs, const std::vector<PBox>& boxes, const char* crumb,
                       const char* art, const std::string& fallback_title) {
    float u = c.u;
    c.backdrop(art);
    const PStr* title = nullptr;
    for (const PStr& p : strs)
        if (p.y0 < 44 && (!title || p.cap > title->cap)) title = &p;
    c.header(crumb, title ? title->s : fallback_title);
    FeTextPanel m;
    m.k = 3.4f * u; m.cx = (c.X0 + c.X1) * 0.5f; m.u = u;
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
        float px0 = std::min(X(bx0) - 60 * u, m.cx - 580 * u), px1 = std::max(X(bx1) + 60 * u, m.cx + 580 * u);
        float py0 = std::max(136 * u, Y(by0) - 36 * u), py1 = std::min(896 * u, Y(by1) + 34 * u);
        c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
        c.box_line(px0, py0, px1, py1, 2.0f * u, GT_AMBER);
        if (by0 < 62) c.line(px0 + 28 * u, Y(76), px1 - 28 * u, Y(76), 1.4f * u, GT_AMBER_DIM);
        m.x0 = px0; m.y0 = py0; m.x1 = px1; m.y1 = py1;
    }
    for (const PBox& b : boxes) {
        if (b.y1 < 44 || b.x1 - b.x0 > 300 || b.x1 - b.x0 < 1) continue;
        uint32_t col = role_colour(b.bgr, false);
        float x0 = X(b.x0), x1 = X(b.x1), y0 = Y(b.y0), y1 = Y(b.y1);
        if (y1 - y0 < 3 * u) {
            c.rect(x0, y0, x1, y0 + 2 * u, GT_AMBER_DIM, GT_AMBER_DIM);
            continue;
        }
        // Page turn markers at top left/right of Options panel -> crisp GT1 orange triangles
        if (b.y0 >= 52 && b.y1 <= 70 && b.x1 - b.x0 <= 8) {
            float cy = (y0 + y1) * 0.5f, cx_m = (x0 + x1) * 0.5f, sz = 12 * u;
            bool left_m = b.x0 < 160;
            uint32_t oc = rgba(232, 108, 12);
            if (left_m) c.quad(cx_m - sz * 0.6f, cy, cx_m + sz * 0.5f, cy - sz, cx_m + sz * 0.5f, cy + sz, cx_m - sz * 0.6f, cy, oc, oc);
            else c.quad(cx_m + sz * 0.6f, cy, cx_m - sz * 0.5f, cy + sz, cx_m - sz * 0.5f, cy - sz, cx_m + sz * 0.6f, cy, oc, oc);
            continue;
        }
        // Level bar segment (Music, SE, meters): rectangular amber/dark blocks
        if (b.x1 - b.x0 <= 6 && b.y1 - b.y0 <= 14) {
            int r = b.bgr & 255, g = (b.bgr >> 8) & 255, bl = (b.bgr >> 16) & 255;
            bool lit = std::max({r, g, bl}) > 130;
            uint32_t sc = lit ? GT_AMBER_HI : rgba(38, 38, 38);
            c.rect(x0, y0, x1, y1, sc, sc);
            continue;
        }
        c.rect(x0, y0, x1, y1, col, col);
        int br = b.bgr & 255, bg = (b.bgr >> 8) & 255, bb = (b.bgr >> 16) & 255;
        if (bb > br && bb > bg) c.box_line(x0, y0, x1, y1, 1.6f * u, GT_AMBER_HI);
    }
    for (const PStr& p : strs) {
        if (&p == title) continue;
        float mid = (p.x0 + p.x1) * 0.5f, cap = std::max(14 * u, p.cap * m.k * 0.92f);
        bool centred = std::fabs(mid - 160.0f) < 6.0f;
        uint32_t col = role_colour(p.bgr, true);
        float y = Y((p.y0 + p.y1) * 0.5f);
        if (centred) c.text(p.s, X(mid), y, cap, col, col, 0, 1);
        else c.text(p.s, X((float)p.x0), y, cap, col, col, -1, 1);
    }
    return m;
}

void text_screen(FeCanvas& c) {
    uint32_t ctx = mem_r32(OS_CTX_PTR);
    uint32_t top = ram_ptr(ctx) ? mem_r32(ctx + 192 + 4 * (uint32_t)std::clamp((int)(int8_t)mem_r8(ctx + 256), 0, 15)) : 0;
    if (top == SCR_2P_CARS) { two_player_screen(c); return; }
    c.brand = "GRAN TURISMO";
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
    if (t >= 180) {
        int a = (int)std::min<uint64_t>(255, (t - 180) * 255 / 20);
        float u = c.u, cw = 900 * u, ch = 186 * u, cx = (c.W - cw) * 0.5f, cy = (c.H - ch) * 0.5f;
        c.rect(cx, cy, cx + cw, cy + ch, rgba(0, 0, 0, a * 246 / 255), rgba(0, 0, 0, a * 246 / 255));
        c.box_line(cx, cy, cx + cw, cy + ch, 2.0f * u, rgba(224, 146, 0, a));
        c.tracked_text("GRAN TURISMO", cx + 44 * u, cy + 44 * u, 18 * u, 2.0f * u, rgba(224, 146, 0, a), rgba(224, 146, 0, a), -1, 1);
        c.text("THIS SCREEN HAS NOT BEEN REDRAWN YET", cx + 44 * u, cy + 94 * u, 30 * u, rgba(255, 255, 255, a),
               rgba(255, 255, 255, a), -1, 1);
        c.text("The game is running behind it (" + gate_where() + "). Back / Triangle leaves it.", cx + 44 * u,
               cy + 144 * u, 19 * u, rgba(186, 186, 186, a), rgba(186, 186, 186, a), -1, 1);
    }
    return true;
}
#endif
