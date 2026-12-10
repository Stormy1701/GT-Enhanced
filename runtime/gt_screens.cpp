// GT mode's own screens redrawn: see front_end.h.
//
// GTMENU draws each of these screens as one 640 x 480 picture (titles,
// emblems, test names are all baked into it), its numbers in a font, and a
// pointer that glides between the screen's buttons. Every screen keeps its
// buttons in the town map's table: *(0x800A7600) {x, y, w, h} (u16, 640 x
// 480), count 0x800A75F4, the button under the pointer 0x800A75FC, the
// pointer at 0x800A75F0 / F8. The screen shown is 0x800A7854:
//   0x08 licence classes   buttons B, A, International A, then EXIT and the
//                          four shortcuts (map, go race, my home, load & save)
//   0x09 / 0x0A / 0x0B     the B / A / International A tests: eight tests, EXIT
//   0x28 machine test      0-400 m, 0-1000 m, maximum speed, EXIT, shortcuts
//   0x29 / 0x2A / 0x2B     one machine test: ENTRY, EXIT
//   0x31 car wash          WASH, EXIT (the 3D car turns in the middle)
//   0x292 a message        OK; from the A tests (0x0A): "A B-grade license is
//                          required to compete at this level", from the
//                          International A tests (0x0B): an A-grade one
// The game runs each screen as before; the new layout is drawn from those
// buttons, the times it prints (decoded from its glyph sprites) and the car in
// the garage. Car wash: the car in use's garage entry +90 (u16) is its dirt
// (0 clean: WASH does nothing); a wash costs 50 Cr.
#include "rt.h"
#include "front_end.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

bool gtmain_from_arcade();          // hooks.cpp
std::string gt_prerace_course();   // gt_prerace.cpp

namespace {
constexpr uint32_t LOC_TABLE = 0x800A7600, LOC_COUNT = 0x800A75F4, LOC_CUR = 0x800A75FC, ARROW_X = 0x800A75F0,
                   ARROW_Y = 0x800A75F8, CREDITS = 0x8009B8F4, DAYS = 0x8009B8F8, SCR_ID = 0x800A7854,
                   SCR_PREV = 0x800A7850;
constexpr uint32_t GARAGE = 0x8009BA9C, GARAGE_CUR = 0x8009B908, GARAGE_N = 0x8009B90A;
enum : uint32_t { S_MAP = 0x01, S_LIC_CLASSES = 0x08, S_LIC_B = 0x09, S_LIC_A = 0x0A, S_LIC_IA = 0x0B, S_MTEST = 0x28, S_MT_400 = 0x29,
                  S_MT_1000 = 0x2A, S_MT_MAX = 0x2B, S_WASH = 0x31, S_MESSAGE = 0x292 };

// The car in use's garage entry, 0 if none.
uint32_t current_entry() {
    int n = mem_r16(GARAGE_N), cur = (int16_t)mem_r16(GARAGE_CUR);
    if (cur < 0 || cur >= 100 || n <= 0 || n > 100) return 0;
    return GARAGE + 96u * (uint32_t)cur;
}
}  // namespace

bool gt_screen_redrawn(uint32_t id) {
    static const bool all = dev_env("GT_GTSCR_ALL") != nullptr;   // debug: every GTMENU screen, to see what it draws
    if (all) return (id & 0xFFFF) != 1 && (id & 0xFFFF) < 0x400;
    if (gt_dealer_page() || gt_race_page()) return true;
    switch (id) {
    case S_LIC_CLASSES: case S_LIC_B: case S_LIC_A: case S_LIC_IA:
    case S_MTEST: case S_MT_400: case S_MT_1000: case S_MT_MAX:
    case S_WASH: return true;
    case S_MESSAGE: { uint32_t p = mem_r32(SCR_PREV) & 0xFFFF; return p == S_LIC_A || p == S_LIC_IA || gt_race_licence_needed(p) >= 0; }
    }
    return false;
}

// Per frame in GTMENU. Debug: GT_DIRTY_CAR=1 makes the car in use dirty on
// the car wash screen (a new car is clean, and WASH does nothing then).
void gt_licence_track();
void gt_licence_taken(int cls, int test);
namespace {
// GT_DIRTY_CAR (car wash testing): every car in the garage is made dirty each time the wash screen opens.
void wash_debug_dirt() {
    static const bool dirty = dev_env("GT_DIRTY_CAR") != nullptr;
    static bool done = false;
    if ((mem_r32(SCR_ID) & 0xFFFF) != S_WASH) { done = false; return; }
    if (!dirty || done) return;
    int n = mem_r16(GARAGE_N);
    if (n <= 0 || n > 100) return;
    for (int i = 0; i < n; i++) mem_w16(GARAGE + 96u * (uint32_t)i + 90, 300);
    done = true;
}
}  // namespace

void gt_screens_vblank() {
    gt_licence_track();
    wash_debug_dirt();
}

// ---- where the pointer starts on the licence screens ------------------------------------
//
// GTMENU sets each screen's page up in 0x8001B93C (its buttons through
// 0x80024AE8), which ends by putting the pointer on the button nearest the
// middle of the screen: A-Class on the class screen, test 5 on the lists.
// Instead the class screen starts on B-Class, or on the class whose tests it
// comes back from; a list starts on test 1, or on the test just taken when
// it comes back from one.
namespace {
int g_lic_class = -1;               // the class whose tests were opened last
int g_lic_test[3] = {-1, -1, -1};   // the test picked on each list
uint32_t g_lic_last = 0;            // the GTMENU screen shown last

void put_pointer(int i) {   // as 0x8001067C: the button under the pointer, the pointer on its middle
    uint32_t t = mem_r32(LOC_TABLE) + 8u * (uint32_t)i;
    uint32_t x = mem_r16(t) + (mem_r16(t + 4) >> 1), y = mem_r16(t + 2) + (mem_r16(t + 6) >> 1);
    mem_w32(LOC_CUR, (uint32_t)i);
    mem_w32(ARROW_X, x);
    mem_w32(0x800A7604, x);
    mem_w32(ARROW_Y, y);
    mem_w32(0x800A75EC, y);
    mem_w32(0x80056794, 0);
}
// Where the pointer goes as screen `id` opens, -1 where the game's choice stands.
int lic_start(uint32_t id) {
    if (id == S_LIC_CLASSES) return g_lic_last >= S_LIC_B && g_lic_last <= S_LIC_IA && g_lic_class >= 0 ? g_lic_class : 0;
    if (id >= S_LIC_B && id <= S_LIC_IA) {
        int t = g_lic_test[id - S_LIC_B];
        return g_lic_last != id || t < 0 || t > 7 ? 0 : t;
    }
    return -1;
}
uint32_t g_page = ~0u;             // the page set up last
uint64_t g_page_frame = ~0ull;     // and the frame it was
uint64_t now_frame() { return g_cpu.cycles / CYCLES_PER_FRAME; }
uint32_t g_days = 0;               // the day on the licence screens, before a test
}  // namespace

// The button to show as selected on licence screen `id`. GTMENU draws a
// screen's first frames before its page is set up (still on the last
// screen's pointer), so those show where the pointer is about to go.
int gt_lic_cursor(uint32_t id) {
    if (g_page != id || now_frame() - g_page_frame > 2) {
        int s = lic_start(id);
        if (s >= 0) return s;
    }
    return (int)mem_r32(LOC_CUR);
}

void gt_put_pointer(int i) { put_pointer(i); }

// ---- the car wash visit --------------------------------------------------------------------
//
// The pointer starts on WASH for a dirty car, on EXIT for a clean one (with a
// message), and goes to EXIT once the car is washed. Autosave waits while the
// screen is up and saves on the way out only after a wash.
namespace {
enum : int { WASH_BTN = 0, EXIT_BTN = 1 };
bool g_wash_on = false;         // the wash screen is up (its page was set up)
bool g_wash_clean_in = false;   // the car was clean when the screen opened
bool g_wash_washed = false;     // washed on this visit
bool g_wash_skip = false;       // left without a wash: autosave keeps what the card has

void wash_frame(uint32_t id, bool entry) {
    if (id != S_WASH) {
        if (g_wash_on) {
            g_wash_on = false;
            if (!g_wash_washed) g_wash_skip = true;
        }
        return;
    }
    wash_debug_dirt();   // before the pointer is placed
    uint32_t e = current_entry();
    bool dirty = e && mem_r16(e + 90) != 0;
    if (entry || !g_wash_on) {
        g_wash_on = true;
        g_wash_clean_in = !dirty;
        g_wash_washed = false;
        g_wash_skip = false;
        if (mem_r32(LOC_COUNT) == 2) put_pointer(dirty ? WASH_BTN : EXIT_BTN);
        return;
    }
    if (!g_wash_clean_in && !g_wash_washed && !dirty) {   // just washed
        g_wash_washed = true;
        if (mem_r32(LOC_COUNT) == 2) put_pointer(EXIT_BTN);
    }
}
}  // namespace

bool gt_wash_screen() { return g_wash_on; }
bool gt_wash_take_skip() {
    bool s = g_wash_skip;
    g_wash_skip = false;
    return s;
}

extern "C" void hook_gt_page(CPU* c, RecompFunc orig) {
    static const bool log = dev_env("GT_MENULOG") != nullptr;
    orig(c);   // it runs every frame; a new page is a new screen id, or the first frame back from GTMAIN
    gt_dealer_frame();
    gt_race_frame();
    gt_garage_frame();
    void gt_brief_back_done(uint32_t days_before);
    gt_brief_back_done(g_days);
    uint32_t id = mem_r32(SCR_ID) & 0xFFFF;
    uint64_t now = now_frame();
    bool entry = id != g_page || now - g_page_frame > 2;
    g_page = id;
    g_page_frame = now;
    wash_frame(id, entry);
    // The town map (screen 1) opens on HOME: put the pointer back on the button used last
    // (not EXIT, which left GT mode). Load & Save stays out (gt_save_button).
    static int map_last = -1;
    int n = (int)mem_r32(LOC_COUNT);
    if (id == S_MAP && n > 2 && n <= 16) {
        int cur = (int)mem_r32(LOC_CUR);
        if (entry) {
            if (map_last > 1 && map_last < n && map_last != cur && !gt_save_button(map_last)) put_pointer(map_last);
        } else if (cur >= 0 && cur < n) {
            map_last = cur;
        }
    }
    if (!entry) return;
    if (log) rt_log(0, "gt page %x (last %x), %d buttons, cursor %d, frame %llu", id, g_lic_last, n, (int)mem_r32(LOC_CUR), (unsigned long long)now);
    int s = lic_start(id);
    if (s >= 0 && n == (id == S_LIC_CLASSES ? 8 : 9)) put_pointer(s);
    if (id >= S_LIC_B && id <= S_LIC_IA) g_lic_class = (int)(id - S_LIC_B);
    g_lic_last = id;
}

void gt_licence_taken(int cls, int test) { g_lic_test[cls] = test; }

// The test picked on a list, kept while it shows (the pointer is back on it after the test).
void gt_licence_track() {
    uint32_t id = mem_r32(SCR_ID) & 0xFFFF;
    int cur = (int)mem_r32(LOC_CUR);
    if (id >= S_LIC_B && id <= S_LIC_IA && mem_r32(LOC_COUNT) == 9 && cur >= 0 && cur <= 7) {
        g_lic_test[id - S_LIC_B] = cur;
        g_days = mem_r32(DAYS);
    }
}

// ---- the licence test briefing (GTMAIN) -------------------------------------------------
//
// Before each test GTMAIN shows its briefing (0x80029708): "License/B-5"
// (printed from 0x80029560), "License Test" (0x800295C8), the test's name
// (0x800291A4), its description word by word (0x800292C0) and the AT / MT
// choice (0x800296C4, through 0x8002964C); 0x8008F8D1 != 0: MT is chosen.
namespace {
struct BriefWord { int x, y; std::string s; };
struct Brief { std::string code, title; std::vector<BriefWord> words; };
Brief g_brief_pending, g_brief_shown;
uint64_t g_brief_frame = ~0ull, g_brief_seen = ~0ull;
// The results right after a test (0x8002A124): "Test Results" (0x8002A198),
// the time (0x8002A1E4, only while *(0x800BF55C) holds one), "Pass" / "Fail"
// (0x8002A21C; s8 0x8008F8D7 == 1 is a pass) and "Press Any Button".
uint64_t g_result_seen = ~0ull;
std::string g_result_time;
bool g_result_pass = false;
constexpr uint32_t BRIEF_MT = 0x8008F8D1;
uint64_t g_brief_back = ~0ull;   // the frame Back was pressed on the briefing
uint64_t frame_no() { return g_cpu.cycles / CYCLES_PER_FRAME; }
}  // namespace

void gt_brief_text(uint32_t ra, int x, int y, const std::string& s) {
    uint64_t now = frame_no();
    static const bool log = dev_env("GT_BRIEFLOG") != nullptr;   // debug: the strings each frame
    if (log && now != g_brief_frame)
        rt_log(0, "brief frame %llu: code '%s' title '%s' words %d", (unsigned long long)g_brief_frame,
               g_brief_pending.code.c_str(), g_brief_pending.title.c_str(), (int)g_brief_pending.words.size());
    if (g_brief_back != ~0ull) return;   // Back: the briefing stays as it was until GTMENU
    if (now != g_brief_frame) {   // a new frame of the briefing: the last one's strings become current
        if (!g_brief_pending.code.empty()) g_brief_shown = std::move(g_brief_pending);
        g_brief_pending = Brief{};
        g_brief_frame = now;
    }
    switch (ra) {
    case 0x8002A198u: {   // "Test Results": the time follows, if any
        g_result_seen = now;
        g_result_time.clear();
        // debug: GT_FORCE_AWARD=1..3 makes the test a pass with that award (bronze / silver / gold)
        static const char* fa = dev_env("GT_FORCE_AWARD");
        if (fa && atoi(fa) >= 1 && atoi(fa) <= 3) {
            mem_w8(0x8008F8D7, 1);
            mem_w8(0x8008F8D8, (uint8_t)atoi(fa));
        }
        return;
    }
    case 0x8002A1E4u: g_result_time = s; return;
    case 0x8002A21Cu: g_result_pass = s == "Pass"; return;
    case 0x80029560u: g_brief_pending.code = s; g_brief_seen = now; break;
    case 0x800291A4u: g_brief_pending.title = s; break;
    case 0x800292C0u: if (g_brief_pending.words.size() < 400) g_brief_pending.words.push_back({x, y, s}); break;
    }
}

// The briefing's input (0x800298F0, per frame): left / right pick AT / MT,
// Cross or Circle (0x6000 in the pad edges at 0x800BC1F8) returns 1 and the
// test starts; nothing goes back. Back here: Triangle (Circle on the redrawn
// briefing) sets the licence exit code 0x800B63F0 to 4 (the pause menu's
// Exit), which ends the test before it starts and shows the post-test menu;
// its list input (0x8003B91C: menu, pad -> -1 none, -2 back, else the item)
// then answers EXIT, which goes back to the test list. The briefing stays on
// screen until GTMENU is back (no post-test menu in between).
namespace {
constexpr uint32_t POST_MENU = 0x800920C0u;
}  // namespace

extern "C" void hook_brief_input(CPU* c, RecompFunc orig) {
    uint16_t edge = (uint16_t)mem_r16(0x800BC1F8);
    orig(c);
    static const bool log = dev_env("GT_BRIEFLOG") != nullptr;
    if (log && edge) rt_log(0, "brief input %04x -> %d, state %d", edge, (int)c->r[2], (int16_t)mem_r16(0x800B6406));
    if (c->r[2] == 0 && (edge & 0x1000)) {
        mem_w8(0x800B63F0, 4);
        g_brief_back = frame_no();
    }
}

extern "C" void hook_list_input(CPU* c, RecompFunc orig) {
    uint32_t m = c->r[4];
    orig(c);
    if (g_brief_back == ~0ull || m != POST_MENU) return;
    int n = (int8_t)mem_r8(m);
    for (int i = 0; i < n && i < 16; i++) {
        uint32_t str = mem_r32(mem_r32(m + 4) + 8u * (uint32_t)i + 4);
        bool exit = str >= 0x80000000u && str < 0x80200000u;
        for (int k = 0; exit && k < 5; k++) exit = mem_r8(str + (uint32_t)k) == (uint8_t)"Exit"[k];
        if (exit) {
            mem_w8(m + 1, (uint8_t)i);
            c->r[2] = (uint32_t)i;
            return;
        }
    }
}

bool gt_brief_holding() { return g_brief_back != ~0ull; }

// GTMENU is back: Back from the briefing is done. Leaving the test counts a
// day as a test taken does; a test not driven gives it back.
void gt_brief_back_done(uint32_t days_before) {
    if (g_brief_back == ~0ull) return;
    g_brief_back = ~0ull;
    if (days_before && mem_r32(DAYS) == days_before + 1) mem_w32(DAYS, days_before);
}

bool gt_brief_active() {
    // held after Back until GTMENU shows (it goes through the post-test menu)
    if (g_brief_back != ~0ull && frame_no() - g_brief_back < 1200 && !g_brief_shown.title.empty()) return true;
    // the results after the test print "License/B-1" too, but no test name
    return g_brief_seen != ~0ull && frame_no() - g_brief_seen <= 4 && !g_brief_shown.code.empty() &&
           !g_brief_shown.title.empty();
}

bool gt_result_active() { return g_result_seen != ~0ull && frame_no() - g_result_seen <= 4; }

// ---- the licence post-test screen (GTMAIN) ----------------------------------------------
//
// After "Test Results / Press Any Button" GTMAIN shows the test's code and
// name, the class's eight tests with their awards (0x80038ED0 per box) and
// a menu, all from 0x80038FF8. The menu is GTMAIN's general list
// (0x8003B9F8, here called from 0x800393DC): struct +0 count, +1 cursor,
// +4 items, each 8 bytes {type (low 6 bits; 0x40 dimmed), colour, -, -,
// string}. Type 12 is a line, 13 a line after a gap, 8 an empty row that
// 0x80038FF8 fills with "Try Session n" and the name of test n (n - 1 at
// 0x801F3017, the class's test count at 0x801F3019; the arrows show while
// 0x80091B85 != 0). The class is 0x800CB828 (0 B, 1 A, 2 IA), the test
// 0x800CB829; test i's award is 0x800C77C4 + *(0x8008FB78 + class) + i
// (0 none).
namespace {
constexpr uint32_t LIC_CLASS = 0x800CB828u, LIC_TEST = 0x800CB829u, SESSION_TEST = 0x801F3017u,
                   SESSION_COUNT = 0x801F3019u, SESSION_ARROWS = 0x80091B85u, AWARDS = 0x800C77C4u,
                   AWARDS_AT = 0x8008FB78u, RA_POST_MENU = 0x800393DCu,
                   RA_FILE_MENU = 0x800496B8u;   // the memory card file list's list menu
struct PostItem { int type; int colour; bool dim; std::string label; };
struct PostMenu { std::vector<PostItem> items; int cur = 0; };
PostMenu g_post;
uint64_t g_post_seen = ~0ull, g_post_menu_seen = ~0ull, g_other_menu_seen = ~0ull;   // other: a list menu elsewhere
// The car settings menu before a race (Save / Load Settings open the same memory card dialog): when it
// was the last list menu, and the item chosen.
constexpr uint32_t RA_SETTINGS_MENU = 0x80044CA4u;
uint64_t g_settings_menu_seen = ~0ull;
std::string g_settings_item;

std::string ram_str(uint32_t p, int max = 64) {
    std::string t;
    if ((p >> 24) != 0x80) return t;
    for (int k = 0; k < max; k++) {
        uint8_t ch = mem_r8(p + (uint32_t)k);
        if (!ch) break;
        t += (char)ch;
    }
    return t;
}
}  // namespace

namespace {
int post_class() {
    int cl = mem_r8(LIC_CLASS);
    return cl <= 2 ? cl : 0;
}
int post_award(int i) {
    if (i < 0 || i > 7) return 0;
    int a = mem_r8(AWARDS + mem_r8(AWARDS_AT + (uint32_t)post_class()) + (uint32_t)i);
    return a <= 3 ? a : 0;
}
}  // namespace

bool gt_post_active() {
    uint64_t now = frame_no();
    return g_post_seen != ~0ull && g_post_menu_seen != ~0ull && now - g_post_seen <= 4 && now - g_post_menu_seen <= 4 &&
           !g_post.items.empty();
}

extern "C" void hook_gen_menu(CPU* c, RecompFunc orig) {
    {   // debug: GT_MENULOG=1 logs every list menu as it changes (caller, cursor, items)
        static const bool mlog = dev_env("GT_MENULOG") != nullptr;
        static std::string last;
        if (mlog) {
            uint32_t m = c->r[5], it = mem_r32(m + 4);
            int n = (int8_t)mem_r8(m);
            char h[96];
            snprintf(h, sizeof h, "menu ra=%08x m=%08x x=%d y=%d n=%d cur=%d:", c->r[31], m, (int)c->r[6], (int)c->r[7], n, (int8_t)mem_r8(m + 1));
            std::string t = h;
            for (int i = 0; i < n && i < 16; i++) {
                uint32_t e = it + 8u * (uint32_t)i;
                char b2[24];
                snprintf(b2, sizeof b2, " [%02x %02x %02x %02x ", mem_r8(e), mem_r8(e + 1), mem_r8(e + 2), mem_r8(e + 3));
                t += b2 + ram_str(mem_r32(e + 4)) + "]";
            }
            static std::vector<std::string> seen;
            if (t != last && std::find(seen.begin(), seen.end(), t) == seen.end() && seen.size() < 4000) {
                rt_log(0, "%s", t.c_str());
                seen.push_back(t);
            }
            last = t;
        }
    }
    gt_prerace_menu(c->r[31], c->r[5]);
    if (c->r[31] == RA_POST_MENU) {
        uint32_t m = c->r[5];
        int n = (int8_t)mem_r8(m);
        PostMenu pm;
        pm.cur = (int8_t)mem_r8(m + 1);
        uint32_t it = mem_r32(m + 4);
        for (int i = 0; i < n && i < 16; i++) {
            uint32_t e = it + 8u * (uint32_t)i;
            uint8_t t = mem_r8(e);
            pm.items.push_back({t & 0x3F, (int)mem_r8(e + 1), (t & 0x40) != 0, (t & 0x3F) == 8 ? std::string() : ram_str(mem_r32(e + 4))});
        }
        g_post = std::move(pm);
        g_post_menu_seen = frame_no();
    } else if (c->r[31] != RA_FILE_MENU) {   // the memory card's file list is part of the same flow
        g_other_menu_seen = frame_no();
        if (c->r[31] == RA_SETTINGS_MENU) {
            g_settings_menu_seen = g_other_menu_seen;
            uint32_t m = c->r[5];
            int n = (int8_t)mem_r8(m), cur = (int8_t)mem_r8(m + 1);
            if (cur >= 0 && cur < n) g_settings_item = ram_str(mem_r32(mem_r32(m + 4) + 8u * (uint32_t)cur + 4));
        }
    }
    orig(c);
}

extern "C" void hook_post_test(CPU* c, RecompFunc orig) {
    // debug: GT_POST_AWARDS=1,2,3,0,... sets the class's awards (to see what the game draws for each)
    static const char* pa = dev_env("GT_POST_AWARDS");
    if (pa) {
        int cl = mem_r8(LIC_CLASS), i = 0;
        for (const char* q = pa; *q && i < 8 && cl <= 2; i++) {
            mem_w8(AWARDS + mem_r8(AWARDS_AT + (uint32_t)cl) + (uint32_t)i, (uint8_t)atoi(q));
            while (*q && *q != ',') q++;
            if (*q) q++;
        }
    }
    g_post_seen = frame_no();
    int cl = mem_r8(LIC_CLASS), t = mem_r8(LIC_TEST);
    if (cl <= 2 && t <= 7) gt_licence_taken(cl, t);   // the list comes back on it
    orig(c);
}

// ---- Records and the memory card dialog after a test (GTMAIN) ----------------------------
//
// Records (0x800395B4: ot, x, y, alpha, session, list, records): the
// session's eight records at the last argument, 28 bytes each {name (12),
// time in ms (u32)}, empty when the name is; the game shows four at a time
// (trophies: the first gold, the second silver, the rest bronze).
// Save Replay is GTMAIN's memory card dialog (0x8003F66C, state 0x801F24B0):
// its title ("Memory Card 2", printed from 0x8003FFC0), message lines
// and the selected choice's line (0x8004002C), all through 0x8003A874 (most
// by way of 0x80035E08), and a two-choice bar (0x80046B84: struct
// +4 / +8 the labels, +12 the choice).
namespace {
constexpr uint32_t RA_BIG_TEXT_WRAP = 0x80035E2Cu, RA_CARD_TITLE = 0x8003FFC0u, RA_CARD_CHOICE = 0x8004002Cu;
struct CardText { int y; std::string s; };
struct Card {
    std::string title, choice_line;
    std::vector<CardText> lines;
    std::string opt[2];
    int cur = -1;
};
Card g_card_pending, g_card_shown;
uint64_t g_card_frame = ~0ull, g_card_seen = ~0ull, g_records_seen = ~0ull;
struct Record { std::string name; uint32_t ms; };
int g_records_session = 0;
Record g_records[8];

void card_frame() {
    uint64_t now = frame_no();
    if (now == g_card_frame) return;
    if (g_card_frame != ~0ull) g_card_shown = std::move(g_card_pending);
    g_card_pending = Card{};
    g_card_frame = now;
}
}  // namespace

// Only the dialog opened from the post-test menu (Save Replay there): GTMAIN
// also runs it after races, where the screens around it are the game's.
// While it reads or writes the card the game draws nothing for a while:
// the dialog stays up until something else draws.
bool settings_flow() {   // the dialog from CAR SETTINGS (Save / Load Settings)
    return g_settings_menu_seen != ~0ull && g_settings_menu_seen == g_other_menu_seen &&
           (g_post_menu_seen == ~0ull || g_settings_menu_seen > g_post_menu_seen);
}
bool gt_card_active() {
    if (g_card_seen != ~0ull && settings_flow()) {
        uint64_t since = frame_no() - g_card_seen;
        return since <= 4 || (since <= 300 && g_settings_menu_seen < g_card_seen);
    }
    if (g_card_seen == ~0ull || g_post_menu_seen == ~0ull) return false;
    if (g_other_menu_seen != ~0ull && g_other_menu_seen > g_post_menu_seen) return false;
    uint64_t since = frame_no() - g_card_seen;
    if (since <= 4) return true;
    uint64_t later = std::max(g_post_seen == ~0ull ? 0 : g_post_seen, g_records_seen == ~0ull ? 0 : g_records_seen);
    return since <= 300 && later < g_card_seen;   // (front_end.cpp asks only in GTMAIN)
}
bool gt_records_active() { return g_records_seen != ~0ull && frame_no() - g_records_seen <= 4; }

// The memory card's file list (0x80049624, from the dialog): GTMAIN's list
// menu again (struct 0x80092F00: +0 count, +1 cursor), one row per item by
// 0x80048B5C (its 5th argument the item), the card's use below
// (0x80048628: "need 12 sector", "0 files 81/81 sector free"). Its strings
// are taken while it draws, by row.
// The name entry (0x8003C958: ot, keyboard, x, y, alpha): keyboard +0 the
// caret, +4 the name, +12 / +13 the column / row of the key (row 6: END);
// the keys are ASCII 0x20 + 16 * row + column (row 5: 15 keys).
namespace {
constexpr uint32_t FILE_MENU = 0x80092F00u;
struct FileRow { int x; std::string s; };
struct Files {
    std::vector<FileRow> rows[16];
    int row_item[16];
    int nrows = 0;
    std::vector<CardText> info;
    int cur = 0, count = 0;
};
Files g_files_pending, g_files_shown;
uint64_t g_files_frame = ~0ull, g_files_seen = ~0ull, g_kb_seen = ~0ull;
bool g_in_files = false;
int g_file_row = -1;   // the row being drawn (index into rows), -1 outside a row
struct Keyboard { std::string name; int caret = 0, col = 0, row = 0; };
Keyboard g_kb;

void files_frame() {
    uint64_t now = frame_no();
    if (now == g_files_frame) return;
    if (g_files_frame != ~0ull) g_files_shown = std::move(g_files_pending);
    static const bool flog = dev_env("GT_MENULOG") != nullptr;
    if (flog && now % 60 == 0 && g_files_shown.nrows) {
        const Files& f = g_files_shown;
        rt_log(0, "files cur=%d count=%d rows=%d", f.cur, f.count, f.nrows);
        for (int i = 0; i < f.nrows; i++) {
            std::string t;
            for (const FileRow& r : f.rows[i]) t += "[" + std::to_string(r.x) + " " + r.s + "]";
            rt_log(0, "  row item %d: %s", f.row_item[i], t.c_str());
        }
        for (const CardText& t : f.info) rt_log(0, "  info y=%d %s", t.y, t.s.c_str());
    }
    g_files_pending = Files{};
    g_files_frame = now;
}
void files_text(int x, int y, const std::string& s) {
    if (s.empty()) return;
    files_frame();
    Files& f = g_files_pending;
    if (g_file_row >= 0) f.rows[g_file_row].push_back({x, s});
    else if (f.info.size() < 8) f.info.push_back({y, s});
}
uint64_t g_prize_seen = ~0ull;   // (the prize screen, below)
uint64_t seen_at(uint64_t f) { return f == ~0ull ? 0 : f; }
// The licence flow: a licence screen (results, prize, records, the post-test
// menu) since the last other list menu (the dialog runs after races too). After
// a pass the name entry for the record comes before the post-test menu.
bool licence_flow() {
    uint64_t lic = std::max({seen_at(g_post_menu_seen), seen_at(g_prize_seen), seen_at(g_result_seen), seen_at(g_records_seen)});
    return lic != 0 && lic > seen_at(g_other_menu_seen);
}
// The name entry names a replay when the memory card dialog came after the prize / results.
bool kb_replay() { return seen_at(g_card_seen) > std::max(seen_at(g_prize_seen), seen_at(g_result_seen)); }
}  // namespace

bool gt_files_active() { return g_files_seen != ~0ull && frame_no() - g_files_seen <= 4 && (licence_flow() || settings_flow()); }
// (any name entry: the licence record, saved settings / replays, and a race
// record, Arcade or GT Mode, which showed the game's own keys)
bool gt_keyboard_active() { return g_kb_seen != ~0ull && frame_no() - g_kb_seen <= 4; }

extern "C" void hook_card_files(CPU* c, RecompFunc orig) {
    files_frame();
    g_files_seen = frame_no();
    g_files_pending.cur = (int8_t)mem_r8(FILE_MENU + 1);
    g_files_pending.count = (int8_t)mem_r8(FILE_MENU);
    g_in_files = true;
    orig(c);
    g_in_files = false;
}

extern "C" void hook_card_file_row(CPU* c, RecompFunc orig) {
    files_frame();
    Files& f = g_files_pending;
    if (g_in_files && f.nrows < 16) {
        f.row_item[f.nrows] = (int)mem_r32(c->r[29] + 16);
        g_file_row = f.nrows++;
    }
    orig(c);
    g_file_row = -1;
}

extern "C" void hook_card_keyboard(CPU* c, RecompFunc orig) {
    uint32_t kb = c->r[5];
    g_kb.caret = (int8_t)mem_r8(kb);
    g_kb.name = ram_str(mem_r32(kb + 4), 40);
    g_kb.col = (int8_t)mem_r8(kb + 12);
    g_kb.row = (int8_t)mem_r8(kb + 13);
    g_kb_seen = frame_no();
    orig(c);
}

bool g_in_card = false;   // inside the dialog's draw: every string it prints is the dialog's
extern "C" void hook_big_text(CPU* c, RecompFunc orig) {
    {   // debug: GT_MENULOG=1 logs the big strings (caller, x, y) as they change
        static const bool mlog = dev_env("GT_MENULOG") != nullptr;
        static std::string last;
        if (mlog) {
            uint32_t caller = c->r[31] == RA_BIG_TEXT_WRAP ? mem_r32(c->r[29] + 24) : c->r[31];
            char h[200];
            snprintf(h, sizeof h, "big ra=%08x caller=%08x x=%d y=%d '%s'", c->r[31], caller, (int)c->r[5], (int)c->r[6], ram_str(c->r[7], 96).c_str());
            static std::vector<std::string> seen;
            if (last != h && std::find(seen.begin(), seen.end(), std::string(h)) == seen.end() && seen.size() < 4000) {
                rt_log(0, "%s", h);
                seen.push_back(h);
            }
            last = h;
        }
    }
    if (!g_in_files && !g_in_card) {
        uint32_t caller = c->r[31] == RA_BIG_TEXT_WRAP ? mem_r32(c->r[29] + 24) : c->r[31];
        gt_prerace_big(caller, (int)c->r[5], (int)c->r[6], ram_str(c->r[7], 96));
    }
    if (g_in_files) files_text((int)c->r[5], (int)c->r[6], ram_str(c->r[7], 96));
    else if (g_in_card) {
        uint32_t caller = c->r[31] == RA_BIG_TEXT_WRAP ? mem_r32(c->r[29] + 24) : c->r[31];
        card_frame();
        std::string s = ram_str(c->r[7], 96);
        if (caller == RA_CARD_TITLE) g_card_pending.title = s;
        else if (caller == RA_CARD_CHOICE) g_card_pending.choice_line = s;
        else if (g_card_pending.lines.size() < 8 && !s.empty()) g_card_pending.lines.push_back({(int)c->r[6], s});
    }
    orig(c);
}

// The dialog's strings in the small font (gt_hud.cpp's string hook): a value
// such as the number of blocks; the choice bar's labels come from its struct.
bool gt_card_drawing() { return g_in_card || g_in_files; }
void gt_card_string(uint32_t ra, int x, int y, const std::string& s) {
    if (g_in_files) { files_text(x, y, s); return; }
    if (!g_in_card || s.empty() || (ra >= 0x80046B84u && ra < 0x80046E00u)) return;
    card_frame();
    if (g_card_pending.lines.size() < 8) g_card_pending.lines.push_back({y, s});
}

extern "C" void hook_card_dialog(CPU* c, RecompFunc orig) {
    card_frame();
    g_card_seen = frame_no();
    g_in_card = true;
    orig(c);
    g_in_card = false;
}

extern "C" void hook_card_choices(CPU* c, RecompFunc orig) {
    card_frame();
    uint32_t m = c->r[5];
    g_card_pending.opt[0] = ram_str(mem_r32(m + 4));
    g_card_pending.opt[1] = ram_str(mem_r32(m + 8));
    g_card_pending.cur = (int8_t)mem_r8(m + 12);
    if (!g_in_card) gt_prerace_choice(g_card_pending.opt[0], g_card_pending.opt[1], g_card_pending.cur);
    orig(c);
}

extern "C" void hook_records(CPU* c, RecompFunc orig) {
    uint32_t sp = c->r[29], recs = mem_r32(sp + 24);
    g_records_session = (int)mem_r32(sp + 16);
    for (int i = 0; i < 8; i++) {
        uint32_t r = recs + 28u * (uint32_t)i;
        g_records[i].name = ram_str(r, 12);
        g_records[i].ms = mem_r32(r + 12);
    }
    g_records_seen = frame_no();
    orig(c);
}

// ---- the prize after a passed licence test (GTMAIN) --------------------------------------
//
// 0x8003844C (ot, x, y, ?, alpha) shows "GOLD PRIZE!" / "SILVER PRIZE!" /
// "BRONZE PRIZE!" over a spinning 3D GT emblem, then "Press Any Button".
// Its state is at 0x801F300C: +0 the prize string, +4 the award (low 2
// bits: 1 bronze, 2 silver, 3 gold), +0x26 u16 frames shown (the words come
// up at 31, the prompt at 90).
namespace {
constexpr uint32_t PRIZE = 0x801F300Cu;
std::string g_prize_text;
int g_prize_award = 0, g_prize_timer = 0;
}  // namespace

bool gt_prize_active() { return g_prize_seen != ~0ull && frame_no() - g_prize_seen <= 4; }

extern "C" void hook_prize(CPU* c, RecompFunc orig) {
    g_prize_text = ram_str(mem_r32(PRIZE), 40);
    int a = mem_r8(PRIZE + 4) & 3;
    if (g_prize_text.find("GOLD") != std::string::npos) a = 3;
    else if (g_prize_text.find("SILVER") != std::string::npos) a = 2;
    else if (g_prize_text.find("BRONZE") != std::string::npos) a = 1;
    static const bool log = dev_env("GT_BRIEFLOG") != nullptr;
    if (log && g_prize_seen == ~0ull)
        rt_log(0, "prize '%s' award byte %d -> %d", g_prize_text.c_str(), mem_r8(PRIZE + 4), a);
    g_prize_award = a;
    g_prize_timer = (int)mem_r16(PRIZE + 0x26);
    g_prize_seen = frame_no();
    orig(c);
}

// ---- the prize money after a GT mode race (GTMAIN) ----------------------------------------
//
// 0x80034F24 (kind, place, prize, new total, sp16 flags) runs the "prize
// result menu": draw 0x800347D4 (ot, x, y, ?, alpha), input 0x80034438.
// State 0x801D300C: +0 flags (bit 0 a championship's end, bit 1 a car won
// too), +1 kind, +2 s8 place, +4 the prize still to pay in (it counts down
// into the bank), +8 the new total, +0x46 s16 frames shown (title at 54,
// prize row 66, line 78, bank row 90, counting 130, the prompt at 170).
// The car prize after a championship is 0x80034C98 (same state).
namespace {
constexpr uint32_t RPRIZE = 0x801D300Cu;
}  // namespace
RacePrize g_rprize;
uint64_t g_rprize_seen = ~0ull, g_rcar_seen = ~0ull;

bool gt_race_prize_active() { return g_rprize_seen != ~0ull && frame_no() - g_rprize_seen <= 4; }
bool gt_champion_active() { return g_rcar_seen != ~0ull && frame_no() - g_rcar_seen <= 4; }

static void race_prize_read() {
    RacePrize& p = g_rprize;
    p.flags = mem_r8(RPRIZE);
    p.kind = (int8_t)mem_r8(RPRIZE + 1);
    p.place = (int8_t)mem_r8(RPRIZE + 2);
    p.left = (int32_t)mem_r32(RPRIZE + 4);
    p.total = (int32_t)mem_r32(RPRIZE + 8);
    p.timer = (int16_t)mem_r16(RPRIZE + 0x46);
    static const bool log = dev_env("GT_BRIEFLOG") != nullptr;
    static int last_timer = -1000;
    static bool dumped = false;
    if (log && !dumped) {
        dumped = true;
        for (uint32_t a : {0x800BCD40u, 0x800BCD31u, 0x800BCD19u, 0x800BCD69u, 0x800BCC3Cu, 0x800BCD66u, 0x800BCC55u})
            rt_log(0, "race prize str %08x '%s'", a, ram_str(a, 40).c_str());
        for (int i = 0; i < 8; i++) rt_log(0, "race prize place %d '%s'", i, ram_str(mem_r32(0x80091A30u + 4 * i), 40).c_str());
    }
    if (log && (p.timer / 20 != last_timer / 20)) {
        rt_log(0, "race prize flags %x kind %d place %d left %d total %d timer %d step %d frame %llu", p.flags, p.kind, p.place, p.left,
               p.total, p.timer, (int)mem_r32(RPRIZE + 0x14), (unsigned long long)frame_no());
        last_timer = p.timer;
    }
}

extern "C" void hook_race_prize(CPU* c, RecompFunc orig) {
    if (g_rprize_seen == ~0ull || frame_no() - g_rprize_seen > 4) g_rprize.first = (int32_t)mem_r32(RPRIZE + 4);
    race_prize_read();
    g_rprize_seen = frame_no();
    orig(c);
}

// 0x80034F24 itself: only GT_FORCE_RACEPRIZE=prize[,place[,flags[,kind]]] (debug) - a spot race
// pays only a win (the call comes with prize 0 and shows nothing), so a test race
// can show the screen.
extern "C" void hook_race_prize_run(CPU* c, RecompFunc orig) {
    static const char* f = dev_env("GT_FORCE_RACEPRIZE");
    if (f && *f) {
        int money = 0, place = 0, flags = 0, kind = (int)c->r[4];
        sscanf(f, "%d,%d,%d,%d", &money, &place, &flags, &kind);
        c->r[4] = (uint32_t)kind;
        rt_log(0, "race prize call kind %d place %d prize %d total %d flags %x -> forced %d place %d flags %x", (int)c->r[4], (int)c->r[5],
               (int)c->r[6], (int)c->r[7], mem_r32(c->r[29] + 16), money, place, flags);
        c->r[5] = (uint32_t)place;
        c->r[6] = (uint32_t)money;
        c->r[7] += (uint32_t)money;
        mem_w32(c->r[29] + 16, (uint32_t)flags);
    }
    orig(c);
}

// A championship's end, after the bonus money (flags bit 0):
// - 0x80034C98 "Congratulations!" / "You Are The" / "Series Champion!" over a
//   turning 3D trophy (ARCADE2's model); timer s16 state +0x28: the lines at
//   30 / 42, "Press Any Button" from 90.
// - with a car won (flags bit 1) then 0x8003CD18 "You Have a New Car!" /
//   "Check Your Garage"; its state *(0x800B533C) (= state +0x1C): +0 s8
//   timer (stops at 60, the prompt from then), +9 kind (1 = "Bonus Item
//   Acquired!", no second line).
// The car: 0x80022DA4 picks one of the championship's prize cars at random
// (codes as "a-emn", the HD pictures' names) and puts it into the garage
// with 0x8001EE20 (code) -> 0 when the garage is full; only then bit 1.
// Debug: GT_FORCE_PRIZECAR=code stands in for the car (with
// GT_FORCE_RACEPRIZE=money,place,3,1 both screens follow a spot race's prize).
std::string g_prize_car;
int g_champ_timer = 0, g_newcar_timer = 0, g_newcar_kind = 0;
uint64_t g_newcar_seen = ~0ull;

bool gt_new_car_active() { return g_newcar_seen != ~0ull && frame_no() - g_newcar_seen <= 4; }

extern "C" void hook_prize_car_add(CPU* c, RecompFunc orig) {
    std::string code = ram_str(c->r[4], 8);
    uint32_t ra = c->r[31];
    orig(c);
    if (ra == 0x80022EA8u && c->r[2] != 0) g_prize_car = code;
}

extern "C" void hook_champion(CPU* c, RecompFunc orig) {
    race_prize_read();
    g_champ_timer = (int16_t)mem_r16(RPRIZE + 0x28);
    g_rcar_seen = frame_no();
    orig(c);
}

extern "C" void hook_new_car(CPU* c, RecompFunc orig) {
    static const char* force = dev_env("GT_FORCE_PRIZECAR");
    if (force && *force) g_prize_car = force;
    uint32_t st = mem_r32(0x800B533Cu);
    if (st >= 0x80010000u && st < 0x80200000u) {
        g_newcar_timer = (int8_t)mem_r8(st);
        g_newcar_kind = (int8_t)mem_r8(st + 9);
    }
    g_newcar_seen = frame_no();
    orig(c);
}

// GTMAIN's car names by code: codes 6 bytes each at *(0x800C0C44) + 32 (by
// id), names *(0x800C0C4C) as length-prefixed strings (by id; a race car's
// starts with 0x7F).
static std::string gtmain_car_name(const std::string& code) {
    uint32_t cb = mem_r32(0x800C0C44u), nb = mem_r32(0x800C0C4Cu);
    auto ok = [](uint32_t p) { return p >= 0x80010000u && p < 0x80200000u; };
    if (!ok(cb) || !ok(nb) || code.size() != 5) return "";
    for (int id = 0; id < 344; id++) {
        uint32_t r = cb + 32 + 6u * (uint32_t)id;
        int k = 0;
        while (k < 5 && mem_r8(r + (uint32_t)k) == (uint8_t)code[k]) k++;
        if (k < 5) continue;
        uint32_t p = nb;
        for (int i = 0; i < id; i++) p += mem_r8(p) + 1u;
        std::string s;
        for (int i = 1, n = mem_r8(p); i <= n; i++) {
            char ch = (char)mem_r8(p + (uint32_t)i);
            if (!ch) break;
            if (ch >= ' ' && ch < 0x7F) s += ch;
        }
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }
    return "";
}

#ifdef GT_HEADLESS_ONLY
void gt_prize_build(FeCanvas&) {}
void gt_race_prize_build(FeCanvas&) {}
void gt_champion_build(FeCanvas&) {}
void gt_new_car_build(FeCanvas&) {}
void gt_screen_build(FeCanvas&) {}
void gt_brief_build(FeCanvas&) {}
void gt_result_build(FeCanvas&) {}
void gt_post_build(FeCanvas&) {}
void gt_records_build(FeCanvas&) {}
void gt_card_build(FeCanvas&) {}
void gt_files_build(FeCanvas&) {}
void gt_keyboard_build(FeCanvas&) {}
#else
using namespace fe;

namespace {

struct Btn { float x0, y0, x1, y1; };
int btn_count() {
    int n = (int)mem_r32(LOC_COUNT);
    return n >= 0 && n <= 32 ? n : 0;
}
Btn btn(int i) {
    uint32_t t = mem_r32(LOC_TABLE) + 8u * (uint32_t)i;
    float x = mem_r16(t), y = mem_r16(t + 2), w = mem_r16(t + 4), h = mem_r16(t + 6);
    return {x, y, x + w, y + h};
}
int cursor() { return (int)mem_r32(LOC_CUR); }

// The pointer and its shadow (32 x 32 sprites where the game's pointer is).
bool is_pointer(const FeSprite& p) {
    float ax = (float)(int32_t)mem_r32(ARROW_X), ay = (float)(int32_t)mem_r32(ARROW_Y);
    return p.w <= 32 && p.h <= 32 && std::fabs(p.x0 - ax) <= 6 && std::fabs(p.y0 - ay) <= 6;
}
// A small picture of the game's own (not the screen's picture tiles, a letter or the pointer).
bool is_small_picture(const FeSprite& p) {
    if (p.w >= 128 || p.h >= 128 || p.x1 - p.x0 < 2) return false;
    if (p.w <= 32 && p.h <= 32 && fe_glyph_char(p.u, p.v, p.w, p.h)) return false;
    return !is_pointer(p);
}

const uint32_t LIC_BLUE = rgba(28, 92, 214), LIC_BLUE_D = rgba(12, 44, 120), LIC_RED = rgba(220, 36, 40),
               LIC_RED_D = rgba(130, 14, 20), GOLD = rgba(255, 186, 0);

// ---- shared parts (Purist High-Res GT1 Design System) -------------------------------

// Authentic GT1 bottom telemetry bar: full-width horizontal silver rule, then
// Day, amber Cr disc + yellow-gold credits, and amber My Car badge + active car.
void status(FeCanvas& c, bool car_line = true) {
    float u = c.u, x0 = c.X0 + 88 * u, x1 = c.X1 - 88 * u;
    c.rect(x0, 954 * u, x1, 956.5f * u, GT_RULE, GT_RULE);
    float cy = 1016 * u;
    // Day
    c.text("Day", x0 + 6 * u, cy, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
    std::string day_s = std::to_string(mem_r32(DAYS));
    float dw = c.text(day_s, x0 + 82 * u, cy, 26 * u, WHITE, WHITE, -1, 1);

    // Amber Cr coin disc + yellow-gold tabular credits
    float cr_cx = x0 + 82 * u + std::max(dw, 44 * u) + 54 * u, cr_r = 23 * u;
    c.disc(cr_cx, cy, cr_r, GT_AMBER, GT_AMBER);
    c.layer();
    c.text("Cr", cr_cx - 1 * u, cy, 22 * u, GT_BLACK, GT_BLACK, 0, 0);
    std::string cr = fe_credits_text(mem_r32(CREDITS));
    if (cr.size() > 4 && cr.compare(cr.size() - 4, 4, " Cr.") == 0) cr.erase(cr.size() - 4);
    float cw = c.text(cr, cr_cx + cr_r + 16 * u, cy, 28 * u, GT_CREDITS, GT_CREDITS, -1, 1);

    if (!car_line) return;
    // Amber My Car pill badge + current garage car
    float bx0 = cr_cx + cr_r + 16 * u + std::max(cw, 170 * u) + 48 * u, bx1 = bx0 + 110 * u;
    c.rrect(bx0, cy - 19 * u, bx1, cy + 19 * u, 5 * u, GT_AMBER, GT_AMBER);
    c.layer();
    c.text("My Car", (bx0 + bx1) * 0.5f - 1 * u, cy, 20 * u, GT_BLACK, GT_BLACK, 0, 0);
    FeGtCar car = fe_gt_current_car();
    if (car.ok) {
        float tx = bx1 + 20 * u;
        if (car.logo) {
            c.logo(car.logo, tx + 16 * u, cy, 32 * u);
            tx += 42 * u;
        }
        c.layer();
        std::string nm = fe_upper(car.name);
        float cap = 21 * u, avail = std::max(140.0f * u, (c.X1 - 800.0f * u) - tx), nw = c.text_w(nm, cap, 1);
        if (nw > avail && nw > 0.0f) cap *= avail / nw;
        c.text(nm, tx, cy, cap, GT_RULE, GT_RULE, -1, 1);
    }
}

// High-res vector icons for GT1's left navigation rail and utility actions.
enum Icon { I_EXIT, I_MAP, I_RACE, I_HOME, I_SAVE, I_WASH, I_GO };
void icon(FeCanvas& c, Icon k, float cx, float cy, float r, uint32_t col) {
    float u = r / 30.0f;
    switch (k) {
    case I_EXIT: {
        c.ring(cx, cy, r, 5.2f * u, col);
        c.text("EXIT", cx, cy, 13.5f * u, col, col, 0, 1);
        break;
    }
    case I_MAP: {   // GT1's iconic 2x2 asymmetric city-block grid inside a rounded amber square
        float hs = 30 * u, rad = 8 * u, sw = 4.2f * u;
        c.rrect(cx - hs, cy - hs, cx + hs, cy + hs, rad, GT_BLACK, GT_BLACK);
        c.rrect_line(cx - hs, cy - hs, cx + hs, cy + hs, rad, sw, col);
        float pad = 8.5f * u, g = 3.6f * u;
        // Top-left, top-right, and bottom-left solid amber city blocks; bottom-right open avenue block
        c.rect(cx - hs + pad, cy - hs + pad, cx - g * 0.5f, cy - g * 0.5f, col, col);
        c.rect(cx + g * 0.5f, cy - hs + pad, cx + hs - pad, cy - g * 0.5f, col, col);
        c.rect(cx - hs + pad, cy + g * 0.5f, cx - g * 0.5f, cy + hs - pad, col, col);
        break;
    }
    case I_RACE: {   // GT1's iconic 4x4 chequered flag rounded square
        float hs = 30 * u, rad = 8 * u, sw = 3.6f * u;
        c.rrect(cx - hs, cy - hs, cx + hs, cy + hs, rad, GT_BLACK, GT_BLACK);
        float in = hs - 5 * u, cell = (in * 2.0f) / 4.0f, x0 = cx - in, y0 = cy - in;
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++)
                if ((i + j) % 2 == 0)
                    c.rect(x0 + i * cell, y0 + j * cell, x0 + (i + 1) * cell, y0 + (j + 1) * cell, col, col);
        c.rrect_line(cx - hs, cy - hs, cx + hs, cy + hs, rad, sw, col);
        break;
    }
    case I_HOME: {   // GT1's solid amber rounded square with pure-black house silhouette cutout
        float hs = 30 * u, rad = 8 * u;
        c.rrect(cx - hs, cy - hs, cx + hs, cy + hs, rad, col, col);
        // Pitched black roof + black walls + vertical amber centre doorway pillar
        c.quad(cx, cy - 21 * u, cx + 23 * u, cy - 1 * u, cx - 23 * u, cy - 1 * u, cx, cy - 21 * u, GT_BLACK, GT_BLACK, 0.8f);
        c.rect(cx - 14.5f * u, cy - 2 * u, cx + 14.5f * u, cy + 21 * u, GT_BLACK, GT_BLACK);
        c.rect(cx - 2.4f * u, cy + 5 * u, cx + 2.4f * u, cy + 21 * u, col, col);
        break;
    }
    case I_SAVE: {   // GT1's memory card square
        float hs = 30 * u, rad = 8 * u, sw = 4.0f * u;
        c.rrect(cx - hs, cy - hs, cx + hs, cy + hs, rad, GT_BLACK, GT_BLACK);
        c.rrect_line(cx - hs, cy - hs, cx + hs, cy + hs, rad, sw, col);
        c.quad(cx, cy - 20 * u, cx + 7 * u, cy - 13 * u, cx - 7 * u, cy - 13 * u, cx, cy - 20 * u, col, col);
        c.rrect(cx - 16 * u, cy - 8 * u, cx + 16 * u, cy + 16 * u, 3 * u, col, col);
        break;
    }
    case I_WASH: {
        auto drop = [&](float x, float y, float s) {
            c.quad(x, y - s * 1.7f, x + s * 0.8f, y - s * 0.3f, x - s * 0.8f, y - s * 0.3f, x, y - s * 1.7f, col, col);
            c.disc(x, y, s, col, col);
        };
        drop(cx - 7 * u, cy + 2 * u, 9 * u);
        drop(cx + 10 * u, cy - 6 * u, 6 * u);
        drop(cx + 9 * u, cy + 12 * u, 4.5f * u);
        break;
    }
    case I_GO: {
        c.quad(cx - 9 * u, cy - 15 * u, cx + 16 * u, cy, cx - 9 * u, cy + 15 * u, cx - 9 * u, cy - 15 * u, col, col);
        break;
    }
    }
}

const char* kRailName[4] = {"EXIT", "TOWN MAP", "GO RACE", "MY HOME"};
struct RailTag { const char* name; float x, y; };
RailTag g_rail_tag = {nullptr, 0, 0};

// Authentic GT1 left vector rail: hollow amber EXIT circle at the top, followed
// by the rounded-square amber vector pictograms down the left margin.
void rail(FeCanvas& c, int first, bool shortcuts) {
    float u = c.u, cx = c.X0 + 136 * u;
    int cur = gt_lic_cursor(mem_r32(SCR_ID) & 0xFFFF);
    // 0: EXIT ring
    {
        float cy = 194 * u, r = 45 * u;
        bool sel = cur == first;
        if (sel) {
            c.ring(cx, cy, r + 8 * u, 2.2f * u, GT_AMBER_HI);
            c.disc(cx, cy, r, GT_AMBER_HI, GT_AMBER_HI);
            c.layer();
            c.text("EXIT", cx, cy, 19 * u, GT_BLACK, GT_BLACK, 0, 1);
            g_rail_tag = {kRailName[0], cx + r + 10 * u, cy};
        } else {
            c.disc(cx, cy, r, GT_BLACK, GT_BLACK);
            c.ring(cx, cy, r, 5.5f * u, GT_AMBER);
            c.layer();
            c.text("EXIT", cx, cy, 19 * u, GT_AMBER, GT_AMBER, 0, 1);
        }
    }
    if (!shortcuts) return;
    // 1..3: Town Map, Go Race, My Home rounded-square vector tiles
    float y = 312 * u;
    for (int i = 1; i < 4; i++, y += 88 * u) {
        bool sel = cur == first + i;
        uint32_t col = sel ? GT_AMBER_HI : GT_AMBER;
        if (sel) {
            float hs = 39 * u;
            c.rrect_line(cx - hs, y - hs, cx + hs, y + hs, 12 * u, 2.4f * u, GT_AMBER_HI);
            g_rail_tag = {kRailName[i], cx + 42 * u, y};
        }
        icon(c, (Icon)i, cx, y, 32 * u, col);
        c.layer();
    }
}

// Authentic GT1 wide geometric motorsport license emblems (B on royal blue,
// A on crimson red, International A silver-on-black framed in crimson red).
void lic_badge(FeCanvas& c, int cls, float cx, float cy, float s, bool dim = false) {
    float hw = s * 0.62f, hh = s * 0.43f, rad = s * 0.13f;
    uint32_t a = dim ? 145 : 255;
    auto A = [&](uint32_t col) { return (col & 0x00FFFFFFu) | (a << 24); };
    const uint32_t blue = A(rgba(14, 78, 150)), red = A(rgba(196, 18, 42)),
                   silver_b = A(rgba(178, 186, 196)), silver_a = A(rgba(232, 234, 238)),
                   black = A(GT_BLACK);

    auto draw_wide_A = [&](float ay, float sc, uint32_t ink) {
        float lx0 = cx - hw * 0.78f * sc, lx1 = cx - hw * 0.34f * sc;
        float tx0 = cx + hw * 0.12f * sc, rx1 = cx + hw * 0.66f * sc, rx0 = cx + hw * 0.30f * sc;
        float ty = ay - hh * 0.72f * sc, by = ay + hh * 0.72f * sc;
        c.quad(tx0, ty, rx1, ty, lx1, by, lx0, by, ink, ink, 0.7f);
        c.rect(rx0, ty, rx1, by, ink, ink);
        c.rect(cx - hw * 0.24f * sc, ay + hh * 0.04f * sc, rx1, ay + hh * 0.34f * sc, ink, ink);
    };

    if (cls == 2) {
        c.rrect(cx - hw, cy - hh, cx + hw, cy + hh, rad, black, black);
        c.rrect_line(cx - hw, cy - hh, cx + hw, cy + hh, rad, std::max(1.8f, s * 0.062f), red);
        draw_wide_A(cy + hh * 0.02f, 0.96f, silver_a);
    } else if (cls == 1) {
        c.rrect(cx - hw, cy - hh, cx + hw, cy + hh, rad, red, red);
        draw_wide_A(cy + hh * 0.02f, 0.96f, silver_a);
    } else {
        c.rrect(cx - hw, cy - hh, cx + hw, cy + hh, rad, blue, blue);
        // Authentic GT1 open-top geometric 'B' (licence_original.jpg):
        // open upper-left slot, rounded upper-right lobe, full middle bar, enclosed lower loop with diagonal inner rib
        float x0 = cx - hw * 0.68f, xr = cx + hw * 0.68f;
        float y0 = cy - hh * 0.68f, y1 = cy + hh * 0.68f, bh = hh * 0.28f;
        // Upper loop (open on left)
        c.rrect(x0, y0, xr, cy + bh * 0.46f, bh * 0.95f, silver_b, silver_b);
        c.rect(x0 - 2, y0 + bh, cx + hw * 0.28f, cy - bh * 0.46f, blue, blue);
        // Lower loop (closed on left, angled inner counter)
        c.rrect(x0, cy - bh * 0.46f, xr, y1, bh * 0.95f, silver_b, silver_b);
        c.rect(x0, cy - bh * 0.46f, x0 + hw * 0.34f, y1, silver_b, silver_b);
        c.quad(x0 + hw * 0.32f, cy + bh * 0.48f, cx + hw * 0.28f, cy + bh * 0.48f,
               cx + hw * 0.28f, y1 - bh, x0 + hw * 0.32f, y1 - bh, blue, blue);
        // Crisp horizontal indent notch on the right waist between upper and lower lobes
        c.quad(xr - hw * 0.28f, cy, xr + 2, cy - bh * 0.52f, xr + 2, cy + bh * 0.52f, xr - hw * 0.28f, cy, blue, blue);
    }
}

struct LicClass { const char* name; const char* tag; const char* desc; const char* tests[8]; char code; };
const LicClass kLic[3] = {
    {"B-CLASS LICENSE", "B", "Starting, stopping and the basics of cornering. The first license: every race needs one.",
     {"Starting and stopping 1", "Starting and stopping 2", "Basics of cornering 1", "Basics of cornering 2",
      "Basics of cornering 3", "Basics of multiple cornering 1", "Basics of multiple cornering 2", "B-Class License final test"},
     'B'},
    {"A-CLASS LICENSE", "A", "Practical cornering, runs through several corners in a row and advanced techniques.",
     {"Practical cornering 1", "Practical cornering 2", "Practical cornering 3", "Handling multiple corners 1",
      "Handling multiple corners 2", "Handling multiple corners 3", "Advanced techniques", "A-Class License final test"},
     'A'},
    {"INTERNATIONAL A-CLASS LICENSE", "IA", "A time trial on each of seven circuits, then the final test: the license for the top races.",
     {"High Speed Ring time trial", "SS Route 5 time trial", "Grand Valley time trial", "Deep Forest time trial",
      "Autumn Ring time trial", "Trial Mountain time trial", "SS Route 11 time trial", "IA-Class License final test"},
     'I'},
};

// Purist High-Res GT1 Simulation Mode Shell: pure pitch-black background,
// upright bold Helvetica section / page header above a crisp silver hairline,
// and the bottom Day / Cr / My Car telemetry rule.
void frame(FeCanvas& c, const char* /*art*/, float /*dim*/, const std::string& crumb, const std::string& title) {
    c.brand = "GRAN TURISMO  SIMULATION";
    float u = c.u, x0 = c.X0 + 88 * u, x1 = c.X1 - 88 * u;
    c.rect(0, 0, c.W, c.H, GT_BLACK, GT_BLACK);

    std::string left = fe_upper(crumb), right = fe_upper(title);
    const std::string pfx = "SIMULATION MODE  /  ";
    if (left.compare(0, pfx.size(), pfx) == 0) left.erase(0, pfx.size());
    if (left == "DEALER") {
        left = right;
        right = "MAIN";
    } else if (left == right) {
        if (left == "MY HOME" || left == "MACHINE TEST" || left == "CAR WASH") right = "MAIN";
        else if (left == "GO RACE") right = "GRAN TURISMO FOUNDATION";
    } else if (left == "LICENSE CENTER" && right == "LICENSE") {
        right = "MAIN";
    } else {
        size_t sep = left.find("  /  ");
        if (sep != std::string::npos) {
            std::string sub = left.substr(sep + 5);
            left.erase(sep);
            if (sub != right) right = sub + "/" + right;
        }
    }

    float lw = c.text(left, x0, 56 * u, 33 * u, GT_RULE, GT_RULE, -1, 1);
    float rcap = 33 * u, ravail = std::max(200.0f * u, (x1 - x0) - lw - 48.0f * u), rw = c.text_w(right, rcap, 1);
    if (rw > ravail && rw > 0.0f) rcap *= ravail / rw;
    c.text(right, x1, 56 * u, rcap, WHITE, WHITE, 1, 1);
    c.rect(x0, 96 * u, x1, 98.5f * u, GT_RULE, GT_RULE);
    status(c);
}

// ---- licence classes ----------------------------------------------------------------

// A test's award as GTMENU keeps it (the test lists): 0x8009E444 + 8 * class + test
// (0 none, 1 bronze, 2 silver, 3 gold; GTMAIN's copy is 0x800C77C4).
int menu_award(int cls, int test) {
    int a = mem_r8(0x8009E444u + 8u * (uint32_t)std::clamp(cls, 0, 2) + (uint32_t)std::clamp(test, 0, 7));
    return a <= 3 ? a : 0;
}

// ---- an HD trophy ------------------------------------------------------------------------
//
// Sculpted high-resolution metallic GT1 trophy modelled after Gran Turismo's original
// trophy art (system.tim / ARCADE2): straight-on heroic elevation with recessed burnished
// crown bevel, projecting rim torus, deep full-bellied urn chalice with broad studio
// softbox reflection, classical S-volute scroll handles with inner spiral bosses, turned
// baluster stem with prominent equatorial knop, flared dome foot, and heavy stepped plinth.
struct Metal { float d[3], m[3], l[3], s[3]; };
const Metal kMetal[5] = {
    {{18, 20, 26}, {50, 55, 66},   {104, 112, 130}, {158, 166, 186}},   // 0: unearned dark pewter/gunmetal
    {{46, 15, 6},  {162, 80, 38},  {238, 154, 98},  {255, 234, 210}},   // 1: cast bronze
    {{34, 38, 48}, {146, 154, 170},{234, 240, 250}, {255, 255, 255}},   // 2: sterling silver
    {{52, 22, 2},  {198, 128, 8},  {255, 212, 52},  {255, 252, 214}},   // 3: 24k championship gold
    {{50, 6, 6},   {186, 30, 18},  {248, 94, 56},   {255, 216, 188}},   // 4: Sunday Cup ruby-crimson metal
};

uint32_t metal_col(int a, float nx, float ny, int alpha, float k = 1.0f) {
    const Metal& m = kMetal[std::clamp(a, 0, 4)];
    nx = std::clamp(nx, -1.0f, 1.0f);
    ny = std::clamp(ny, -0.92f, 0.92f);
    float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx) * std::max(0.08f, 1.0f - ny * ny));
    // Studio softbox key light from front-upper-left (broad shield reflection across bowl face)
    float nl = std::max(0.0f, nx * -0.32f + ny * -0.34f + nz * 0.884f);
    float soft = std::pow(nl, 2.4f);
    float hot = std::clamp((nl - 0.80f) / 0.17f, 0.0f, 1.0f);
    hot = hot * hot * (3.0f - 2.0f * hot);
    float spark = std::pow(nl, 24.0f);
    // High-contrast dark studio horizon reflection band on right-of-centre + crisp Fresnel rims
    float dark_band = 0.56f * std::exp(-((nx - 0.48f) / 0.23f) * ((nx - 0.48f) / 0.23f));
    float rim_l = 0.36f * std::pow(std::max(0.0f, -nx), 4.0f);
    float rim_r = 0.54f * std::pow(std::max(0.0f, nx), 4.2f);
    float sky_up = std::max(0.0f, -ny) * 0.24f;
    float ground_dn = std::max(0.0f, ny) * 0.32f;

    float tone = std::clamp((0.14f + 0.88f * soft + sky_up - dark_band - ground_dn + rim_l + rim_r) * k, 0.0f, 1.25f);
    float spec = (0.62f * hot + 0.52f * spark) * (a ? 1.0f : 0.38f) * std::clamp(k, 0.3f, 1.15f);

    int o[3];
    for (int i = 0; i < 3; i++) {
        float x;
        if (tone < 0.45f) {
            float u = tone / 0.45f;
            x = m.d[i] + (m.m[i] - m.d[i]) * u;
        } else {
            float u = std::min(1.0f, (tone - 0.45f) / 0.55f);
            x = m.m[i] + (m.l[i] - m.m[i]) * u;
        }
        x += (m.s[i] - x) * std::clamp(spec, 0.0f, 1.0f);
        o[i] = (int)std::clamp(x, 0.0f, 255.0f);
    }
    return rgba(o[0], o[1], o[2], alpha);
}

struct TrophyMesh {
    std::vector<float> pts;
    std::vector<uint32_t> cols;
    void quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, uint32_t c0, uint32_t c1) {
        pts.insert(pts.end(), {ax, ay, bx, by, cx, cy, dx, dy});
        cols.push_back(c0);
        cols.push_back(c1);
    }
};

template <class FW, class FNY>
void metal_lathe(TrophyMesh& c, int a, float cx, float y0, float y1, FW w_fn, FNY ny_fn, int cols, int rows, int alpha,
                 float e = 0.052f, float k = 1.0f, int flutes = 0) {
    const float pi = 3.14159265f;
    for (int j = 0; j < rows; j++) {
        float t0 = (float)j / rows, t1 = (float)(j + 1) / rows;
        float ya = y0 + (y1 - y0) * t0, yb = y0 + (y1 - y0) * t1;
        float wa = w_fn(t0), wb = w_fn(t1);
        float nya = ny_fn(t0), nyb = ny_fn(t1);
        for (int i = 0; i < cols; i++) {
            float a0 = pi * i / cols, a1 = pi * (i + 1) / cols, am = pi * (i + 0.5f) / cols;
            float n0 = -std::cos(a0), n1 = -std::cos(a1), nm = -std::cos(am);
            float s0 = std::sin(a0), s1 = std::sin(a1);
            float nxa = nm, nxb = nm;
            if (flutes > 0) {
                float fa = std::clamp((t0 - 0.58f) / 0.34f, 0.0f, 1.0f);
                float fb = std::clamp((t1 - 0.58f) / 0.34f, 0.0f, 1.0f);
                float rip = std::sin(am * (float)flutes) * 0.22f;
                nxa = std::clamp(nm + rip * fa, -1.0f, 1.0f);
                nxb = std::clamp(nm + rip * fb, -1.0f, 1.0f);
            }
            c.quad(cx + n0 * wa, ya + e * wa * s0, cx + n1 * wa, ya + e * wa * s1,
                   cx + n1 * wb, yb + e * wb * s1, cx + n0 * wb, yb + e * wb * s0,
                   metal_col(a, nxa, nya, alpha, k), metal_col(a, nxb, nyb, alpha, k));
        }
    }
}

void metal_ribbon_spline(TrophyMesh& c, int a, int side, const float (*ctrl)[3], int nctrl, int seg_steps, int alpha, float k_scale = 1.0f) {
    struct Pt { float x, y, w; };
    std::vector<Pt> sp;
    sp.reserve((size_t)(nctrl - 1) * seg_steps + 1);
    auto get = [&](int idx) -> Pt {
        idx = std::clamp(idx, 0, nctrl - 1);
        return {side * ctrl[idx][0], ctrl[idx][1], ctrl[idx][2]};
    };
    for (int i = 0; i < nctrl - 1; i++) {
        Pt p0 = get(i - 1), p1 = get(i), p2 = get(i + 1), p3 = get(i + 2);
        int st = (i == nctrl - 2) ? seg_steps : seg_steps - 1;
        for (int j = 0; j <= st; j++) {
            float t = (float)j / seg_steps, t2 = t * t, t3 = t2 * t;
            auto cr = [&](float v0, float v1, float v2, float v3) {
                return 0.5f * ((2.0f * v1) + (-v0 + v2) * t + (2.0f * v0 - 5.0f * v1 + 4.0f * v2 - v3) * t2 +
                               (-v0 + 3.0f * v1 - 3.0f * v2 + v3) * t3);
            };
            sp.push_back({cr(p0.x, p1.x, p2.x, p3.x), cr(p0.y, p1.y, p2.y, p3.y), cr(p0.w, p1.w, p2.w, p3.w)});
        }
    }
    int n = (int)sp.size() - 1;
    if (n < 2) return;
    std::vector<float> nx(n + 1), ny(n + 1);
    for (int i = 0; i <= n; i++) {
        int i0 = std::max(0, i - 1), i1 = std::min(n, i + 1);
        float dx = sp[i1].x - sp[i0].x, dy = sp[i1].y - sp[i0].y, l = std::sqrt(dx * dx + dy * dy);
        nx[i] = l > 0 ? -dy / l : 0;
        ny[i] = l > 0 ? dx / l : 0;
        if (side > 0) { nx[i] = -nx[i]; ny[i] = -ny[i]; }   // positive normal points outward from cup
    }
    static const float off[7] = {-1.0f, -0.66f, -0.30f, 0.08f, 0.44f, 0.76f, 1.0f};
    for (int bnd = 0; bnd < 6; bnd++) {
        float e0 = off[bnd], e1 = off[bnd + 1], mid = (e0 + e1) * 0.5f;
        for (int i = 0; i < n; i++) {
            float mx = (nx[i] + nx[i + 1]) * 0.5f, my = (ny[i] + ny[i + 1]) * 0.5f;
            // Cylindrical 3D tube normal rotated across ribbon cross-section (with warm metallic bounce so welds never go pitch-black)
            float tube_nx = std::clamp(mx * mid * 0.72f - 0.16f * (1.0f - std::abs(mid)), -1.0f, 1.0f);
            float tube_ny = std::clamp(my * mid * 0.72f - 0.24f * (1.0f - mid * mid), -0.9f, 0.9f);
            uint32_t c0 = metal_col(a, tube_nx, tube_ny, alpha, k_scale);
            float ax = sp[i].x + nx[i] * sp[i].w * e0, ay = sp[i].y + ny[i] * sp[i].w * e0;
            float bx = sp[i].x + nx[i] * sp[i].w * e1, by = sp[i].y + ny[i] * sp[i].w * e1;
            float cx1 = sp[i + 1].x + nx[i + 1] * sp[i + 1].w * e1, cy1 = sp[i + 1].y + ny[i + 1] * sp[i + 1].w * e1;
            float dx1 = sp[i + 1].x + nx[i + 1] * sp[i + 1].w * e0, dy1 = sp[i + 1].y + ny[i + 1] * sp[i + 1].w * e0;
            c.quad(ax, ay, bx, by, cx1, cy1, dx1, dy1, c0, c0);
        }
    }
}

void trophy_mesh(TrophyMesh& c, int a, float s, int alpha) {
    const float pi = 3.14159265f, E = 0.048f, cx = 0.0f;
    int cols = std::clamp((int)(s * 0.36f), 20, 128);
    int rows = std::clamp((int)(s * 0.09f), 6, 24);
    int flutes = s >= 110.0f ? 13 : 0;
    bool grand_plinth = s >= 180.0f;
    float y_off = grand_plinth ? -0.055f * s : 0.0f;

    // 1. Classical S-volute scroll handles welded seamlessly into upper shoulder & lower chalice wall,
    //    with a continuous inward Baroque spiral curl terminating in a spherical boss pearl (system.tim)
    const float main_handle[9][3] = {
        {0.235f * s, y_off - 0.298f * s, 0.027f * s},
        {0.348f * s, y_off - 0.372f * s, 0.029f * s},
        {0.450f * s, y_off - 0.322f * s, 0.032f * s},
        {0.468f * s, y_off - 0.214f * s, 0.030f * s},
        {0.410f * s, y_off - 0.102f * s, 0.026f * s},
        {0.322f * s, y_off - 0.008f * s, 0.023f * s},
        {0.232f * s, y_off + 0.034f * s, 0.024f * s},
        {0.162f * s, y_off + 0.022f * s, 0.022f * s},
        {0.105f * s, y_off + 0.004f * s, 0.020f * s},
    };
    const float inner_volute[6][3] = {
        {0.245f * s, y_off - 0.236f * s, 0.019f * s},
        {0.308f * s, y_off - 0.224f * s, 0.020f * s},
        {0.372f * s, y_off - 0.228f * s, 0.021f * s},
        {0.398f * s, y_off - 0.264f * s, 0.020f * s},
        {0.376f * s, y_off - 0.292f * s, 0.019f * s},
        {0.350f * s, y_off - 0.274f * s, 0.018f * s},
    };
    int hsteps = std::clamp((int)(s * 0.07f), 5, 14);
    for (int side : {-1, 1}) {
        metal_ribbon_spline(c, a, side, inner_volute, 6, hsteps, alpha, 0.92f);
        metal_ribbon_spline(c, a, side, main_handle, 9, hsteps, alpha, 1.04f);
        auto pearl = [&](float px, float py, float pr) {
            int pn = std::clamp((int)(pr * 1.5f), 8, 22);
            metal_lathe(c, a, px, py - pr, py + pr,
                        [&](float t) { float u = 2.0f * t - 1.0f; return pr * std::sqrt(std::max(0.02f, 1.0f - u * u)); },
                        [&](float t) { return (2.0f * t - 1.0f) * 0.85f; }, pn, std::max(4, pn / 2), alpha, 0.02f, 1.08f);
        };
        pearl(side * 0.350f * s, y_off - 0.272f * s, 0.024f * s);
        pearl(side * 0.214f * s, y_off + 0.028f * s, 0.021f * s);
    }

    // 2. Optional Grand Polished Black-Onyx & Gold-Plaque Championship Pedestal (s >= 180 showcase screens)
    if (grand_plinth) {
        auto onyx_col = [&](float nx, float ny, float k) {
            nx = std::clamp(nx, -1.0f, 1.0f);
            float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx));
            float nl = std::max(0.0f, nx * -0.34f + ny * -0.32f + nz * 0.88f);
            float sheen = std::pow(nl, 5.0f) * 0.65f + std::pow(nl, 28.0f) * 0.85f;
            float rim = 0.28f * std::pow(std::max(0.0f, std::abs(nx)), 4.0f);
            float v = std::clamp((0.08f + sheen + rim) * k, 0.0f, 1.0f);
            int r = (int)(10 + 135 * v), g = (int)(10 + 132 * v), b = (int)(12 + 138 * v);
            return rgba(std::min(255, r), std::min(255, g), std::min(255, b), alpha);
        };
        auto onyx_lathe = [&](float y0, float y1, auto wf, float ny, int rws, float k) {
            for (int j = 0; j < rws; j++) {
                float t0 = (float)j / rws, t1 = (float)(j + 1) / rws;
                float ya = y0 + (y1 - y0) * t0, yb = y0 + (y1 - y0) * t1, wa = wf(t0), wb = wf(t1);
                for (int i = 0; i < cols; i++) {
                    float a0 = pi * i / cols, a1 = pi * (i + 1) / cols, am = pi * (i + 0.5f) / cols;
                    float n0 = -std::cos(a0), n1 = -std::cos(a1), nm = -std::cos(am);
                    float s0 = std::sin(a0), s1 = std::sin(a1);
                    uint32_t oc = onyx_col(nm, ny, k);
                    c.quad(cx + n0 * wa, ya + E * 0.55f * wa * s0, cx + n1 * wa, ya + E * 0.55f * wa * s1,
                           cx + n1 * wb, yb + E * 0.55f * wb * s1, cx + n0 * wb, yb + E * 0.55f * wb * s0, oc, oc);
                }
            }
        };
        // Bottom onyx base moulding
        onyx_lathe(0.522f * s, 0.538f * s, [&](float t) { return (0.296f + 0.010f * t) * s; }, 0.35f, 1, 0.72f);
        onyx_lathe(0.512f * s, 0.522f * s, [&](float t) { return (0.284f + 0.012f * t) * s; }, -0.68f, 1, 1.15f);
        // Main polished black-onyx cylinder drum
        onyx_lathe(0.432f * s, 0.512f * s, [&](float) { return 0.284f * s; }, 0.02f, 4, 1.0f);
        // Top beveled onyx table receiving the metal plinth
        onyx_lathe(0.418f * s, 0.432f * s, [&](float t) { return (0.258f + 0.026f * t) * s; }, -0.74f, 2, 1.22f);
        // Curved brushed-metal championship nameplate wrapped around the front 100 degrees of the onyx drum
        int i0 = cols * 28 / 100, i1 = cols * 72 / 100;
        float py0 = 0.450f * s, py1 = 0.494f * s, pw = 0.2865f * s, bdr = 0.0045f * s;
        for (int i = i0; i < i1; i++) {
            float a0 = pi * i / cols, a1 = pi * (i + 1) / cols, am = pi * (i + 0.5f) / cols;
            float n0 = -std::cos(a0), n1 = -std::cos(a1), nm = -std::cos(am);
            float s0 = std::sin(a0), s1 = std::sin(a1);
            uint32_t c_plate = metal_col(a, nm, 0.05f, alpha, 0.92f);
            uint32_t c_rim = metal_col(a, nm, -0.65f, alpha, 1.18f);
            c.quad(cx + n0 * pw, py0 + E * 0.55f * pw * s0, cx + n1 * pw, py0 + E * 0.55f * pw * s1,
                   cx + n1 * pw, py1 + E * 0.55f * pw * s1, cx + n0 * pw, py1 + E * 0.55f * pw * s0, c_plate, c_plate);
            c.quad(cx + n0 * pw, py0 + E * 0.55f * pw * s0, cx + n1 * pw, py0 + E * 0.55f * pw * s1,
                   cx + n1 * pw, py0 + bdr + E * 0.55f * pw * s1, cx + n0 * pw, py0 + bdr + E * 0.55f * pw * s0, c_rim, c_rim);
            c.quad(cx + n0 * pw, py1 - bdr + E * 0.55f * pw * s0, cx + n1 * pw, py1 - bdr + E * 0.55f * pw * s1,
                   cx + n1 * pw, py1 + E * 0.55f * pw * s1, cx + n0 * pw, py1 + E * 0.55f * pw * s0, c_rim, c_rim);
        }
    }

    // 3. Heavy stepped metal pedestal plinth & flared bell dome foot (+0.296*s .. +0.476*s + y_off)
    metal_lathe(c, a, cx, y_off + 0.464f * s, y_off + 0.476f * s,
                [&](float) { return 0.258f * s; }, [&](float) { return 0.55f; }, cols, 1, alpha, E * 0.5f, 0.64f);
    metal_lathe(c, a, cx, y_off + 0.432f * s, y_off + 0.464f * s,
                [&](float) { return 0.250f * s; }, [&](float) { return 0.04f; }, cols, 2, alpha, E * 0.55f, 1.00f);
    metal_lathe(c, a, cx, y_off + 0.418f * s, y_off + 0.432f * s,
                [&](float t) { return (0.218f + 0.032f * t) * s; }, [&](float) { return -0.74f; }, cols, 2, alpha, E * 0.6f, 1.14f);
    metal_lathe(c, a, cx, y_off + 0.402f * s, y_off + 0.418f * s,
                [&](float t) { return (0.224f - 0.010f * std::sin(t * pi)) * s; }, [&](float) { return 0.60f; }, cols, 2, alpha, E * 0.7f, 0.52f);
    metal_lathe(c, a, cx, y_off + 0.296f * s, y_off + 0.402f * s,
                [&](float t) { return (0.088f + 0.138f * std::sin(t * pi * 0.52f)) * s; },
                [&](float t) { return -0.62f * std::cos(t * pi * 0.52f); }, cols, rows, alpha, E * 0.85f, 1.05f);

    // 4. Muscular turned baluster stem & prominent equatorial torus knop (+0.086*s .. +0.296*s + y_off)
    metal_lathe(c, a, cx, y_off + 0.232f * s, y_off + 0.296f * s,
                [&](float t) { return (0.072f - 0.008f * std::sin(t * pi * 0.6f) + 0.020f * t * t) * s; },
                [&](float t) { return -0.30f * t; }, cols / 2 + 6, std::max(4, rows / 2), alpha, E, 0.90f);
    metal_lathe(c, a, cx, y_off + 0.144f * s, y_off + 0.232f * s,
                [&](float t) { return (0.072f + 0.054f * std::sin(t * pi)) * s; },
                [&](float t) { return -0.80f * std::cos(t * pi); }, cols, std::max(6, rows), alpha, E, 1.10f);
    metal_lathe(c, a, cx, y_off + 0.086f * s, y_off + 0.144f * s,
                [&](float t) { return (0.088f - 0.018f * std::sin(t * pi * 0.75f)) * s; },
                [&](float t) { return 0.42f * (1.0f - t); }, cols / 2 + 6, std::max(4, rows / 2), alpha, E, 0.76f);

    // 5. Lower chalice calyx bead collar (+0.044*s .. +0.086*s + y_off)
    metal_lathe(c, a, cx, y_off + 0.044f * s, y_off + 0.086f * s,
                [&](float t) { return (0.118f + 0.016f * std::sin(t * pi) - 0.030f * t) * s; },
                [&](float t) { return -0.58f * std::cos(t * pi); }, cols, std::max(4, rows / 2), alpha, E, 0.96f);

    // 6. Heavy, full-bodied bellied urn chalice (-0.332*s .. +0.044*s + y_off)
    metal_lathe(c, a, cx, y_off - 0.332f * s, y_off + 0.044f * s,
                [&](float t) { return (0.288f + 0.010f * std::sin(t * pi * 0.65f) - 0.170f * std::pow(t, 2.15f)) * s; },
                [&](float t) { return -0.10f + 0.72f * std::pow(t, 1.65f); },
                cols, rows * 2, alpha, E, 1.05f, flutes);

    // 7. Crisp under-rim neck shadow crease, projecting heavy rim torus, and recessed burnished crown bevel
    metal_lathe(c, a, cx, y_off - 0.352f * s, y_off - 0.332f * s,
                [&](float t) { return (0.294f - 0.010f * std::sin(t * pi)) * s; },
                [&](float) { return 0.46f; }, cols, 2, alpha, E, 0.68f);
    metal_lathe(c, a, cx, y_off - 0.404f * s, y_off - 0.352f * s,
                [&](float t) { return (0.290f + 0.022f * std::sin(t * pi)) * s; },
                [&](float t) { return -0.76f * std::cos(t * pi); }, cols, std::max(4, rows / 2), alpha, E, 1.12f);
    metal_lathe(c, a, cx, y_off - 0.470f * s, y_off - 0.404f * s,
                [&](float t) { return (0.224f + 0.066f * std::sin(t * pi * 0.5f)) * s; },
                [&](float t) { return -0.45f * (1.0f - t) + 0.18f * t; }, cols, std::max(4, rows / 2), alpha, E * 0.7f, 0.74f);
    metal_lathe(c, a, cx, y_off - 0.476f * s, y_off - 0.468f * s,
                [&](float t) { return (0.198f + 0.026f * t) * s; },
                [&](float) { return -0.78f; }, cols / 2 + 4, 1, alpha, E * 0.5f, 0.94f);
}

void hd_trophy(FeCanvas& c, int a, float cx, float cy, float s, int alpha = 255) {
    a = std::clamp(a, 0, 4);
    if (a == 0) alpha = alpha * 185 / 255;
    // Ground contact shadow + warm metallic reflection pool under the plinth
    c.disc(cx, cy + 0.475f * s, 0.31f * s, rgba(0, 0, 0, alpha * 130 / 255), rgba(0, 0, 0, 0));
    if (a > 0 && s >= 90.0f) {
        const Metal& mt = kMetal[a];
        c.disc(cx, cy + 0.02f * s, 0.46f * s, rgba((int)mt.m[0], (int)mt.m[1], (int)mt.m[2], alpha * 24 / 255),
               rgba((int)mt.m[0], (int)mt.m[1], (int)mt.m[2], 0));
    }
    struct Entry { int a, alpha; float s; TrophyMesh m; };
    static std::vector<Entry> cache;
    const TrophyMesh* m = nullptr;
    for (const Entry& e : cache)
        if (e.a == a && e.alpha == alpha && e.s == s) { m = &e.m; break; }
    if (!m) {
        if (cache.size() >= 32) cache.clear();
        cache.push_back({a, alpha, s, {}});
        trophy_mesh(cache.back().m, a, s, alpha);
        m = &cache.back().m;
    }
    UiItem it;
    it.kind = UiItem::MESH;
    it.pts.resize(m->pts.size());
    for (size_t i = 0; i + 1 < m->pts.size(); i += 2) {
        it.pts[i] = m->pts[i] + cx;
        it.pts[i + 1] = m->pts[i + 1] + cy;
    }
    it.cols = m->cols;
    c.shape(it);
}
}  // namespace

// The same trophy as plain shapes for the race HUD (gt_hud.cpp: the licence
// target times), in output px.
void gt_trophy_items(std::vector<UiItem>& out, int award, float cx, float cy, float s) {
    std::vector<FeOp> ops;
    FeCanvas c(ops, 1920, 1080);
    hd_trophy(c, award, cx, cy, s);
    for (FeOp& op : ops)
        if (op.kind == FeOp::UI)
            for (UiItem& it : op.ui) out.push_back(std::move(it));
}
// The trophy on a front-end canvas (gt_race.cpp: Go Race's GT League tile).
void gt_fe_trophy(FeCanvas& c, int award, float cx, float cy, float s) { hd_trophy(c, award, cx, cy, s); }
// The licence screens' trophy on any canvas (gt_race.cpp: the GT League cups).
void gt_hd_trophy(FeCanvas& c, int metal, float cx, float cy, float s, int alpha) { hd_trophy(c, metal, cx, cy, s, alpha); }
namespace {

// Hollow GT1 amber circle button (shared by Machine Test Entry and Car Wash).
void gt1_scr_circle(FeCanvas& c, float cx, float cy, float r, const char* l1, const char* l2, bool sel, bool dim = false) {
    float u = c.u;
    uint32_t ring_c = dim ? rgba(120, 84, 24, 130) : (sel ? GT_AMBER_HI : GT_AMBER);
    if (sel && !dim) {
        c.disc(cx, cy, r + 4 * u, rgba(255, 186, 32, 34), rgba(224, 146, 0, 8));
        c.disc(cx, cy, r - 3 * u, rgba(96, 44, 6, 175), rgba(40, 18, 2, 185));
        c.ring(cx, cy, r, 4.4f * u, GT_AMBER_HI);
        c.ring(cx, cy, r - 6 * u, 1.3f * u, rgba(255, 214, 102, 180));
    } else {
        c.disc(cx, cy, r - 2 * u, dim ? rgba(18, 12, 6, 160) : GT_BLACK, GT_BLACK);
        c.ring(cx, cy, r, 3.4f * u, ring_c);
    }
    c.layer();
    uint32_t tc = dim ? rgba(140, 130, 115, 140) : (sel ? WHITE : GT_RULE);
    float cap = r * (l2 ? 0.27f : 0.32f);
    if (l2) {
        c.text(l1, cx, cy - cap * 0.56f, cap, tc, tc, 0, 1);
        c.text(l2, cx, cy + cap * 0.56f, cap, tc, tc, 0, 1);
    } else {
        c.text(l1, cx, cy, cap, tc, tc, 0, 1);
    }
}

// Authentic GT1 License Center Main Screen (licence_original.jpg):
// bold oblique "LICENSE" + upright "Driving test" + subtitle, three large wide geometric
// B / A / IA license plates on pitch-black, and a clean amber telemetry card below.
void licence_classes(FeCanvas& c) {
    float u = c.u;
    frame(c, "fe_licence", 0.45f, "LICENSE CENTER", "MAIN");
    rail(c, 3, true);
    int cur = gt_lic_cursor(S_LIC_CLASSES);

    float x0 = c.X0 + 276 * u, x1 = c.X1 - 96 * u;
    // Header lockup matching licence_original.jpg (font 0 = Helvetica Bold Oblique)
    float lw = c.text("LICENSE", x0, 176 * u, 74 * u, GT_RULE, GT_RULE, -1, 0);
    c.text("Driving test", x0 + lw + 26 * u, 186 * u, 34 * u, GT_RULE, GT_RULE, -1, 1);
    c.text("Get your licenses for race participation", x0 + 4 * u, 238 * u, 25 * u, GT_SILVER, GT_SILVER, -1, 1);

    // Three license class tiles: B-Class, A-Class, International A-Class
    static const char* const kShort[3] = {"B-Class", "A-Class", "International A-Class"};
    float gap = 42 * u, cw = (x1 - x0 - 2 * gap) / 3.0f, y0 = 296 * u, y1 = 684 * u;
    for (int i = 0; i < 3; i++) {
        bool sel = cur == i;
        float a = x0 + i * (cw + gap), cx = a + cw * 0.5f;
        if (sel) {
            c.rect(a, y0, a + cw, y1, GT_AMBER_BG, rgba(16, 9, 0, 225));
            c.box_line(a, y0, a + cw, y1, 4.0f * u, GT_AMBER_HI);
            c.box_line(a + 7 * u, y0 + 7 * u, a + cw - 7 * u, y1 - 7 * u, 1.0f * u, rgba(255, 186, 32, 110));
        } else {
            c.rect(a, y0, a + cw, y1, GT_BLACK, GT_BLACK);
            c.box_line(a, y0, a + cw, y1, 1.8f * u, rgba(224, 146, 0, 95));
        }
        lic_badge(c, i, cx, y0 + 168 * u, 256 * u);
        c.layer();
        c.text(kShort[i], cx, y1 - 54 * u, 28 * u, sel ? GT_AMBER_HI : GT_RULE, sel ? GT_AMBER_HI : GT_RULE, 0, 1);
    }

    // Bottom amber wireframe briefing & progress card for the highlighted class
    int show = (cur >= 0 && cur < 3) ? cur : 0;
    const LicClass& L = kLic[show];
    int cleared = 0, golds = 0;
    for (int t = 0; t < 8; t++) {
        int aw = menu_award(show, t);
        if (aw > 0) cleared++;
        if (aw == 3) golds++;
    }
    float by0 = 724 * u, by1 = 898 * u;
    c.rect(x0, by0, x1, by1, GT_BLACK, GT_BLACK);
    c.box_line(x0, by0, x1, by1, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, by0, x0 + 6 * u, by1, show == 0 ? LIC_BLUE : LIC_RED, show == 0 ? LIC_BLUE : LIC_RED);

    c.tracked_text(L.name, x0 + 34 * u, by0 + 40 * u, 22 * u, 1.8f * u, WHITE, WHITE, -1, 1);
    char prog[64];
    snprintf(prog, sizeof prog, "TESTS CLEARED: %d / 8%s", cleared,
             cleared == 8 ? (golds == 8 ? "   (ALL GOLD)" : "   (LICENSE ACQUIRED)") : "");
    c.text(prog, x1 - 34 * u, by0 + 40 * u, 18 * u, cleared == 8 ? GT_AMBER_HI : GT_SILVER,
           cleared == 8 ? GT_AMBER_HI : GT_SILVER, 1, 1);
    c.rect(x0 + 34 * u, by0 + 68 * u, x1 - 34 * u, by0 + 69.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);

    float ty = by0 + 104 * u;
    for (const std::string& l : fe_wrap(L.desc, 20 * u, x1 - x0 - 68 * u)) {
        c.text(l, x0 + 34 * u, ty, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
        ty += 32 * u;
    }
    c.footer({{2, "Move"}, {0, "Tests"}, {1, "Back"}});
}

// ---- licence tests --------------------------------------------------------------------

void licence_tests(FeCanvas& c, int cls) {
    float u = c.u;
    const LicClass& L = kLic[cls];
    frame(c, "fe_licence", 0.55f, "LICENSE CENTER", std::string(L.name));
    rail(c, 8, false);
    int cur = gt_lic_cursor(S_LIC_B + (uint32_t)cls), n = btn_count();
    std::string times[8], total;
    Btn rows[8];
    bool have = n == 9;
    for (int i = 0; i < 8 && have; i++) rows[i] = btn(i);
    for (const FeString& s : fe_strings()) {
        if (s.x0 < 420 || !have) continue;
        float my = (s.y0 + s.y1) * 0.5f;
        bool row = false;
        for (int i = 0; i < 8; i++)
            if (my >= rows[i].y0 && my <= rows[i].y1) { times[i] = s.s; row = true; }
        if (!row && my > rows[7].y1) total = s.s;
    }
    auto shown = [](const std::string& t) {
        std::string o;
        int colons = 0;
        for (char ch : t) {
            if (ch == ' ') continue;
            if (ch == ':') { o += colons++ == 0 ? '\'' : '.'; continue; }
            o += ch;
        }
        return o.empty() ? std::string("--'--.---") : o;
    };

    // Left panel: pure pitch-black with GT1 amber wireframe & class color bar
    float lx0 = c.X0 + 256 * u, lx1 = lx0 + 464 * u, ly0 = 164 * u, ly1 = 898 * u;
    c.rect(lx0, ly0, lx1, ly1, GT_BLACK, GT_BLACK);
    c.box_line(lx0, ly0, lx1, ly1, 1.8f * u, GT_AMBER_DIM);
    c.rect(lx0, ly0, lx1, ly0 + 5 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE : LIC_RED);
    lic_badge(c, cls, (lx0 + lx1) * 0.5f, ly0 + 146 * u, 214 * u);
    c.layer();
    c.tracked_text("LICENSE TESTS", lx0 + 36 * u, ly0 + 296 * u, 16 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    if (cur >= 0 && cur < 8) {
        char code[8];
        snprintf(code, sizeof code, "%s-%d", L.tag, cur + 1);
        c.text(code, lx0 + 36 * u, ly0 + 356 * u, 54 * u, WHITE, WHITE, -1, 1);
        float ty = ly0 + 422 * u;
        for (const std::string& l : fe_wrap(L.tests[cur], 24 * u, lx1 - lx0 - 72 * u)) {
            c.text(l, lx0 + 36 * u, ty, 24 * u, GT_RULE, GT_RULE, -1, 1);
            ty += 36 * u;
        }
        c.stat(lx0 + 36 * u, lx1 - 36 * u, ly1 - 136 * u, "BEST TIME", shown(times[cur]), 23 * u);
    } else {
        float ty = ly0 + 356 * u;
        for (const std::string& l : fe_wrap(L.desc, 20 * u, lx1 - lx0 - 72 * u)) {
            c.text(l, lx0 + 36 * u, ty, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
            ty += 34 * u;
        }
    }
    c.stat(lx0 + 36 * u, lx1 - 36 * u, ly1 - 62 * u, "TOTAL TIME", shown(total), 23 * u);

    // Right: authentic GT1 ochre-bordered 8-test table with #5C0E0E maroon highlight
    float rx0 = lx1 + 36 * u, rx1 = c.X1 - 88 * u;
    const uint32_t OCHRE = rgba(196, 148, 36), SEL_MAROON = rgba(92, 14, 14);
    float rh = (ly1 - ly0) / 8.0f;
    c.rect(rx0, ly0, rx1, ly1, GT_BLACK, GT_BLACK);
    for (int i = 0; i < 8; i++) {
        float ry0 = ly0 + i * rh, ry1 = ry0 + rh, my = (ry0 + ry1) * 0.5f;
        bool sel = i == cur;
        if (sel) c.rect(rx0 + 2 * u, ry0 + 1 * u, rx1 - 2 * u, ry1 - 1 * u, SEL_MAROON, SEL_MAROON);
        if (i > 0) {
            uint32_t sep = (sel || i - 1 == cur) ? OCHRE : rgba(120, 96, 36, 160);
            c.rect(rx0 + 2 * u, ry0 - 0.8f * u, rx1 - 2 * u, ry0 + 0.8f * u, sep, sep);
        }
        // Class color square marker at left of row
        uint32_t badge_c = cls == 0 ? LIC_BLUE : LIC_RED;
        c.rect(rx0 + 16 * u, my - 16 * u, rx0 + 24 * u, my + 16 * u, badge_c, badge_c);

        char code[8];
        snprintf(code, sizeof code, "%s-%d", L.tag, i + 1);
        uint32_t tc = sel ? GT_AMBER_HI : WHITE;
        uint32_t cc = sel ? GT_AMBER_HI : GT_AMBER;
        c.text(code, rx0 + 42 * u, my, 22 * u, cc, cc, -1, 1);
        c.text(L.tests[i], rx0 + 128 * u, my, 24 * u, tc, tc, -1, 1);

        std::string tt = shown(times[i]);
        bool unset = tt.find('-') != std::string::npos;
        uint32_t tcol = unset ? (sel ? rgba(210, 175, 110) : DIM) : (sel ? GT_AMBER_HI : GT_CREDITS);
        c.text(tt, rx1 - 32 * u, my, 24 * u, tcol, tcol, 1, 1);
        hd_trophy(c, menu_award(cls, i), rx1 - 234 * u, my, rh * 0.74f);
        c.layer();
    }
    c.box_line(rx0, ly0, rx1, ly1, 2.4f * u, OCHRE);
    c.footer({{3, "Choose"}, {0, "Take Test"}, {1, "Back"}});
}

// ---- machine test -----------------------------------------------------------------------

// Precision GT1 vector analog dial gauge on pure black.
void gauge(FeCanvas& c, float cx, float cy, float r, const char* label, float needle, bool hot) {
    float u = c.u;
    c.disc(cx, cy, r, GT_BLACK, GT_BLACK);
    c.ring(cx, cy, r, 3.0f * u, hot ? GT_AMBER_HI : GT_AMBER);
    c.ring(cx, cy, r - 6 * u, 1.0f * u, rgba(224, 146, 0, 90));
    const float a0 = 3.14159f * 0.75f, a1 = 3.14159f * 2.25f;
    for (int i = 0; i <= 20; i++) {
        float a = a0 + (a1 - a0) * i / 20.0f, ca = std::cos(a), sa = std::sin(a);
        bool major = i % 5 == 0;
        float r0 = r * (major ? 0.72f : 0.81f);
        uint32_t col = i >= 16 ? rgba(214, 44, 32) : (major ? WHITE : GT_SILVER);
        c.line(cx + ca * r0, cy + sa * r0, cx + ca * r * 0.90f, cy + sa * r * 0.90f, (major ? 3.2f : 1.6f) * u, col);
    }
    float a = a0 + (a1 - a0) * needle, ca = std::cos(a), sa = std::sin(a);
    c.line(cx - ca * r * 0.12f, cy - sa * r * 0.12f, cx + ca * r * 0.78f, cy + sa * r * 0.78f, 4.2f * u, rgba(224, 42, 30));
    c.disc(cx, cy, r * 0.09f, GT_AMBER_HI, GT_AMBER_HI);
    c.layer();
    c.tracked_text(label, cx, cy + r * 0.48f, r * 0.22f, 1.5f * u, hot ? GT_AMBER_HI : GT_RULE, hot ? GT_AMBER_HI : GT_RULE, 0, 1);
}

struct MTest { const char* name; const char* label; const char* tag; const char* desc; float needle; };
const MTest kMTests[3] = {
    {"0-400 m TIME TRIAL", "400m", "STANDING QUARTER-MILE SPRINT", "Standing-start acceleration measurement over 400 meters on the Test Course straight.", 0.55f},
    {"0-1000 m TIME TRIAL", "1000m", "STANDING KILOMETER SPRINT", "Standing-start acceleration and high-gear pull measurement over 1,000 meters.", 0.75f},
    {"MAXIMUM SPEED TEST", "MAX", "TOP SPEED EVALUATION", "Push your machine flat-out around the banked Test Course oval to measure peak velocity.", 0.96f},
};

void car_panel(FeCanvas& c, float x0, float y0, float x1, float y1) {
    float u = c.u;
    FeGtCar car = fe_gt_current_car();
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
    c.tracked_text("CURRENT MACHINE", x0 + 34 * u, y0 + 32 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float tx = x0 + 34 * u, my = (y0 + y1) * 0.5f + 16 * u;
    if (car.ok && car.logo) {
        c.logo(car.logo, tx + 32 * u, my, 56 * u);
        tx += 86 * u;
    }
    c.layer();
    if (car.ok) {
        float cap = 30 * u, room = x1 - 34 * u - tx, w = c.text_w(car.name, cap, 1);
        if (w > room) cap *= room / w;
        c.text(car.name, tx, my - 10 * u, cap, WHITE, WHITE, -1, 1);
        float gcap = 18 * u, gw = c.text_w(car.grade, gcap, 1);
        if (gw > room && gw > 0.0f) gcap *= room / gw;
        c.text(car.grade, tx + 2 * u, my + 22 * u, gcap, GT_SILVER, GT_SILVER, -1, 1);
    } else {
        c.text("No Car Selected", tx, my, 28 * u, GT_SILVER, GT_SILVER, -1, 1);
    }
}

void machine_test(FeCanvas& c) {
    float u = c.u;
    frame(c, "fe_test", 0.4f, "MACHINE TEST", "MAIN");
    rail(c, 3, true);
    int cur = cursor();
    float x0 = c.X0 + 276 * u, x1 = c.X1 - 96 * u;
    float lw = c.text("MACHINE TEST", x0, 174 * u, 60 * u, GT_RULE, GT_RULE, -1, 0);
    c.text("No fee required", x0 + lw + 26 * u, 182 * u, 26 * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.text("Test the acceleration and maximum speed performance of your active car.", x0 + 4 * u, 226 * u, 21 * u, GT_SILVER, GT_SILVER, -1, 1);

    float gap = 36 * u, cw = (x1 - x0 - 2 * gap) / 3.0f, y0 = 272 * u, y1 = 716 * u;
    for (int i = 0; i < 3; i++) {
        bool sel = cur == i;
        float a = x0 + i * (cw + gap);
        if (sel) {
            c.rect(a, y0, a + cw, y1, GT_AMBER_BG, rgba(16, 9, 0, 225));
            c.box_line(a, y0, a + cw, y1, 4.0f * u, GT_AMBER_HI);
            c.box_line(a + 7 * u, y0 + 7 * u, a + cw - 7 * u, y1 - 7 * u, 1.0f * u, rgba(255, 186, 32, 110));
        } else {
            c.rect(a, y0, a + cw, y1, GT_BLACK, GT_BLACK);
            c.box_line(a, y0, a + cw, y1, 1.8f * u, rgba(224, 146, 0, 95));
        }
        const MTest& m = kMTests[i];
        gauge(c, a + cw * 0.5f, y0 + 142 * u, 102 * u, m.label, m.needle, sel);
        c.layer();
        float cap = 23 * u;
        if (c.text_w(m.name, cap, 1) > cw - 56 * u) cap *= (cw - 56 * u) / c.text_w(m.name, cap, 1);
        c.text(m.name, a + 28 * u, y0 + 294 * u, cap, sel ? GT_AMBER_HI : WHITE, sel ? GT_AMBER_HI : WHITE, -1, 1);
        c.rect(a + 28 * u, y0 + 320 * u, a + cw - 28 * u, y0 + 321.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
        float ly = y0 + 352 * u;
        for (const std::string& l : fe_wrap(m.desc, 18 * u, cw - 56 * u)) {
            c.text(l, a + 28 * u, ly, 18 * u, GT_SILVER, GT_SILVER, -1, 1);
            ly += 29 * u;
        }
    }
    car_panel(c, x0, 748 * u, x1, 898 * u);
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

void machine_test_entry(FeCanvas& c, int which) {
    float u = c.u;
    const MTest& m = kMTests[which];
    frame(c, "fe_test", 0.25f, "MACHINE TEST", m.name);
    rail(c, 1, false);
    int cur = cursor();
    float x0 = c.X0 + 276 * u, x1 = x0 + 960 * u, y0 = 180 * u, y1 = 716 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
    gauge(c, x1 - 170 * u, y0 + 170 * u, 114 * u, m.label, m.needle, true);
    c.layer();
    c.tracked_text(m.tag, x0 + 40 * u, y0 + 54 * u, 16 * u, 2.0f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.text(which == 2 ? "MAXIMUM SPEED" : which == 1 ? "0 - 1000 m" : "0 - 400 m", x0 + 40 * u, y0 + 124 * u, 54 * u, WHITE, WHITE, -1, 1);
    float ty = y0 + 194 * u;
    for (const std::string& l : fe_wrap(m.desc, 21 * u, 540 * u)) {
        c.text(l, x0 + 40 * u, ty, 21 * u, GT_SILVER, GT_SILVER, -1, 1);
        ty += 34 * u;
    }
    c.stat(x0 + 40 * u, x1 - 40 * u, y1 - 138 * u, "CIRCUIT", "TEST COURSE", 23 * u);
    c.stat(x0 + 40 * u, x1 - 40 * u, y1 - 74 * u, "REGULATIONS", "NO LICENSE OR ENTRY FEE REQUIRED", 20 * u);
    car_panel(c, x0, 748 * u, x1, 898 * u);

    // Right: large hollow GT1 amber ENTRY circle
    float act_cx = (x1 + 36 * u + c.X1 - 88 * u) * 0.5f, act_cy = 516 * u;
    bool sel = cur == 0;
    gt1_scr_circle(c, act_cx, act_cy, 126 * u, "ENTRY", nullptr, sel);
    c.text("START MEASUREMENT", act_cx, act_cy + 162 * u, 16 * u, sel ? GT_AMBER_HI : GT_SILVER, sel ? GT_AMBER_HI : GT_SILVER, 0, 1);
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// ---- car wash -------------------------------------------------------------------------------

void car_wash(FeCanvas& c) {
    float u = c.u;
    frame(c, "fe_wash", 0.1f, "CAR WASH", "MAIN");
    rail(c, 1, false);
    uint32_t e = current_entry();
    bool dirty = e && mem_r16(e + 90) != 0;
    int cur = g_wash_on ? cursor() : dirty ? WASH_BTN : EXIT_BTN;
    bool clean_in = g_wash_on ? g_wash_clean_in : !dirty;

    // Pure #000000 3D car turntable
    float sx0 = 40, sy0 = 36, sx1 = 280, sy1 = 176, k = 4.0f * u;
    float cx = c.X0 + 820 * u, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, dy0 = 264 * u;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();
    {
        static uint32_t last_entry = 0;
        static bool was_dirty = false;
        static uint64_t washed_at = ~0ull;
        if (e && e == last_entry && was_dirty && !dirty) washed_at = c.t;
        last_entry = e;
        was_dirty = dirty;
        uint64_t age = washed_at == ~0ull ? ~0ull : c.t - washed_at;
        if (age < 180) {
            float f = (float)age / 180.0f, fade = f < 0.75f ? 1.0f : (1.0f - f) / 0.25f;
            for (int i = 0; i < 36; i++) {
                float rx = std::fmod(std::fabs(std::sin(i * 12.9898f) * 43758.5453f), 1.0f);
                float ry = std::fmod(std::fabs(std::sin(i * 78.233f) * 12345.678f), 1.0f);
                float r = (8 + 20 * ry) * u, sp = 0.6f + 0.8f * rx;
                float bx = cx - dw * 0.42f + rx * dw * 0.84f + std::sin((float)age * 0.05f + i) * 10 * u;
                float by = dy0 + dh * (0.92f - ry * 0.3f) - (float)age * sp * 3.0f * u;
                if (by < dy0 - 30 * u) continue;
                int a = (int)(160 * fade);
                c.ring(bx, by, r, 1.8f * u, rgba(220, 235, 255, a));
            }
            float bw = 560 * u, by = dy0 + dh + 20 * u;
            uint32_t a = (uint32_t)(255 * fade);
            c.rect(cx - bw * 0.5f, by, cx + bw * 0.5f, by + 64 * u, rgba(0, 0, 0, a * 235 / 255), rgba(0, 0, 0, a * 235 / 255));
            c.box_line(cx - bw * 0.5f, by, cx + bw * 0.5f, by + 64 * u, 2.2f * u, (GT_AMBER_HI & 0x00FFFFFFu) | (a << 24));
            c.layer();
            c.tracked_text("SPARKLING CLEAN", cx, by + 32 * u, 28 * u, 2.5f * u,
                           (GT_AMBER_HI & 0x00FFFFFFu) | (a << 24), (GT_AMBER_HI & 0x00FFFFFFu) | (a << 24), 0, 1);
        }
    }
    if (clean_in && e) {
        float bw = 580 * u, by = dy0 + dh + 20 * u;
        c.rect(cx - bw * 0.5f, by, cx + bw * 0.5f, by + 62 * u, GT_BLACK, GT_BLACK);
        c.box_line(cx - bw * 0.5f, by, cx + bw * 0.5f, by + 62 * u, 1.8f * u, GT_AMBER_DIM);
        c.layer();
        c.tracked_text("YOUR CAR IS ALREADY CLEAN", cx, by + 31 * u, 22 * u, 1.8f * u, GT_RULE, GT_RULE, 0, 1);
    }
    c.layer();

    // Right service panel + large hollow GT1 amber WASH circle
    float px0 = c.X1 - 96 * u - 456 * u, px1 = c.X1 - 96 * u, py0 = 180 * u, py1 = 898 * u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER_DIM);
    c.rect(px0, py0, px0 + 6 * u, py1, GT_AMBER, GT_AMBER);
    c.tracked_text("CAR WASH SERVICE", px0 + 36 * u, py0 + 44 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.text("FEE:  50 Cr.", px0 + 36 * u, py0 + 100 * u, 38 * u, GT_CREDITS, GT_CREDITS, -1, 1);
    c.rect(px0 + 36 * u, py0 + 136 * u, px1 - 36 * u, py0 + 137.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);

    FeGtCar car = fe_gt_current_car();
    float ty = py0 + 170 * u, croom = px1 - px0 - 72 * u;
    if (car.ok) {
        c.tracked_text("CURRENT MACHINE", px0 + 36 * u, ty, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        ty += 36 * u;
        std::vector<std::string> clines = fe_wrap(car.name, 24 * u, croom);
        if (clines.size() > 2) { clines[1] += " " + clines[2]; clines.resize(2); }
        for (const std::string& cl : clines) {
            float cap = 24 * u, w = c.text_w(cl, cap, 1);
            if (w > croom && w > 0.0f) cap *= croom / w;
            c.text(cl, px0 + 36 * u, ty, cap, WHITE, WHITE, -1, 1);
            ty += 32 * u;
        }
        ty += 10 * u;
    }
    const char* st_msg = dirty ? "Exterior dirty: wash restores showroom gloss."
                               : (car.ok ? "Exterior spotless: no wash needed." : "No active car selected.");
    for (const std::string& l : fe_wrap(st_msg, 19 * u, px1 - px0 - 72 * u)) {
        c.text(l, px0 + 36 * u, ty, 19 * u, dirty ? GT_AMBER_HI : GT_SILVER, dirty ? GT_AMBER_HI : GT_SILVER, -1, 1);
        ty += 30 * u;
    }

    bool sel = cur == 0;
    float bx = (px0 + px1) * 0.5f, by = py1 - 210 * u;
    gt1_scr_circle(c, bx, by, 118 * u, "WASH", nullptr, sel, !dirty);
    c.footer({{2, "Move"}, {0, "Wash"}, {1, "Back"}});
}

// The briefing: pure #000000 GT1 vector layout with class emblem, instructions, and AT/MT cards.
void licence_brief(FeCanvas& c) {
    float u = c.u;
    const Brief& b = g_brief_shown;
    std::string code = b.code;
    size_t sl = code.find('/');
    if (sl != std::string::npos) code = code.substr(sl + 1);
    int cls = code.rfind("IA", 0) == 0 ? 2 : code.rfind("A", 0) == 0 ? 1 : 0;
    std::vector<BriefWord> w = b.words;
    std::stable_sort(w.begin(), w.end(), [](const BriefWord& a, const BriefWord& b2) { return a.y != b2.y ? a.y < b2.y : a.x < b2.x; });
    std::string text;
    for (const BriefWord& x : w) text += (text.empty() ? "" : " ") + x.s;
    std::vector<std::string> sent;
    for (size_t i = 0, st = 0; i <= text.size(); i++)
        if (i == text.size() || ((text[i] == '.' || text[i] == '!' || text[i] == '?') && (i + 1 == text.size() || text[i + 1] == ' '))) {
            std::string t = text.substr(st, i + 1 - st);
            while (!t.empty() && t[0] == ' ') t.erase(0, 1);
            if (!t.empty() && t != ".") sent.push_back(t);
            st = i + 1;
        }
    std::string desc, car, limit;
    auto after = [](const std::string& t, const char* pre) {
        std::string r = t.substr(strlen(pre));
        if (!r.empty() && r.back() == '.') r.pop_back();
        return r;
    };
    for (const std::string& t : sent) {
        if (t.rfind("The test car is a ", 0) == 0) car = after(t, "The test car is a ");
        else if (t.rfind("The test car is an ", 0) == 0) car = after(t, "The test car is an ");
        else if (t.rfind("The test car is ", 0) == 0) car = after(t, "The test car is ");
        else if (t.rfind("The time limit is ", 0) == 0) limit = after(t, "The time limit is ");
        else desc += (desc.empty() ? "" : " ") + t;
    }
    c.brand = "GRAN TURISMO  LICENSE TEST";
    c.backdrop("fe_licence", 0.5f);
    c.header("LICENSE TEST", fe_upper(kLic[cls].name));

    // Left: class emblem, test code, and stacked full-width test car & time limit blocks
    float lx0 = c.X0 + 88 * u, lx1 = lx0 + 472 * u, y0 = 164 * u, y1 = 898 * u;
    c.rect(lx0, y0, lx1, y1, GT_BLACK, GT_BLACK);
    c.box_line(lx0, y0, lx1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(lx0, y0, lx1, y0 + 5 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE : LIC_RED);
    lic_badge(c, cls, (lx0 + lx1) * 0.5f, y0 + 144 * u, 224 * u);
    c.layer();
    c.tracked_text("LICENSE TEST", (lx0 + lx1) * 0.5f, y0 + 306 * u, 16 * u, 2.0f * u, GT_AMBER_HI, GT_AMBER_HI, 0, 1);
    c.text(code, (lx0 + lx1) * 0.5f, y0 + 384 * u, 82 * u, WHITE, WHITE, 0, 1);

    float sx0 = lx0 + 36 * u, sx1 = lx1 - 36 * u, sroom = sx1 - sx0;
    c.rect(sx0, y1 - 246 * u, sx1, y1 - 244.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
    if (!car.empty()) {
        c.tracked_text("TEST CAR", sx0, y1 - 214 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        std::vector<std::string> clines = fe_wrap(car, 25 * u, sroom);
        if (clines.size() <= 1) {
            float ccap = 25 * u, cw = c.text_w(car, ccap, 1);
            if (cw > sroom && cw > 0.0f) ccap *= sroom / cw;
            c.text(car, sx0, y1 - 174 * u, ccap, WHITE, WHITE, -1, 1);
        } else {
            if (clines.size() > 2) {
                for (size_t k = 2; k < clines.size(); k++) clines[1] += " " + clines[k];
                clines.resize(2);
            }
            for (size_t k = 0; k < 2; k++) {
                float ccap = 22 * u, cw = c.text_w(clines[k], ccap, 1);
                if (cw > sroom && cw > 0.0f) ccap *= sroom / cw;
                c.text(clines[k], sx0, y1 - 180 * u + (float)k * 30 * u, ccap, WHITE, WHITE, -1, 1);
            }
        }
        c.line(sx0, y1 - 126 * u, sx1, y1 - 126 * u, 1.2f * u, rgba(64, 64, 64));
    }
    if (!limit.empty()) {
        c.tracked_text("TIME LIMIT", sx0, y1 - 94 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        float lcap = 25 * u, lw = c.text_w(limit, lcap, 1);
        if (lw > sroom && lw > 0.0f) lcap *= sroom / lw;
        c.text(limit, sx0, y1 - 54 * u, lcap, WHITE, WHITE, -1, 1);
        c.line(sx0, y1 - 26 * u, sx1, y1 - 26 * u, 1.2f * u, rgba(64, 64, 64));
    }

    // Right top: test objective briefing box
    float rx0 = lx1 + 36 * u, rx1 = c.X1 - 88 * u, ry1 = 648 * u;
    c.rect(rx0, y0, rx1, ry1, GT_BLACK, GT_BLACK);
    c.box_line(rx0, y0, rx1, ry1, 1.8f * u, GT_AMBER_DIM);
    c.rect(rx0, y0, rx0 + 6 * u, ry1, GT_AMBER, GT_AMBER);
    c.tracked_text("TEST OBJECTIVE", rx0 + 44 * u, y0 + 44 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float cap = 42 * u, tw = c.text_w(b.title, cap, 1);
    if (tw > rx1 - rx0 - 88 * u) cap *= (rx1 - rx0 - 88 * u) / tw;
    c.text(b.title, rx0 + 44 * u, y0 + 98 * u, cap, WHITE, WHITE, -1, 1);
    c.rect(rx0 + 44 * u, y0 + 132 * u, rx1 - 44 * u, y0 + 133.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);

    float ty = y0 + 178 * u;
    for (const std::string& l : fe_wrap(desc, 25 * u, rx1 - rx0 - 88 * u)) {
        c.text(l, rx0 + 44 * u, ty, 25 * u, GT_RULE, GT_RULE, -1, 1);
        ty += 42 * u;
    }

    // Right bottom: upright rectangular GT1 AT / MT transmission selector
    bool mt = mem_r8(BRIEF_MT) != 0;
    float by0 = 708 * u, by1 = 898 * u, gap = 32 * u, bw = (rx1 - rx0 - gap) * 0.5f;
    c.tracked_text("SELECT TRANSMISSION", rx0, by0 - 24 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    for (int i = 0; i < 2; i++) {
        bool sel = (i == 1) == mt;
        float x0 = rx0 + i * (bw + gap), x1 = x0 + bw;
        c.card(x0, by0, x1, by1, sel, false, sel ? GT_AMBER_HI : GT_AMBER_DIM);
        uint32_t tc = sel ? GT_AMBER_HI : WHITE, dc = sel ? GT_RULE : GT_SILVER;
        c.layer();
        c.text(i ? "MT" : "AT", x0 + 60 * u, (by0 + by1) * 0.5f, 52 * u, tc, tc, -1, 1);
        c.text(i ? "MANUAL" : "AUTOMATIC", x0 + 182 * u, (by0 + by1) * 0.5f - 20 * u, 24 * u, tc, tc, -1, 1);
        c.text(i ? "Shift gears manually." : "Automatic gear changes.", x0 + 182 * u, (by0 + by1) * 0.5f + 18 * u, 18 * u, dc, dc, -1, 1);
    }
    c.footer({{2, "Transmission"}, {0, "Start Test"}, {1, "Back"}});
}

// "Test Results" right after a test, over the live stopped 3D car.
void licence_result(FeCanvas& c) {
    float u = c.u;
    std::string code = g_brief_shown.code;
    size_t sl = code.find('/');
    if (sl != std::string::npos) code = code.substr(sl + 1);
    int cls = code.rfind("IA", 0) == 0 ? 2 : code.rfind("A", 0) == 0 ? 1 : 0;
    size_t dash = code.find('-');
    int test = dash == std::string::npos ? 0 : std::clamp(atoi(code.c_str() + dash + 1) - 1, 0, 7);
    bool pass = g_result_pass;
    c.brand = "GRAN TURISMO  SIMULATION";
    c.rect(0, 0, c.W, c.H, GT_BLACK, GT_BLACK);
    c.game(0, 0, 320, 240, c.X0, 0, c.X1, c.H);
    c.rect(0, 0, c.W, 240 * u, rgba(0, 0, 0, 220), rgba(0, 0, 0, 0));
    c.rect(0, c.H - 480 * u, c.W, c.H, rgba(0, 0, 0, 0), rgba(0, 0, 0, 238));
    c.layer();
    c.header("LICENSE TEST", "TEST RESULTS");

    float y0 = 640 * u, y1 = 916 * u, lx0 = c.X0 + 88 * u, lx1 = lx0 + 780 * u;
    c.rect(lx0, y0, lx1, y1, rgba(0, 0, 0, 232), rgba(0, 0, 0, 232));
    c.box_line(lx0, y0, lx1, y1, 2.0f * u, GT_AMBER_DIM);
    c.rect(lx0, y0, lx1, y0 + 5 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE : LIC_RED);
    lic_badge(c, cls, lx0 + 148 * u, (y0 + y1) * 0.5f, 186 * u);
    c.layer();
    float tx = lx0 + 286 * u;
    c.tracked_text("LICENSE TEST", tx, y0 + 58 * u, 16 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.text(code, tx, y0 + 126 * u, 66 * u, WHITE, WHITE, -1, 1);
    float ty = y0 + 194 * u;
    for (const std::string& l : fe_wrap(kLic[cls].tests[test], 22 * u, lx1 - tx - 30 * u)) {
        c.text(l, tx, ty, 22 * u, GT_RULE, GT_RULE, -1, 1);
        ty += 34 * u;
    }

    // Right: rectangular GT1 PASS / FAIL verdict plate + recorded time
    float rx1 = c.X1 - 88 * u, rx0 = rx1 - 780 * u;
    uint32_t border = pass ? GT_AMBER_HI : rgba(214, 44, 34);
    uint32_t bg = pass ? rgba(64, 38, 4, 236) : rgba(78, 12, 12, 236);
    c.rect(rx0, y0, rx1, y0 + 168 * u, bg, bg);
    c.box_line(rx0, y0, rx1, y0 + 168 * u, 3.2f * u, border);
    c.layer();
    c.tracked_text(pass ? "PASS" : "FAIL", (rx0 + rx1) * 0.5f, y0 + 70 * u, 88 * u, 6.0f * u,
                   pass ? GT_AMBER_HI : WHITE, pass ? GT_AMBER_HI : WHITE, 0, 1);
    c.text(pass ? "LICENSE TEST CLEARED" : "LICENSE TEST NOT CLEARED", (rx0 + rx1) * 0.5f, y0 + 136 * u, 18 * u,
           GT_RULE, GT_RULE, 0, 1);

    if (!g_result_time.empty()) {
        std::string tm;
        int colons = 0;
        for (char ch : g_result_time) {
            if (ch == ' ') continue;
            tm += ch == ':' ? (colons++ == 0 ? '\'' : '.') : ch;
        }
        c.rect(rx0, y0 + 188 * u, rx1, y1, rgba(0, 0, 0, 232), rgba(0, 0, 0, 232));
        c.box_line(rx0, y0 + 188 * u, rx1, y1, 2.0f * u, GT_AMBER_DIM);
        c.layer();
        c.tracked_text("RECORDED TIME", rx0 + 36 * u, (y0 + 188 * u + y1) * 0.5f, 18 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        c.text(tm, rx1 - 36 * u, (y0 + 188 * u + y1) * 0.5f, 42 * u, GT_CREDITS, GT_CREDITS, 1, 1);
    }
    c.footer({{0, "Continue"}});
}

// "GOLD PRIZE!" / "SILVER PRIZE!" / "BRONZE PRIZE!" on pure #000000 with GT1 amber architectural frame.
void licence_prize(FeCanvas& c) {
    float u = c.u;
    std::string code = g_brief_shown.code;
    size_t sl = code.find('/');
    if (sl != std::string::npos) code = code.substr(sl + 1);
    int cls = code.rfind("IA", 0) == 0 ? 2 : code.rfind("A", 0) == 0 ? 1 : 0;
    size_t dash = code.find('-');
    int test = dash == std::string::npos ? 0 : std::clamp(atoi(code.c_str() + dash + 1) - 1, 0, 7);
    int a = std::clamp(g_prize_award, 0, 3);
    const Metal& m = kMetal[a];
    uint32_t light = rgba((int)m.l[0], (int)m.l[1], (int)m.l[2]);
    c.brand = "GRAN TURISMO  LICENSE TEST";
    c.backdrop("fe_licence", 0.78f);
    c.header("LICENSE TEST", fe_upper(kLic[cls].name));

    float cx = c.X0 + 960 * u, x0 = cx - 680 * u, x1 = cx + 680 * u, y0 = 156 * u, y1 = 900 * u;
    c.box_line(x0, y0, x1, y1, 3.0f * u, GT_AMBER);
    c.box_line(x0 + 10 * u, y0 + 10 * u, x1 - 10 * u, y1 - 10 * u, 1.0f * u, GT_AMBER_DIM);

    float k = std::clamp(g_prize_timer / 30.0f, 0.0f, 1.0f), ease = 1 - (1 - k) * (1 - k) * (1 - k);
    float cy = 446 * u;
    uint32_t lc = light & 0x00FFFFFFu;
    c.disc(cx, cy + 40 * u, 280 * u, lc | ((uint32_t)(32 * ease) << 24), lc);
    c.layer();
    float s = 440 * u * (0.76f + 0.24f * ease), rise = (1 - ease) * 48 * u;
    hd_trophy(c, a, cx, cy + rise, s, (int)(255 * ease));
    c.layer();
    if (g_prize_timer >= 31) {
        float f = std::clamp((g_prize_timer - 31) / 12.0f, 0.0f, 1.0f);
        uint32_t al = (uint32_t)(255 * f) << 24;
        std::string word = a == 3 ? "GOLD PRIZE!" : a == 2 ? "SILVER PRIZE!" : a == 1 ? "BRONZE PRIZE!" : fe_upper(g_prize_text);
        c.tracked_text(word, cx, 774 * u, 60 * u, 4.0f * u, (light & 0x00FFFFFFu) | al, (light & 0x00FFFFFFu) | al, 0, 1);
        std::string line = code + "   —   " + kLic[cls].tests[test];
        c.text(line, cx, 842 * u, 24 * u, (GT_RULE & 0x00FFFFFFu) | al, (GT_RULE & 0x00FFFFFFu) | al, 0, 1);
    }
    if (g_prize_timer >= 90) c.footer({{0, "Continue"}});
}

// License required dialog: pitch-black GT1 amber modal frame.
void licence_needed(FeCanvas& c) {
    float u = c.u;
    uint32_t prev = mem_r32(SCR_PREV) & 0xFFFF;
    int need = prev == S_LIC_IA ? 1 : 0;
    int race = gt_race_licence_needed(prev);
    if (race >= 0) {
        need = race;
        frame(c, "fe_race", 0.6f, "GO RACE", "LICENSE REQUIRED");
    } else {
        frame(c, "fe_licence", 0.6f, "LICENSE CENTER", "LICENSE REQUIRED");
    }
    float cx = c.X0 + 960 * u, x0 = cx - 560 * u, x1 = cx + 560 * u, y0 = 280 * u, y1 = 816 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.5f * u, GT_AMBER);
    c.box_line(x0 + 7 * u, y0 + 7 * u, x1 - 7 * u, y1 - 7 * u, 1.0f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x1, y0 + 5 * u, need == 0 ? LIC_BLUE : LIC_RED, need == 0 ? LIC_BLUE : LIC_RED);
    lic_badge(c, need, x0 + 196 * u, (y0 + y1) * 0.5f - 40 * u, 216 * u);
    c.layer();
    float tx = x0 + 372 * u;
    c.tracked_text("ENTRY REQUIREMENT", tx, y0 + 96 * u, 16 * u, 2.0f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float cap = need == 2 ? 34 * u : 44 * u;
    c.text(need == 0 ? "B-CLASS LICENSE" : need == 1 ? "A-CLASS LICENSE" : "INTERNATIONAL A-CLASS LICENSE", tx, y0 + 156 * u, cap,
           WHITE, WHITE, -1, 1);
    float ty = y0 + 224 * u;
    const char* msg = need == 0 ? "A B-Class License is required to enter this competition. Clear all eight B-Class tests at the License Center first."
                      : need == 1 ? "An A-Class License is required to enter this competition. Clear all eight A-Class tests at the License Center first."
                                  : "An International A-Class License is required to enter this competition. Clear all eight IA-Class tests first.";
    for (const std::string& l : fe_wrap(msg, 22 * u, x1 - tx - 56 * u)) {
        c.text(l, tx, ty, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
        ty += 36 * u;
    }
    bool sel = cursor() == 0;
    float bx0 = x1 - 280 * u, bx1 = x1 - 56 * u, by0 = y1 - 116 * u, by1 = y1 - 48 * u;
    c.card(bx0, by0, bx1, by1, sel, false, GT_AMBER_HI);
    c.text("OK", (bx0 + bx1) * 0.5f + 8 * u, (by0 + by1) * 0.5f, 26 * u, sel ? GT_AMBER_HI : WHITE, sel ? GT_AMBER_HI : WHITE, 0, 1);
    c.footer({{0, "OK"}});
}


// ---- after a test (GTMAIN) ---------------------------------------------------------------

const char* kAward[4] = {"NOT YET CLEARED", "BRONZE", "SILVER", "GOLD"};
const uint32_t kAwardCol[4] = {rgba(120, 126, 140), rgba(214, 128, 70), rgba(206, 214, 228), rgba(255, 196, 40)};
const uint32_t kAwardCol2[4] = {rgba(60, 64, 74), rgba(130, 66, 30), rgba(120, 128, 146), rgba(186, 120, 0)};

// A medal: a ribbon and a disc in the award's colour (an empty ring without one).
void medal(FeCanvas& c, int a, float cx, float cy, float r) {
    float u = c.u;
    if (a <= 0 || a > 3) {
        c.disc(cx, cy, r, rgba(255, 255, 255, 46), rgba(255, 255, 255, 46));
        c.disc(cx, cy, r - 3 * u, rgba(14, 16, 22, 230), rgba(14, 16, 22, 230));
        return;
    }
    uint32_t rib = a == 3 ? LIC_RED : a == 2 ? LIC_BLUE : rgba(40, 140, 80);
    c.quad(cx - r * 0.75f, cy - r * 1.9f, cx - r * 0.15f, cy - r * 1.9f, cx + r * 0.25f, cy - r * 0.4f, cx - r * 0.35f, cy - r * 0.4f,
           rib, rib);
    c.quad(cx + r * 0.15f, cy - r * 1.9f, cx + r * 0.75f, cy - r * 1.9f, cx + r * 0.35f, cy - r * 0.4f, cx - r * 0.25f, cy - r * 0.4f,
           rib, rib);
    c.disc(cx, cy, r, kAwardCol[a], kAwardCol2[a]);
    c.disc(cx, cy, r * 0.74f, kAwardCol2[a], kAwardCol[a]);
}

// The item's icon and colour, by its words.
uint32_t post_colour(const std::string& label) {
    if (label.rfind("Replay", 0) == 0) return rgba(255, 140, 30);
    if (label.rfind("Save", 0) == 0) return rgba(40, 110, 255);
    if (label.rfind("Records", 0) == 0) return rgba(24, 178, 104);
    if (label.rfind("Exit", 0) == 0) return rgba(110, 116, 132);   // as EXIT on the Simulation Home screen
    if (label.rfind("Try Again", 0) == 0) return rgba(226, 28, 28);
    return rgba(30, 32, 40);                                        // Try Session: the GO RACE flag's
}
// The item's badge, in the Simulation Home screen's style: a round badge in
// the item's colour with a white glyph (EXIT is that screen's own).
void post_icon(FeCanvas& c, const std::string& label, float x, float y, float r, int a = 255) {
    if (label.rfind("Exit", 0) == 0) { fe_gt_exit_icon(c, x, y, r, a); return; }
    uint32_t col = post_colour(label) & 0x00FFFFFFu, w = rgba(255, 255, 255, a), cb = col | ((uint32_t)a << 24);
    c.disc(x, y + r * 0.12f, r * 1.12f, rgba(0, 0, 0, a * 120 / 255), rgba(0, 0, 0, 0));   // shadow
    c.disc(x, y, r, cb, col | ((uint32_t)(a * 220 / 255) << 24));
    float s = r * 0.5f, lw = r * 0.13f;
    const float pi = 3.14159265f;
    if (label.rfind("Replay", 0) == 0) {   // a play arrow
        c.quad(x - s * 0.55f, y - s * 0.85f, x + s * 0.95f, y, x - s * 0.55f, y + s * 0.85f, x - s * 0.55f, y - s * 0.85f, w, w,
               0.6f * c.u);
    } else if (label.rfind("Save", 0) == 0) {   // a memory card
        c.rrect(x - s * 0.66f, y - s * 0.9f, x + s * 0.66f, y + s * 0.9f, s * 0.14f, w, w);
        c.rrect(x - s * 0.42f, y - s * 0.66f, x + s * 0.42f, y - s * 0.1f, s * 0.06f, cb, cb);
        for (int i = 0; i < 4; i++) {
            float px = x - s * 0.45f + i * s * 0.26f;
            c.rect(px, y + s * 0.42f, px + s * 0.14f, y + s * 0.74f, cb, cb);
        }
    } else if (label.rfind("Records", 0) == 0) {   // a cup
        c.disc(x, y - s * 0.25f, s * 0.62f, w, w);
        c.rect(x - s * 0.62f, y - s * 0.85f, x + s * 0.62f, y - s * 0.25f, w, w);
        for (int k = -1; k <= 1; k += 2) {   // handles
            float hx = x + k * s * 0.64f, hy = y - s * 0.5f;
            for (int i = 0; i < 10; i++) {
                float a0 = -pi * 0.5f + pi * i / 10.0f, a1 = -pi * 0.5f + pi * (i + 1) / 10.0f;
                c.line(hx + k * std::cos(a0) * s * 0.3f, hy + std::sin(a0) * s * 0.3f, hx + k * std::cos(a1) * s * 0.3f,
                       hy + std::sin(a1) * s * 0.3f, lw * 0.8f, w);
            }
        }
        c.rect(x - s * 0.12f, y + s * 0.3f, x + s * 0.12f, y + s * 0.62f, w, w);
        c.rrect(x - s * 0.5f, y + s * 0.6f, x + s * 0.5f, y + s * 0.86f, s * 0.06f, w, w);
    } else if (label.rfind("Try Again", 0) == 0) {   // an arrow turning back round
        float rr = s * 0.72f, a0 = pi * 0.3f, a1 = pi * 1.85f;
        const int n = 28;
        for (int i = 0; i < n; i++) {
            float p = a0 + (a1 - a0) * i / n, q = a0 + (a1 - a0) * (i + 1) / n;
            c.line(x + std::cos(p) * rr, y - std::sin(p) * rr, x + std::cos(q) * rr, y - std::sin(q) * rr, lw, w);
        }
        float ex = x + std::cos(a1) * rr, ey = y - std::sin(a1) * rr;   // the head, at the end of the arc
        float tx = -std::sin(a1), ty = -std::cos(a1);                    // the way it turns
        float nx = std::cos(a1), ny = -std::sin(a1), h = s * 0.5f;      // out from the middle
        c.quad(ex + nx * h * 0.75f, ey + ny * h * 0.75f, ex + tx * h, ey + ty * h, ex - nx * h * 0.75f, ey - ny * h * 0.75f,
               ex + nx * h * 0.75f, ey + ny * h * 0.75f, w, w, 0.6f * c.u);
    } else {   // Try Session: the GO RACE chequered flag, 4 x 4
        uint32_t dark = rgba(10, 11, 15, a);
        float q = s * 0.5f;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                uint32_t cc = ((i + j) & 1) ? dark : w;
                c.rect(x - 2 * q + j * q, y - 2 * q + i * q, x - q + j * q, y - q + i * q, cc, cc);
            }
    }
}

void post_test(FeCanvas& c) {
    float u = c.u;
    int cls = post_class(), test = mem_r8(LIC_TEST);
    if (test > 7) test = 0;
    const LicClass& L = kLic[cls];
    char code[8];
    snprintf(code, sizeof code, "%s-%d", L.tag, test + 1);
    c.brand = "GRAN TURISMO  LICENSE TEST";
    c.backdrop("fe_licence", 0.55f);
    c.header("LICENSE TEST", fe_upper(L.name));

    // Left: pure pitch-black GT1 amber wireframe summary
    float lx0 = c.X0 + 88 * u, lx1 = lx0 + 472 * u, y0 = 164 * u, y1 = 898 * u;
    c.rect(lx0, y0, lx1, y1, GT_BLACK, GT_BLACK);
    c.box_line(lx0, y0, lx1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(lx0, y0, lx1, y0 + 5 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE : LIC_RED);
    lic_badge(c, cls, (lx0 + lx1) * 0.5f, y0 + 136 * u, 192 * u);
    c.layer();
    float mx = (lx0 + lx1) * 0.5f;
    c.tracked_text("LICENSE TEST", mx, y0 + 278 * u, 16 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, 0, 1);
    c.text(code, mx, y0 + 348 * u, 74 * u, WHITE, WHITE, 0, 1);
    float ty = y0 + 422 * u;
    for (const std::string& l : fe_wrap(L.tests[test], 22 * u, lx1 - lx0 - 72 * u)) {
        c.text(l, mx, ty, 22 * u, GT_RULE, GT_RULE, 0, 1);
        ty += 36 * u;
    }
    int aw = post_award(test);
    hd_trophy(c, aw, mx, y1 - 144 * u, 110 * u);
    c.layer();
    c.text(kAward[aw], mx, y1 - 48 * u, 20 * u, aw ? kAwardCol[aw] : DIM, aw ? kAwardCol[aw] : DIM, 0, 1);

    // Right top: 8-box GT1 amber wireframe grid of class awards
    float rx0 = lx1 + 36 * u, rx1 = c.X1 - 88 * u;
    int n = std::clamp((int)mem_r8(SESSION_COUNT), 1, 8);
    float cw = (rx1 - rx0 - 12 * u * (n - 1)) / n, cy0 = y0, cy1 = y0 + 148 * u;
    for (int i = 0; i < n; i++) {
        float a = rx0 + i * (cw + 12 * u);
        bool here = i == test;
        c.rect(a, cy0, a + cw, cy1, here ? GT_AMBER_BG : GT_BLACK, here ? GT_AMBER_BG : GT_BLACK);
        c.box_line(a, cy0, a + cw, cy1, here ? 3.2f * u : 1.6f * u, here ? GT_AMBER_HI : GT_AMBER_DIM);
        char k[8];
        snprintf(k, sizeof k, "%s-%d", L.tag, i + 1);
        c.layer();
        c.text(k, a + cw * 0.5f, cy0 + 28 * u, 18 * u, here ? GT_AMBER_HI : GT_SILVER, here ? GT_AMBER_HI : GT_SILVER, 0, 1);
        hd_trophy(c, post_award(i), a + cw * 0.5f, cy0 + 94 * u, 74 * u);
        c.layer();
    }

    // Right bottom: upright rectangular GT1 post-test menu
    const PostMenu& m = g_post;
    int items = (int)m.items.size();
    float my0 = cy1 + 36 * u, gap = 10 * u;
    float rh = std::min(72.0f * u, (y1 - my0 - gap * (items - 1)) / std::max(1, items));
    float ry = my0;
    for (int i = 0; i < items; i++, ry += rh + gap) {
        const PostItem& it = m.items[i];
        bool sel = i == m.cur, session = it.type == 8;
        std::string label = session ? "Try Session" : it.label;
        uint32_t col = post_colour(label) | 0xFF000000u;
        if (session) col = GT_AMBER;
        c.card(rx0, ry, rx1, ry + rh, sel, it.dim, col);
        uint32_t tc = sel ? GT_AMBER_HI : (it.dim ? DIM : WHITE);
        uint32_t dc = sel ? GT_RULE : GT_SILVER;
        float yy = ry + rh * 0.5f;
        post_icon(c, label, rx0 + 68 * u, yy, std::min(24 * u, rh * 0.34f), it.dim ? 130 : 255);
        c.layer();
        std::string up = fe_upper(label);
        bool more = up.size() > 4 && up.compare(up.size() - 4, 4, " ...") == 0;
        if (more) up.resize(up.size() - 4);
        if (!session) {
            c.text(up, rx0 + 116 * u, yy, 24 * u, tc, tc, -1, 1);
            if (more) c.text(">", rx1 - 36 * u, yy, 24 * u, dc, dc, 1, 1);
            continue;
        }
        int st = std::clamp((int)mem_r8(SESSION_TEST), 0, 7);
        char k[8];
        snprintf(k, sizeof k, "%s-%d", L.tag, st + 1);
        c.text(up, rx0 + 116 * u, yy - 12 * u, 24 * u, tc, tc, -1, 1);
        c.text(std::string("From ") + L.tests[st], rx0 + 116 * u, yy + 17 * u, 16 * u, dc, dc, -1, 1);
        float kx = rx1 - 112 * u;
        c.text(k, kx, yy, 26 * u, tc, tc, 0, 1);
        if (sel && mem_r8(SESSION_ARROWS)) c.arrows(kx, yy, 112 * u, 13 * u, true);
    }
    bool on_session = m.cur >= 0 && m.cur < items && m.items[m.cur].type == 8;
    if (on_session) c.footer({{3, "Choose"}, {2, "Session"}, {0, "Start Session"}});
    else c.footer({{3, "Choose"}, {0, "OK"}});
}


// ---- Records and Save Replay after a test (GTMAIN) ---------------------------------------

std::string ms_text(uint32_t ms) {
    char b[24];
    snprintf(b, sizeof b, "%u'%02u.%03u", ms / 60000, ms / 1000 % 60, ms % 1000);
    return b;
}

void test_panel(FeCanvas& c, int cls, int test, const char* label, bool arrows) {
    float u = c.u;
    const LicClass& L = kLic[cls];
    float lx0 = c.X0 + 88 * u, lx1 = lx0 + 472 * u, y0 = 164 * u, y1 = 898 * u, mx = (lx0 + lx1) * 0.5f;
    c.rect(lx0, y0, lx1, y1, GT_BLACK, GT_BLACK);
    c.box_line(lx0, y0, lx1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(lx0, y0, lx1, y0 + 5 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE : LIC_RED);
    lic_badge(c, cls, mx, y0 + 150 * u, 210 * u);
    c.layer();
    char code[8];
    snprintf(code, sizeof code, "%s-%d", L.tag, test + 1);
    c.tracked_text(label, mx, y0 + 322 * u, 16 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, 0, 1);
    c.text(code, mx, y0 + 398 * u, 74 * u, WHITE, WHITE, 0, 1);
    if (arrows) c.arrows(mx, y0 + 398 * u, 144 * u, 15 * u, true);
    float ty = y0 + 480 * u;
    for (const std::string& l : fe_wrap(L.tests[test], 22 * u, lx1 - lx0 - 72 * u)) {
        c.text(l, mx, ty, 22 * u, GT_RULE, GT_RULE, 0, 1);
        ty += 36 * u;
    }
}

void records(FeCanvas& c) {
    float u = c.u;
    int cls = post_class(), ses = std::clamp(g_records_session, 0, 7);
    c.brand = "GRAN TURISMO  LICENSE TEST";
    c.backdrop("fe_licence", 0.6f);
    c.header("LICENSE TEST", "RECORDS");
    test_panel(c, cls, ses, "SESSION", true);

    float rx0 = c.X0 + 88 * u + 508 * u, rx1 = c.X1 - 88 * u, y0 = 202 * u, y1 = 898 * u;
    c.tracked_text("RANK", rx0 + 28 * u, y0 - 22 * u, 15 * u, 1.5f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.tracked_text("DRIVER", rx0 + 196 * u, y0 - 22 * u, 15 * u, 1.5f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.tracked_text("TIME", rx1 - 36 * u, y0 - 22 * u, 15 * u, 1.5f * u, GT_AMBER_HI, GT_AMBER_HI, 1, 1);

    const uint32_t OCHRE = rgba(196, 148, 36);
    float rh = (y1 - y0) / 8.0f;
    c.rect(rx0, y0, rx1, y1, GT_BLACK, GT_BLACK);
    for (int i = 0; i < 8; i++) {
        float ry0 = y0 + i * rh, my = ry0 + rh * 0.5f;
        if (i > 0) c.rect(rx0 + 2 * u, ry0 - 0.8f * u, rx1 - 2 * u, ry0 + 0.8f * u, rgba(120, 96, 36, 150), rgba(120, 96, 36, 150));
        const Record& r = g_records[i];
        bool empty = r.name.empty();
        int aw = i == 0 ? 3 : i == 1 ? 2 : 1;
        c.text(std::to_string(i + 1), rx0 + 52 * u, my, 26 * u, empty ? DIM : GT_AMBER_HI, empty ? DIM : GT_AMBER_HI, 0, 1);
        if (empty) {
            c.text("- NO ENTRY -", (rx0 + rx1) * 0.5f + 20 * u, my, 20 * u, DIM, DIM, 0, 1);
            continue;
        }
        hd_trophy(c, aw, rx0 + 132 * u, my, rh * 0.68f);
        c.layer();
        c.text(r.name, rx0 + 196 * u, my, 24 * u, WHITE, WHITE, -1, 1);
        c.text(ms_text(r.ms), rx1 - 36 * u, my, 26 * u, GT_CREDITS, GT_CREDITS, 1, 1);
    }
    c.box_line(rx0, y0, rx1, y1, 2.4f * u, OCHRE);
    c.footer({{2, "Session"}, {1, "Back"}});
}

std::string card_title() {
    if (settings_flow()) {
        std::string l = g_settings_item;
        while (!l.empty() && (l.back() == '.' || l.back() == ' ')) l.pop_back();
        return l.empty() ? std::string("MEMORY CARD") : fe_upper(l);
    }
    if (g_post.cur >= 0 && g_post.cur < (int)g_post.items.size()) {
        std::string l = g_post.items[(size_t)g_post.cur].label;
        if (l.rfind("Save", 0) == 0) {
            if (l.size() > 4 && l.compare(l.size() - 4, 4, " ...") == 0) l.resize(l.size() - 4);
            return fe_upper(l);
        }
    }
    return "MEMORY CARD";
}

void card_car(FeCanvas& c, float px0, float py0, float px1, float py1) {
    float u = c.u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER_DIM);
    float sx0 = 46, sy0 = 92, sx1 = 274, sy1 = 182, k = std::min((px1 - px0 - 40 * u) / (sx1 - sx0), (py1 - py0 - 40 * u) / (sy1 - sy0));
    float cx = (px0 + px1) * 0.5f, cy = (py0 + py1) * 0.5f, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f);
    c.layer();
}

std::string row_label(std::string s) {
    while (!s.empty() && (s[0] == '-' || s[0] == ' ')) s.erase(0, 1);
    while (!s.empty() && (s.back() == '-' || s.back() == ' ')) s.pop_back();
    return s;
}

void card_files(FeCanvas& c) {
    float u = c.u;
    const Files& f = g_files_shown;
    c.brand = "GRAN TURISMO  MEMORY CARD";
    c.backdrop(settings_flow() ? "fe_race" : "fe_licence", 0.62f);
    c.header(settings_flow() ? "CAR SETTINGS" : "LICENSE TEST", card_title());
    float py0 = 164 * u, py1 = 898 * u;
    card_car(c, c.X0 + 88 * u, py0, c.X0 + 756 * u, py1);
    float rx0 = c.X0 + 792 * u, rx1 = c.X1 - 88 * u;
    c.rect(rx0, py0, rx1, py1, GT_BLACK, GT_BLACK);
    c.box_line(rx0, py0, rx1, py1, 1.8f * u, GT_AMBER_DIM);
    c.rect(rx0, py0, rx0 + 6 * u, py1, GT_AMBER, GT_AMBER);
    float tx = rx0 + 44 * u;
    std::string hint, choice;
    std::vector<std::string> stats;
    std::vector<CardText> info = f.info;
    std::stable_sort(info.begin(), info.end(), [](const CardText& a, const CardText& b) { return a.y < b.y; });
    for (const CardText& t : info) {
        if (t.y < 60) hint = t.s;
        else if (t.y >= 205) choice = t.s;
        else stats.push_back(t.s);
    }
    c.tracked_text("MEMORY CARD FILES", tx, py0 + 44 * u, 16 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float ry = py0 + 84 * u, rh = 64 * u, gap = 10 * u;
    int shown = std::min(f.nrows, 6);
    for (int i = 0; i < shown; i++, ry += rh + gap) {
        bool sel = f.row_item[i] == f.cur;
        std::vector<FileRow> r = f.rows[i];
        std::stable_sort(r.begin(), r.end(), [](const FileRow& a, const FileRow& b) { return a.x < b.x; });
        std::string main = r.empty() ? std::string() : row_label(r[0].s), rest;
        for (size_t k = 1; k < r.size(); k++) rest += (rest.empty() ? "" : "  ") + r[k].s;
        c.card(tx, ry, rx1 - 44 * u, ry + rh, sel, false, GT_AMBER);
        uint32_t tc = sel ? GT_AMBER_HI : WHITE, dc = sel ? GT_RULE : GT_SILVER;
        c.layer();
        c.text(fe_upper(main), tx + 44 * u, ry + rh * 0.5f, 23 * u, tc, tc, -1, 1);
        if (!rest.empty()) c.text(rest, rx1 - 72 * u, ry + rh * 0.5f, 19 * u, dc, dc, 1, 1);
    }
    if (f.count > shown) c.text("MORE BELOW", (tx + rx1 - 44 * u) * 0.5f, ry + 4 * u, 14 * u, DIM, DIM, 0, 1);
    if (!choice.empty()) c.text(choice, tx, py1 - 210 * u, 24 * u, WHITE, WHITE, -1, 1);
    float sy = py1 - 150 * u;
    for (const std::string& s : stats) {
        int a = 0, b = 0;
        size_t sl = s.find('/');
        if (sl != std::string::npos) {
            size_t st = s.rfind(' ', sl);
            a = atoi(s.c_str() + (st == std::string::npos ? 0 : st + 1));
            b = atoi(s.c_str() + sl + 1);
        }
        c.text(s, tx, sy, 19 * u, GT_SILVER, GT_SILVER, -1, 1);
        if (b > 0) {
            c.layer();
            c.meter(tx, sy + 22 * u, rx1 - 44 * u, sy + 34 * u, (float)a / (float)b, 20, GT_AMBER_HI);
        }
        sy += 58 * u;
    }
    c.footer({{3, "Choose"}, {0, "OK"}});
    if (!hint.empty()) c.text(hint, tx, py0 - 20 * u, 16 * u, GT_SILVER, GT_SILVER, -1, 1);
}

void card_keyboard(FeCanvas& c) {
    float u = c.u;
    const Keyboard& k = g_kb;
    bool settings = settings_flow(), licence = !settings && licence_flow(), arcade = !settings && !licence && gtmain_from_arcade();
    c.brand = arcade ? "GRAN TURISMO  ARCADE" : "GRAN TURISMO  SIMULATION MODE";
    bool replay = settings || kb_replay();
    c.backdrop(licence ? "fe_licence" : "fe_race", 0.66f);
    c.header(settings  ? "CAR SETTINGS"
             : licence ? "LICENSE TEST"
             : (arcade ? std::string("ARCADE") : std::string("GO RACE")) +
                   (gt_prerace_course().empty() ? std::string() : "  /  " + fe_upper(gt_prerace_course())),
             replay ? card_title() : std::string("NEW RECORD"));
    float x0 = c.X0 + 220 * u, x1 = c.X1 - 220 * u;
    c.tracked_text(settings_flow() ? "ENTER SETTINGS NAME" : replay ? "ENTER REPLAY NAME" : "ENTER DRIVER NAME",
                   x0, 182 * u, 16 * u, 2.0f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float fy0 = 208 * u, fy1 = 296 * u;
    c.rect(x0, fy0, x1, fy1, GT_BLACK, GT_BLACK);
    c.box_line(x0, fy0, x1, fy1, 2.0f * u, GT_AMBER);
    c.layer();
    float nx = x0 + 36 * u, cap = 38 * u, my = (fy0 + fy1) * 0.5f;
    c.text(k.name, nx, my, cap, WHITE, WHITE, -1, 1);
    int caret = std::clamp(k.caret, 0, (int)k.name.size());
    float cx = nx + c.text_w(k.name.substr(0, (size_t)caret), cap, 1) + 4 * u;
    if ((c.t / 20) % 2 == 0) c.rect(cx, my - cap * 0.58f, cx + 4 * u, my + cap * 0.58f, GT_AMBER_HI, GT_AMBER_HI);

    float ky0 = 338 * u, kh = 64 * u, kg = 10 * u, kw = (x1 - x0 - 15 * kg) / 16.0f;
    for (int row = 0; row < 6; row++)
        for (int col = 0; col < (row == 5 ? 15 : 16); col++) {
            bool sel = k.row == row && k.col == col;
            float a = x0 + col * (kw + kg), b = ky0 + row * (kh + kg);
            if (sel) {
                c.rect(a, b, a + kw, b + kh, GT_AMBER_HI, GT_AMBER_HI);
                c.box_line(a - 2 * u, b - 2 * u, a + kw + 2 * u, b + kh + 2 * u, 2.0f * u, WHITE);
            } else {
                c.rect(a, b, a + kw, b + kh, GT_BLACK, GT_BLACK);
                c.box_line(a, b, a + kw, b + kh, 1.4f * u, GT_AMBER_DIM);
            }
            c.layer();
            char ch = (char)(0x20 + 16 * row + col);
            uint32_t tc = sel ? GT_BLACK : WHITE;
            if (ch == ' ') c.text("SP", a + kw * 0.5f, b + kh * 0.5f, 15 * u, sel ? GT_BLACK : GT_SILVER, sel ? GT_BLACK : GT_SILVER, 0, 1);
            else c.text(std::string(1, ch), a + kw * 0.5f, b + kh * 0.5f, 26 * u, tc, tc, 0, 1);
        }
    bool end = k.row >= 6;
    float ey0 = ky0 + 6 * (kh + kg) + 18 * u, ex0 = (x0 + x1) * 0.5f - 190 * u, ex1 = (x0 + x1) * 0.5f + 190 * u;
    c.card(ex0, ey0, ex1, ey0 + kh, end, false, GT_AMBER_HI);
    c.layer();
    uint32_t ec = end ? GT_AMBER_HI : WHITE;
    c.text("END", (ex0 + ex1) * 0.5f + 8 * u, ey0 + kh * 0.5f, 26 * u, ec, ec, 0, 1);
    c.footer({{3, "Move"}, {0, end ? "Done" : "Type"}});
}

void card_dialog(FeCanvas& c) {
    float u = c.u;
    const Card& d = g_card_shown;
    c.brand = "GRAN TURISMO  MEMORY CARD";
    bool settings = settings_flow();
    c.backdrop(settings ? "fe_race" : "fe_licence", settings ? 0.5f : 0.62f);
    c.header(settings ? "CAR SETTINGS" : "LICENSE TEST", card_title());
    float px0 = c.X0 + 88 * u, px1 = c.X0 + 1044 * u, py0 = 164 * u, py1 = 898 * u;
    if (settings) {
        c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
        c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER_DIM);
        c.rect(px0, py0, px1, py0 + 5 * u, GT_AMBER, GT_AMBER);
        float cx = (px0 + px1) * 0.5f, cy = py0 + 270 * u;
        c.image("parttile_suspension", cx - 120 * u, cy - 120 * u, cx + 120 * u, cy + 120 * u);
        c.layer();
        c.tracked_text("CURRENT MACHINE", px0 + 44 * u, py1 - 190 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        std::string car = gt_prerace_car();
        float ccap = 32 * u, croom = px1 - px0 - 88 * u, cw = c.text_w(car, ccap, 1);
        if (cw > croom && cw > 0.0f) ccap *= croom / cw;
        c.text(car, px0 + 44 * u, py1 - 140 * u, ccap, WHITE, WHITE, -1, 1);
        c.text("Machine setup data stored in a memory card slot.", px0 + 44 * u, py1 - 84 * u, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
    } else {
        card_car(c, px0, py0, px1, py1);
    }

    float rx0 = px1 + 36 * u, rx1 = c.X1 - 88 * u;
    c.rect(rx0, py0, rx1, py1, GT_BLACK, GT_BLACK);
    c.box_line(rx0, py0, rx1, py1, 1.8f * u, GT_AMBER_DIM);
    c.rect(rx0, py0, rx0 + 6 * u, py1, GT_AMBER, GT_AMBER);
    float tx = rx0 + 44 * u, ty = py0 + 62 * u;
    icon(c, I_SAVE, tx + 18 * u, ty, 20 * u, GT_AMBER_HI);
    c.layer();
    c.tracked_text(d.title.empty() ? "MEMORY CARD" : fe_upper(d.title), tx + 54 * u, ty, 20 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    ty += 88 * u;
    std::vector<CardText> lines = d.lines;
    std::stable_sort(lines.begin(), lines.end(), [](const CardText& a, const CardText& b) { return a.y < b.y; });
    for (const CardText& l : lines)
        for (const std::string& w : fe_wrap(l.s, 30 * u, rx1 - tx - 44 * u)) {
            c.text(w, tx, ty, 30 * u, WHITE, WHITE, -1, 1);
            ty += 50 * u;
        }
    if (!d.choice_line.empty()) c.text(d.choice_line, tx, ty + 10 * u, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
    bool two = d.cur >= 0 && !d.opt[0].empty();
    if (two) {
        float by0 = py1 - 140 * u, by1 = py1 - 56 * u, gap = 28 * u, bw = (rx1 - tx - 44 * u - gap) * 0.5f;
        for (int i = 0; i < 2; i++) {
            bool sel = i == d.cur;
            float x0 = tx + i * (bw + gap), x1 = x0 + bw;
            c.card(x0, by0, x1, by1, sel, false, sel ? GT_AMBER_HI : GT_AMBER_DIM);
            uint32_t tc = sel ? GT_AMBER_HI : WHITE;
            c.layer();
            c.text(fe_upper(d.opt[i]), (x0 + x1) * 0.5f + 8 * u, (by0 + by1) * 0.5f, 24 * u, tc, tc, 0, 1);
        }
        c.footer({{2, "Choose"}, {0, "OK"}});
    } else {
        c.footer({});
    }
}

}  // namespace

void gt_brief_build(FeCanvas& c) { licence_brief(c); }
void gt_result_build(FeCanvas& c) { licence_result(c); }
void gt_prize_build(FeCanvas& c) { licence_prize(c); }
void gt_post_build(FeCanvas& c) { post_test(c); }
void gt_records_build(FeCanvas& c) { records(c); }
void gt_card_build(FeCanvas& c) { card_dialog(c); }
void gt_files_build(FeCanvas& c) { card_files(c); }
void gt_keyboard_build(FeCanvas& c) { card_keyboard(c); }

void gt_frame(FeCanvas& c, const char* art, float dim, const std::string& crumb, const std::string& title) {
    frame(c, art, dim, crumb, title);
}
void gt_rail(FeCanvas& c, int first, bool shortcuts) { rail(c, first, shortcuts); }
void gt_rail_flush(FeCanvas& c) {
    if (!g_rail_tag.name) return;
    float u = c.u, x = g_rail_tag.x, y = g_rail_tag.y;
    c.layer();
    float w = c.text_w(g_rail_tag.name, 17 * u, 1) + 28 * u;
    c.rrect(x + 8 * u, y - 16 * u, x + 8 * u + w, y + 16 * u, 4 * u, GT_AMBER_HI, GT_AMBER_HI);
    c.text(g_rail_tag.name, x + 22 * u, y, 17 * u, GT_BLACK, GT_BLACK, -1, 1);
    g_rail_tag.name = nullptr;
}
void gt_lic_badge(FeCanvas& c, int cls, float cx, float cy, float s, bool dim) { lic_badge(c, cls, cx, cy, s, dim); }
int gt_cursor() { return cursor(); }

void gt_screen_build(FeCanvas& c) {
    if (gt_dealer_build(c)) return;
    if (gt_race_build(c)) return;
    switch (mem_r32(SCR_ID)) {
    case S_LIC_CLASSES: licence_classes(c); return;
    case S_LIC_B: licence_tests(c, 0); return;
    case S_LIC_A: licence_tests(c, 1); return;
    case S_LIC_IA: licence_tests(c, 2); return;
    case S_MTEST: machine_test(c); return;
    case S_MT_400: machine_test_entry(c, 0); return;
    case S_MT_1000: machine_test_entry(c, 1); return;
    case S_MT_MAX: machine_test_entry(c, 2); return;
    case S_WASH: car_wash(c); return;
    case S_MESSAGE: licence_needed(c); return;
    }
    // debug (GT_GTSCR_ALL): the native picture's sprites and strings mapped into a 4:3 panel
    float u = c.u, k = 2.0f * u, cx = c.X0 + 960 * u, cy = 540 * u;
    auto X = [&](float x) { return cx + (x - 320.0f) * k; };
    auto Y = [&](float y) { return cy + (y - 240.0f) * k; };
    c.rect(0, 0, c.W, c.H, rgba(20, 24, 34), rgba(4, 5, 8));
    for (const FeSprite& p : fe_sprites()) {
        if (p.w <= 32 && p.h <= 32 && fe_glyph_char(p.u, p.v, p.w, p.h)) continue;
        c.sprite(p.x0 * 0.5f, p.y0 * 0.5f, p.x1 * 0.5f, p.y1 * 0.5f, X(p.x0), Y(p.y0), X(p.x1), Y(p.y1));
    }
    c.layer();
    for (const FeString& p : fe_strings())
        c.text(p.s, X((float)p.x0), Y((p.y0 + p.y1) * 0.5f), std::max(10 * u, p.cap * k), WHITE, WHITE, -1, 1);
}

namespace {
std::string commas(int64_t v) {
    if (v < 0) v = 0;
    std::string d = std::to_string(v), o;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += ',';
        o += d[i];
    }
    return o;
}
std::string ordinal(int n) {
    const char* suf = (n % 100 >= 11 && n % 100 <= 13) ? "TH" : n % 10 == 1 ? "ST" : n % 10 == 2 ? "ND" : n % 10 == 3 ? "RD" : "TH";
    return std::to_string(n) + suf;
}
}  // namespace

// The prize money after a GT mode race: the place, then the prize counting
// into the bank as the game does (its timer drives the rows and the prompt).
// At a championship's end (flags bit 0) the place is the series standing and
// gets the trophy in its metal.
void gt_race_prize_build(FeCanvas& c) {
    const RacePrize& p = g_rprize;
    float u = c.u;
    bool champ = (p.flags & 1) != 0;
    bool pole = !champ && p.kind == 0 && p.place == 0;
    int place = std::clamp(p.place, 0, 15) + 1;
    int metal = pole || place == 1 ? 3 : place == 2 ? 2 : place == 3 ? 1 : 0;
    c.brand = "GRAN TURISMO  SIMULATION MODE";
    c.backdrop("fe_race", 0.62f);
    c.header("GO RACE", champ ? "CHAMPIONSHIP BONUS" : pole ? "POLE POSITION" : "RACE RESULT");
    auto fade = [&](int at) { return std::clamp((p.timer - at) / 12.0f, 0.0f, 1.0f); };
    auto with = [](uint32_t col, float f) { return (col & 0x00FFFFFFu) | ((uint32_t)(((col >> 24) & 0xFF) * f) << 24); };

    float cx = c.X0 + 960 * u, x0 = cx - 720 * u, x1 = cx + 720 * u, y0 = 180 * u, y1 = 884 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 3.0f * u, GT_AMBER);
    c.box_line(x0 + 10 * u, y0 + 10 * u, x1 - 10 * u, y1 - 10 * u, 1.0f * u, GT_AMBER_DIM);
    c.layer();

    float lx = x0 + 310 * u, ly = (y0 + y1) * 0.5f;
    float fp = fade(54);
    if (fp > 0) {
        const Metal& m = kMetal[metal];
        uint32_t light = metal == 0 ? WHITE : rgba((int)m.l[0], (int)m.l[1], (int)m.l[2]);
        uint32_t lc = light & 0x00FFFFFFu;
        c.disc(lx, ly - 24 * u, 220 * u, lc | ((uint32_t)(26 * fp) << 24), lc);
        c.layer();
        if (champ && metal) {
            hd_trophy(c, metal, lx, ly - 66 * u, 310 * u * (0.86f + 0.14f * fp), (int)(255 * fp));
            c.layer();
            c.text(ordinal(place), lx, ly + 154 * u, 68 * u, with(light, fp), with(light, fp), 0, 1);
            c.tracked_text("OVERALL STANDING", lx, ly + 214 * u, 17 * u, 2.0f * u, with(GT_SILVER, fp), with(GT_SILVER, fp), 0, 1);
        } else {
            c.text(pole ? "POLE" : ordinal(place), lx, ly - 24 * u, 136 * u * (0.9f + 0.1f * fp), with(light, fp), with(light, fp), 0, 1);
            c.tracked_text(champ ? "OVERALL STANDING" : pole ? "FASTEST QUALIFIER" : "FINISHING POSITION",
                           lx, ly + 88 * u, 18 * u, 2.0f * u, with(GT_SILVER, fp), with(GT_SILVER, fp), 0, 1);
        }
    }
    c.rect(x0 + 610 * u, y0 + 64 * u, x0 + 612 * u, y1 - 64 * u, GT_AMBER_DIM, GT_AMBER_DIM);

    float rx0 = x0 + 686 * u, rx1 = x1 - 76 * u;
    float f1 = fade(66), f2 = fade(78), f3 = fade(90);
    if (f1 > 0) {
        c.tracked_text(champ ? "CHAMPIONSHIP BONUS" : pole ? "POLE POSITION BONUS" : "PRIZE MONEY",
                       rx0, y0 + 118 * u, 18 * u, 2.0f * u, with(GT_AMBER_HI, f1), with(GT_AMBER_HI, f1), -1, 1);
        c.text(commas(p.first) + " Cr.", rx0, y0 + 198 * u, 68 * u, with(GT_CREDITS, f1), with(GT_CREDITS, f1), -1, 1);
    }
    if (f2 > 0) {
        float by = y0 + 308 * u;
        c.rect(rx0, by, rx1, by + 1.5f * u, with(GT_AMBER_DIM, f2), with(GT_AMBER_DIM, f2));
        float k = p.first > 0 ? std::clamp(1.0f - (float)p.left / (float)p.first, 0.0f, 1.0f) : 1.0f;
        float bt = by + 38 * u, bb = bt + 14 * u;
        c.rect(rx0, bt, rx1, bb, with(rgba(48, 34, 8), f2), with(rgba(48, 34, 8), f2));
        c.box_line(rx0, bt, rx1, bb, 1.2f * u, with(GT_AMBER_DIM, f2));
        if (k > 0) c.rect(rx0, bt, rx0 + (rx1 - rx0) * k, bb, with(GT_AMBER_HI, f2), with(GT_AMBER_HI, f2));
        c.text(p.left > 0 ? "REMAINING  " + commas(p.left) + " Cr." : "CREDITED TO ACCOUNT",
               rx1, bb + 30 * u, 17 * u, with(GT_SILVER, f2), with(GT_SILVER, f2), 1, 1);
    }
    if (f3 > 0) {
        float sy = y0 + 480 * u;
        c.tracked_text("TOTAL CREDITS", rx0, sy, 18 * u, 2.0f * u, with(GT_RULE, f3), with(GT_RULE, f3), -1, 1);
        bool counting = p.left > 0 && p.timer >= 130;
        uint32_t vc = counting ? GT_AMBER_HI : GT_CREDITS;
        c.text(commas((int64_t)p.total - p.left) + " Cr.", rx0, sy + 78 * u, 60 * u, with(vc, f3), with(vc, f3), -1, 1);
    }
    if (p.timer >= 170) c.footer({{0, "Continue"}});
    else if (p.timer >= 130 && p.left > 0) c.footer({{0, "Skip"}});
}

namespace {
uint32_t fade_col(uint32_t col, float f) { return (col & 0x00FFFFFFu) | ((uint32_t)(((col >> 24) & 0xFF) * f) << 24); }
constexpr uint32_t PRIZE_GOLD = rgba(255, 214, 130), PRIZE_GOLD_D = rgba(255, 170, 60);

// Purist GT1 championship & prize car showcase frame: pure pitch-black void,
// authentic GT1 top & bottom horizontal silver rules, and a crisp double-line
// ochre-amber architectural vector frame (no rotating cartoon sunbeams).
void champ_frame(FeCanvas& c, const char* title, float& cx, float& x0, float& x1, float& y0, float& y1) {
    float u = c.u, hx0 = c.X0 + 88 * u, hx1 = c.X1 - 88 * u;
    c.brand = "GRAN TURISMO  SIMULATION";
    c.rect(0, 0, c.W, c.H, GT_BLACK, GT_BLACK);
    c.text("GO RACE", hx0, 56 * u, 33 * u, GT_RULE, GT_RULE, -1, 1);
    c.text(fe_upper(title), hx1, 56 * u, 33 * u, WHITE, WHITE, 1, 1);
    c.rect(hx0, 96 * u, hx1, 98.5f * u, GT_RULE, GT_RULE);
    c.rect(hx0, 954 * u, hx1, 956.5f * u, GT_RULE, GT_RULE);
    c.tracked_text("GRAN TURISMO  SIMULATION", hx0, 1016 * u, 18 * u, 2.5f * u, GT_GREY, GT_GREY, -1, 1);

    cx = c.X0 + 960 * u;
    x0 = cx - 680 * u; x1 = cx + 680 * u;
    y0 = 160 * u; y1 = 892 * u;
    c.box_line(x0, y0, x1, y1, 3.2f * u, GT_AMBER);
    c.box_line(x0 + 12 * u, y0 + 12 * u, x1 - 12 * u, y1 - 12 * u, 1.2f * u, GT_AMBER_DIM);
    // Corner architectural ticks
    float tk = 24 * u;
    for (float sx : {-1.0f, 1.0f})
        for (float sy : {-1.0f, 1.0f}) {
            float px = sx < 0 ? x0 : x1, py = sy < 0 ? y0 : y1;
            c.rect(sx < 0 ? px : px - tk, sy < 0 ? py : py - 6 * u, sx < 0 ? px + tk : px, sy < 0 ? py + 6 * u : py, GT_AMBER_HI, GT_AMBER_HI);
        }
    c.layer();
}
void champ_rays(FeCanvas& c, float cx, float gy, float r, float f) {
    // Subtle dark-room showroom radial spotlight instead of cartoon rays
    const uint32_t glow = rgba(224, 146, 0, 0);
    c.disc(cx, gy + r * 0.14f, r * 0.56f, glow | ((uint32_t)(28 * f) << 24), glow);
}
const char* code_logo(const std::string& code) {
    switch (code.empty() ? 0 : code[0]) {
    case 't': return "toyota";
    case 'n': return "nissan";
    case 'm': return "mitsubishi";
    case 'h': return "honda";
    case 'a': return "mazda";
    case 's': return "subaru";
    case 'l': return "aston";
    case 'd': return "dodge";
    case 'c': return "chevrolet";
    case 'v': return "tvr";
    }
    return nullptr;
}
}  // namespace

// "You Are The Series Champion!": the gold trophy in HD in place of the
// game's turning model, the lines at the game's times.
void gt_champion_build(FeCanvas& c) {
    float u = c.u, cx, x0, x1, y0, y1;
    int timer = g_champ_timer;
    auto fade = [&](int at) { return std::clamp((timer - at) / 12.0f, 0.0f, 1.0f); };
    champ_frame(c, "CONGRATULATIONS!", cx, x0, x1, y0, y1);

    float gy = y0 + 250 * u, fc = fade(0);
    champ_rays(c, cx, gy, 520 * u, fc);
    c.layer();
    hd_trophy(c, 3, cx, gy, 360 * u * (0.85f + 0.15f * fc), (int)(255 * fc));
    c.layer();

    float f1 = fade(30), f2 = fade(42);
    if (f1 > 0) c.text("YOU ARE THE", cx, y1 - 190 * u, 24 * u, fade_col(ACCENT, f1), fade_col(rgba(255, 150, 80), f1), 0, 1);
    if (f2 > 0)
        c.text("SERIES CHAMPION!", cx, y1 - 116 * u, 70 * u * (0.92f + 0.08f * f2), fade_col(PRIZE_GOLD, f2), fade_col(PRIZE_GOLD_D, f2), 0, 0, 0, 3 * u);
    if (timer >= 90) c.footer({{0, "Continue"}});
}

// "You Have a New Car!": purist high-res GT1 prize showcase on pure black.
void gt_new_car_build(FeCanvas& c) {
    float u = c.u, cx, x0, x1, y0, y1;
    int timer = g_newcar_timer;
    bool bonus = g_newcar_kind == 1;
    if (const char* prev = dev_env("GT_PREVIEW_NEWCAR"); prev && *prev) {
        g_prize_car = prev;
        timer = 120;
        bonus = false;
    }
    const std::string& code = g_prize_car;
    auto fade = [&](int at) { return std::clamp((timer - at) / 10.0f, 0.0f, 1.0f); };
    champ_frame(c, bonus ? "BONUS ITEM" : "PRIZE CAR", cx, x0, x1, y0, y1);

    float f1 = fade(0);
    c.tracked_text(bonus ? "BONUS ITEM ACQUIRED!" : "YOU HAVE A NEW CAR!", cx, y0 + 82 * u, 46 * u, 3.0f * u,
                   fade_col(GT_AMBER_HI, f1), fade_col(GT_AMBER, f1), 0, 1);
    c.rect(cx - 260 * u, y0 + 128 * u, cx + 260 * u, y0 + 130 * u, fade_col(GT_AMBER_DIM, f1), fade_col(GT_AMBER_DIM, f1));
    if (bonus) {
        if (timer >= 60) c.footer({{0, "Continue"}});
        return;
    }

    // Turntable spotlight + HD prize car
    float gy = y0 + 368 * u, ph = 310 * u, pw = ph * 560.0f / 264.0f, fc = fade(6);
    champ_rays(c, cx, gy, 480 * u, fc);
    c.disc(cx, gy + ph * 0.43f, pw * 0.40f, rgba(255, 255, 255, (int)(22 * fc)), rgba(255, 255, 255, 0));
    c.layer();
    float py0 = gy - ph * 0.5f, slide = (1 - fc) * 48 * u;
    if (!code.empty())
        c.image("car_" + code, cx - pw * 0.5f + slide, py0, cx + pw * 0.5f + slide, py0 + ph, rgba(255, 255, 255, (int)(255 * fc)));
    else
        c.image("car_covered", cx - pw * 0.5f, py0, cx + pw * 0.5f, py0 + ph, rgba(255, 255, 255, (int)(235 * fc)));
    c.layer();

    // Crisp upright Helvetica model plate + amber garage delivery badge
    float ny = y1 - 152 * u, f3 = fade(16);
    if (f3 > 0) {
        c.rect(cx - 380 * u, ny - 58 * u, cx + 380 * u, ny - 56.5f * u, fade_col(rgba(224, 146, 0, 110), f3),
               fade_col(rgba(224, 146, 0, 110), f3));
        std::string name = gtmain_car_name(code);
        if (name.empty() && !code.empty()) {
            int cid = fe_gt_car_id(code);
            if (cid >= 0) name = fe_gt_car(cid).name;
        }
        std::string nm = name.empty() ? std::string("A NEW CAR") : fe_upper(name);
        float cap = 42 * u, room = x1 - x0 - 280 * u;
        float w = c.text_w(nm, cap, 1);
        if (w > room) { cap *= room / w; w = room; }
        const char* logo = code_logo(code);
        float ls = 64 * u, gap = 24 * u, tw = w + (logo ? ls + gap : 0), tx = cx - tw * 0.5f;
        if (logo) {
            c.logo(logo, tx + ls * 0.5f, ny, ls, rgba(255, 255, 255, (int)(255 * f3)));
            tx += ls + gap;
        }
        c.layer();
        c.text(nm, tx, ny, cap, fade_col(WHITE, f3), fade_col(GT_RULE, f3), -1, 1);

        float by = ny + 68 * u;
        float tw_chk = c.tracked_text("CHECK YOUR GARAGE", cx, by, 17 * u, 2.2f * u, fade_col(GT_AMBER_HI, f3), fade_col(GT_AMBER_HI, f3), 0, 1);
        float bw = tw_chk + 56 * u;
        c.rrect_line(cx - bw * 0.5f, by - 20 * u, cx + bw * 0.5f, by + 20 * u, 4 * u, 1.8f * u, fade_col(GT_AMBER, f3));
    }
    if (timer >= 60) c.footer({{0, "Continue"}});
}
#endif

