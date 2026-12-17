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
extern "C" void gtmain_8001ee20(CPU* c);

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
        // ...only when they are whole: a slow game frame spreads its strings over two
        // of ours (code without the title, then the title and the rest of the words),
        // and a half without the title ended the briefing for a frame, which let the
        // game's own picture through (a one-frame flash, mostly after Try Again)
        const Brief& p = g_brief_pending;
        bool whole = !p.code.empty() && !p.title.empty() &&
                     (p.title != g_brief_shown.title || p.words.size() >= g_brief_shown.words.size());
        if (whole) g_brief_shown = std::move(g_brief_pending);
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
        // with a car won (bit 1) and GT_FORCE_PRIZECAR set, put that car into the
        // garage through the game's own 0x8001EE20, as a real championship does
        static const char* car = dev_env("GT_FORCE_PRIZECAR");
        if ((flags & 2) && car && *car) {
            uint32_t r[32];
            std::copy(c->r, c->r + 32, r);
            uint32_t hi = c->hi, lo = c->lo;
            uint32_t sp = (c->r[29] - 256) & ~7u;   // events keep running: the add may wait on the CD
            for (int i = 0; i < 8; i++) mem_w8(sp + 64 + (uint32_t)i, i < (int)strlen(car) ? (uint8_t)car[i] : 0);
            c->r[29] = sp;
            c->r[4] = sp + 64;
            gtmain_8001ee20(c);
            rt_log(0, "forced prize car %s added -> %d", car, (int)c->r[2]);
            std::copy(r, r + 32, c->r);
            c->hi = hi; c->lo = lo;
        }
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

// ---- shared parts -------------------------------------------------------------------

// Credits, day and the car in use at the header's right.
void status(FeCanvas& c, bool car_line = true) {
    float u = c.u, x = c.X1 - 96 * u;
    std::string cr = fe_credits_text(mem_r32(CREDITS));
    c.text("CREDITS", x, 58 * u, 16 * u, DIM, DIM, 1, 1);
    float w = c.text(cr, x, 96 * u, 34 * u, WHITE, SOFT, 1, 0, 0, 2 * u);
    float dx = x - std::max(w, c.text_w("CREDITS", 16 * u, 1)) - 56 * u;
    c.text("DAY", dx, 58 * u, 16 * u, DIM, DIM, 1, 1);
    c.text(std::to_string(mem_r32(DAYS)), dx, 96 * u, 34 * u, WHITE, SOFT, 1, 0, 0, 2 * u);
    if (!car_line) return;
    FeGtCar car = fe_gt_current_car();
    if (car.ok) {
        float tw = c.text(car.name, x, 138 * u, 18 * u, SOFT, SOFT, 1, 1);
        if (car.logo) c.logo(car.logo, x - tw - 26 * u, 138 * u, 34 * u);
    }
}

// A round icon button: EXIT and GTMENU's four shortcuts.
enum Icon { I_EXIT, I_MAP, I_RACE, I_HOME, I_SAVE, I_WASH, I_GO };
void icon(FeCanvas& c, Icon k, float cx, float cy, float r, uint32_t col) {
    float u = r / 30.0f;
    switch (k) {
    case I_EXIT: {   // an arrow out of a door frame
        c.line(cx - 4 * u, cy - 14 * u, cx - 4 * u, cy + 14 * u, 3.2f * u, col);
        c.line(cx - 4 * u, cy - 14 * u, cx + 10 * u, cy - 14 * u, 3.2f * u, col);
        c.line(cx - 4 * u, cy + 14 * u, cx + 10 * u, cy + 14 * u, 3.2f * u, col);
        c.line(cx + 2 * u, cy, cx + 18 * u, cy, 3.2f * u, col);
        c.quad(cx - 15 * u, cy, cx - 3 * u, cy - 9 * u, cx - 3 * u, cy + 9 * u, cx - 15 * u, cy, col, col);
        c.line(cx - 4 * u, cy, cx + 4 * u, cy, 3.2f * u, col);
        break;
    }
    case I_MAP: {   // a folded map with a pin
        float x0 = cx - 17 * u, x1 = cx + 17 * u, y0 = cy - 12 * u, y1 = cy + 14 * u, a = (x1 - x0) / 3;
        for (int i = 0; i < 3; i++) {
            float lx = x0 + a * i, rx = lx + a, sk = (i % 2 ? -3 : 3) * u;
            c.quad(lx, y0 + sk, rx, y0 - sk, rx, y1 - sk, lx, y1 + sk, col, col);
        }
        c.disc(cx + 3 * u, cy - 4 * u, 6 * u, rgba(30, 32, 40), rgba(30, 32, 40));
        c.disc(cx + 3 * u, cy - 4 * u, 3 * u, ACCENT, ACCENT);
        break;
    }
    case I_RACE: {   // a chequered flag on its pole
        c.line(cx - 15 * u, cy - 16 * u, cx - 15 * u, cy + 18 * u, 3 * u, col);
        float fx = cx - 13 * u, fy = cy - 16 * u, s = 7 * u;
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 4; i++)
                if ((i + j) % 2 == 0) c.rect(fx + i * s, fy + j * s, fx + (i + 1) * s, fy + (j + 1) * s, col, col);
        c.line(fx, fy, fx + 4 * s, fy, 1.2f * u, col);
        c.line(fx, fy + 3 * s, fx + 4 * s, fy + 3 * s, 1.2f * u, col);
        c.line(fx + 4 * s, fy, fx + 4 * s, fy + 3 * s, 1.2f * u, col);
        break;
    }
    case I_HOME: {   // a house
        c.quad(cx, cy - 18 * u, cx + 19 * u, cy - 2 * u, cx - 19 * u, cy - 2 * u, cx, cy - 18 * u, col, col);
        c.rect(cx - 13 * u, cy - 3 * u, cx + 13 * u, cy + 16 * u, col, col);
        c.rect(cx - 4 * u, cy + 4 * u, cx + 4 * u, cy + 16 * u, rgba(30, 32, 40), rgba(30, 32, 40));
        break;
    }
    case I_SAVE: {   // a memory card
        c.rrect(cx - 13 * u, cy - 17 * u, cx + 13 * u, cy + 17 * u, 3 * u, col, col);
        c.rect(cx - 8 * u, cy - 12 * u, cx + 8 * u, cy - 2 * u, rgba(30, 32, 40), rgba(30, 32, 40));
        for (int i = 0; i < 4; i++) c.rect(cx - 9 * u + i * 5 * u, cy + 9 * u, cx - 6 * u + i * 5 * u, cy + 15 * u, rgba(30, 32, 40), rgba(30, 32, 40));
        break;
    }
    case I_WASH: {   // water drops
        auto drop = [&](float x, float y, float s) {
            c.quad(x, y - s * 1.7f, x + s * 0.8f, y - s * 0.3f, x - s * 0.8f, y - s * 0.3f, x, y - s * 1.7f, col, col);
            c.disc(x, y, s, col, col);
        };
        drop(cx - 7 * u, cy + 2 * u, 9 * u);
        drop(cx + 10 * u, cy - 6 * u, 6 * u);
        drop(cx + 9 * u, cy + 12 * u, 4.5f * u);
        break;
    }
    case I_GO: {   // a play arrow
        c.quad(cx - 9 * u, cy - 15 * u, cx + 16 * u, cy, cx - 9 * u, cy + 15 * u, cx - 9 * u, cy - 15 * u, col, col);
        break;
    }
    }
}

const char* kRailName[4] = {"EXIT", "MAP", "GO RACE", "MY HOME"};
// The selected rail button's name tag reaches into the page, so it is drawn last, over the
// page's cards and pictures (gt_rail_flush, from fe_build).
struct RailTag { const char* name; float x, y; };
RailTag g_rail_tag = {nullptr, 0, 0};
// EXIT (button `first`) and, with shortcuts, the three after it, down the left side (the
// game's fourth, Load & Save, is taken out: progress saves itself).
void rail(FeCanvas& c, int first, bool shortcuts) {
    float u = c.u, x = c.X0 + 96 * u + 34 * u, y = 268 * u, r = 34 * u;
    int cur = gt_lic_cursor(mem_r32(SCR_ID) & 0xFFFF);
    for (int i = 0; i < (shortcuts ? 4 : 1); i++, y += 92 * u) {
        bool sel = cur == first + i;
        if (i == 0) {   // EXIT: the Simulation Home screen's own badge, ringed when selected
            if (sel) {
                c.disc(x, y, r * 1.7f, rgba(255, 112, 28, 70), rgba(255, 112, 28, 0));
                c.disc(x, y, r + 4 * u, ACCENT, ACCENT);
                g_rail_tag = {kRailName[0], x + r, y};
            }
            fe_gt_exit_icon(c, x, y, r);
            continue;
        }
        if (sel) {
            c.disc(x, y, r * 1.7f, rgba(255, 112, 28, 70), rgba(255, 112, 28, 0));
            c.disc(x, y, r + 4 * u, ACCENT, ACCENT);
            c.disc(x, y, r, rgba(250, 251, 255), rgba(212, 218, 232));
            g_rail_tag = {kRailName[i], x + r, y};
        } else {
            c.disc(x, y, r + 2 * u, rgba(255, 255, 255, 40), rgba(255, 255, 255, 40));
            c.disc(x, y, r, rgba(22, 24, 32, 235), rgba(10, 11, 15, 235));
        }
        icon(c, (Icon)i, x, y, r * 0.8f, sel ? rgba(16, 18, 24) : SOFT);
    }
}

// A licence emblem: B on blue, A on red, International A framed in red with its word.
void lic_badge(FeCanvas& c, int cls, float cx, float cy, float s, bool dim = false) {
    float h = s * 0.5f, r = s * 0.14f;
    uint32_t a = dim ? 150 : 255;
    auto A = [&](uint32_t col) { return (col & 0x00FFFFFFu) | (a << 24); };
    if (cls == 2) {
        c.rrect(cx - h, cy - h * 0.78f, cx + h, cy + h * 0.78f, r, A(LIC_RED), A(LIC_RED_D));
        c.rrect(cx - h * 0.9f, cy - h * 0.68f, cx + h * 0.9f, cy + h * 0.68f, r * 0.7f, A(rgba(250, 250, 252)), A(rgba(206, 210, 220)));
        c.text("A", cx, cy - h * 0.08f, s * 0.52f, A(rgba(40, 42, 50)), A(rgba(10, 11, 14)), 0, 0);
        c.text("INTERNATIONAL", cx, cy + h * 0.5f, s * 0.07f, A(LIC_RED), A(LIC_RED), 0, 1);
    } else {
        uint32_t c0 = cls == 0 ? LIC_BLUE : LIC_RED, c1 = cls == 0 ? LIC_BLUE_D : LIC_RED_D;
        c.rrect(cx - h, cy - h * 0.78f, cx + h, cy + h * 0.78f, r, A(c0), A(c1));
        c.text(cls == 0 ? "B" : "A", cx, cy, s * 0.62f, A(WHITE), A(rgba(214, 220, 232)), 0, 0, 0, s * 0.02f);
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

void frame(FeCanvas& c, const char* art, float dim, const std::string& crumb, const std::string& title) {
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop(art, dim);
    // shade the left side for the rail
    c.quad(0, 0, c.X0 + 420 * c.u, 0, c.X0 + 300 * c.u, c.H, 0, c.H, rgba(0, 0, 0, 120), rgba(0, 0, 0, 150), 120 * c.u);
    c.header(crumb, title);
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
// A cup on a plinth in the award's metal (0 none: a faint ghost, 1 bronze,
// 2 silver, 3 gold), s = its height, centred on (cx, cy). Each part is a
// surface of revolution seen a little from above, drawn as quads lit like
// polished metal (a key light from the upper left, a dark reflected band, a
// rim light at the right).
struct Metal { float d[3], l[3]; };
const Metal kMetal[5] = {
    {{40, 44, 54}, {118, 124, 140}},    // not cleared
    {{78, 34, 12}, {240, 160, 104}},    // bronze
    {{70, 76, 90}, {242, 246, 252}},    // silver
    {{104, 56, 2}, {255, 216, 86}},     // gold
    {{92, 10, 8}, {255, 110, 84}},      // red anodised (the GT League's Sunday Cup)
};
uint32_t metal_col(int a, float n, float v, int alpha, float k = 1.0f) {
    const Metal& m = kMetal[std::clamp(a, 0, 4)];
    n = std::clamp(n, -1.0f, 1.0f);
    float nz = std::sqrt(std::max(0.0f, 1 - n * n));
    float diff = std::max(0.0f, n * -0.5f + nz * 0.866f);
    float spec = std::pow(diff, 28.0f);
    float band = 0.42f * std::exp(-((n - 0.28f) / 0.16f) * ((n - 0.28f) / 0.16f));
    float rim = 0.38f * std::pow(std::max(0.0f, n), 5.0f);
    float t = std::clamp(0.08f + 0.92f * diff * diff - band + rim, 0.0f, 1.0f) * (1 - 0.28f * v) * k;
    int o[3];
    for (int i = 0; i < 3; i++) {
        float x = m.d[i] + (m.l[i] - m.d[i]) * t;
        x += (255 - x) * spec * (a ? 0.92f : 0.3f);
        o[i] = (int)std::clamp(x, 0.0f, 255.0f);
    }
    return rgba(o[0], o[1], o[2], alpha);
}
// A surface of revolution from y0 to y1 with half width w(t), t 0..1 down it:
// the front half of each ring (a circle seen from above: an ellipse e * w tall).
// The trophy is built once into one MESH item (thousands of quads: as separate
// items they cost ms per frame to make and copy, the GT League page has four).
struct TrophyMesh {
    std::vector<float> pts;
    std::vector<uint32_t> cols;
    void quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, uint32_t c0, uint32_t c1) {
        pts.insert(pts.end(), {ax, ay, bx, by, cx, cy, dx, dy});
        cols.push_back(c0);
        cols.push_back(c1);
    }
    void line(float x0, float y0, float x1, float y1, float w, uint32_t c) {   // as hud_hd draws a LINE
        float dx = x1 - x0, dy = y1 - y0, l = std::sqrt(dx * dx + dy * dy);
        if (l <= 0) return;
        float nx = -dy / l * w * 0.5f, ny = dx / l * w * 0.5f;
        quad(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, c, c);
    }
};
template <class F>
void metal_rev(TrophyMesh& c, int a, float cx, float y0, float y1, F w, int cols, int rows, int alpha, float e, float k = 1.0f) {
    const float pi = 3.14159265f;
    for (int j = 0; j < rows; j++) {
        float t0 = (float)j / rows, t1 = (float)(j + 1) / rows;
        float ya = y0 + (y1 - y0) * t0, yb = y0 + (y1 - y0) * t1, wa = w(t0), wb = w(t1);
        for (int i = 0; i < cols; i++) {
            float n0 = -std::cos(pi * i / cols), n1 = -std::cos(pi * (i + 1) / cols), nm = -std::cos(pi * (i + 0.5f) / cols);
            float s0 = std::sqrt(std::max(0.0f, 1 - n0 * n0)), s1 = std::sqrt(std::max(0.0f, 1 - n1 * n1));
            c.quad(cx + n0 * wa, ya + e * wa * s0, cx + n1 * wa, ya + e * wa * s1, cx + n1 * wb, yb + e * wb * s1,
                   cx + n0 * wb, yb + e * wb * s0, metal_col(a, nm, t0 * 0.5f, alpha, k), metal_col(a, nm, t1 * 0.5f, alpha, k));
        }
    }
}
// The cup centred on (0, 0) (a: the metal, already clamped; alpha: already for a ghost).
void trophy_mesh(TrophyMesh& c, int a, float s, int alpha) {
    const float pi = 3.14159265f, E = 0.24f, cx = 0;
    int cols = std::clamp((int)(s / 4), 12, 128), rows = std::clamp((int)(s / 40), 4, 14);
    float cy = 0.1f * s;   // no plinth: the cup (top .. foot) centred on cy
    float top = cy - 0.5f * s, W = 0.30f * s, lip = 0.035f * s, bowl = 0.40f * s;
    float b0 = top + lip, b1 = b0 + bowl;                       // the bowl
    float st1 = cy + 0.17f * s, f1 = cy + 0.255f * s, fr1 = cy + 0.285f * s;
    // the foot: its rim, then the flare up to the stem
    metal_rev(c, a, cx, f1, fr1, [&](float) { return 0.215f * s; }, cols, 1, alpha, E, 0.9f);
    metal_rev(c, a, cx, st1, f1, [&](float t) { return 0.05f * s + 0.16f * s * t * t; }, cols, rows, alpha, E);
    // the stem with a knot
    metal_rev(c, a, cx, b1 - 0.01f * s, st1, [&](float t) {
        float k = (t - 0.42f) / 0.13f;
        return 0.038f * s + 0.04f * s * std::exp(-k * k) + 0.03f * s * std::max(0.0f, 1 - t * 6);
    }, cols / 2 + 4, rows * 2, alpha, E);
    // handles, behind the bowl's edge: a round tube looping out from each side, shaded across in bands
    for (int side = -1; side <= 1; side += 2) {
        const int n = std::clamp((int)(s / 10), 12, 48);
        std::vector<float> px(n + 1), py2(n + 1), nx(n + 1), ny(n + 1), hw(n + 1);
        for (int i = 0; i <= n; i++) {
            float q = (float)i / n, an = -pi * 0.5f + pi * q;
            px[i] = cx + side * (W * 0.78f + std::cos(an) * W * 0.5f);
            py2[i] = b0 + 0.07f * s + bowl * 0.27f + std::sin(an) * bowl * 0.27f;
            hw[i] = s * (0.026f - 0.009f * q);
        }
        for (int i = 0; i <= n; i++) {   // normals, pointing up / out (towards the light on the left handle)
            int i0 = std::max(0, i - 1), i1 = std::min(n, i + 1);
            float dx = px[i1] - px[i0], dy = py2[i1] - py2[i0], l = std::sqrt(dx * dx + dy * dy);
            nx[i] = l > 0 ? -dy / l : 0;
            ny[i] = l > 0 ? dx / l : 0;
            if (nx[i] * side < 0) { nx[i] = -nx[i]; ny[i] = -ny[i]; }   // outwards from the loop's middle
        }
        const float off[5] = {-1.0f, -0.55f, -0.1f, 0.35f, 1.0f};   // band edges across the tube (-1 inside .. 1 outside)
        for (int bnd = 0; bnd < 4; bnd++) {
            float e0 = off[bnd], e1 = off[bnd + 1], mid = (e0 + e1) * 0.5f;
            for (int i = 0; i < n; i++) {
                // the tube's normal across it at this band, against a light from the upper left
                float q = (i + 0.5f) / n, d = mid * (nx[i] * -0.64f + ny[i] * -0.77f);
                uint32_t col = metal_col(a, std::clamp(-0.5f + (1 - d) * 0.75f, -1.0f, 1.0f), 0.2f + 0.3f * q, alpha, 0.92f);
                float ax = px[i] + nx[i] * hw[i] * e0, ay = py2[i] + ny[i] * hw[i] * e0;
                float bx = px[i] + nx[i] * hw[i] * e1, by = py2[i] + ny[i] * hw[i] * e1;
                float cx1 = px[i + 1] + nx[i + 1] * hw[i + 1] * e1, cy1 = py2[i + 1] + ny[i + 1] * hw[i + 1] * e1;
                float dx1 = px[i + 1] + nx[i + 1] * hw[i + 1] * e0, dy1 = py2[i + 1] + ny[i + 1] * hw[i + 1] * e0;
                c.quad(ax, ay, bx, by, cx1, cy1, dx1, dy1, col, col);
            }
        }
    }
    // the cup's inside (a dark ellipse), its back lip, the bowl, the front lip
    {
        const int n = cols;
        for (int i = 0; i < n; i++) {
            float n0 = -std::cos(pi * i / n), n1 = -std::cos(pi * (i + 1) / n), nm = -std::cos(pi * (i + 0.5f) / n);
            float s0 = std::sqrt(std::max(0.0f, 1 - n0 * n0)), s1 = std::sqrt(std::max(0.0f, 1 - n1 * n1));
            c.quad(cx + n0 * W, top - E * W * s0, cx + n1 * W, top - E * W * s1, cx + n1 * W, top + E * W * s1, cx + n0 * W,
                   top + E * W * s0, metal_col(a, -nm, 0.9f, alpha, 0.55f), metal_col(a, -nm, 0.3f, alpha, 0.35f));
        }
        float lw = std::max(1.5f, 0.012f * s);
        for (int i = 0; i < n; i++) {   // the back of the rim catches the light
            float n0 = -std::cos(pi * i / n), n1 = -std::cos(pi * (i + 1) / n);
            float s0 = std::sqrt(std::max(0.0f, 1 - n0 * n0)), s1 = std::sqrt(std::max(0.0f, 1 - n1 * n1));
            c.line(cx + n0 * W, top - E * W * s0, cx + n1 * W, top - E * W * s1, lw, metal_col(a, n0 * 0.3f - 0.3f, 0, alpha));
        }
    }
    metal_rev(c, a, cx, b0, b1, [&](float t) { return W * (0.13f + 0.87f * std::sqrt(std::max(0.0f, 1 - t * t * 0.96f))); }, cols,
              rows * 2, alpha, E);
    metal_rev(c, a, cx, top, b0, [&](float) { return W * 1.0f; }, cols, 1, alpha, E, 1.08f);
}
void hd_trophy(FeCanvas& c, int a, float cx, float cy, float s, int alpha = 255) {
    a = std::clamp(a, 0, 4);
    if (a == 0) alpha = alpha * 110 / 255;
    // shadow under the foot
    c.disc(cx, cy + 0.425f * s, 0.30f * s, rgba(0, 0, 0, alpha * 80 / 255), rgba(0, 0, 0, 0));
    // the cup: the last few built (a screen shows up to eight, fades and grows some)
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

void licence_classes(FeCanvas& c) {
    float u = c.u;
    frame(c, "fe_licence", 0.45f, "SIMULATION MODE  /  LICENSE CENTER", "LICENSE");
    c.text("Get your licenses for race participation", c.X0 + 96 * u, 176 * u, 22 * u, SOFT, SOFT, -1, 1);
    rail(c, 3, true);
    int cur = gt_lic_cursor(S_LIC_CLASSES);
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u, gap = 40 * u, cw = (x1 - x0 - 2 * gap) / 3, y0 = 268 * u, y1 = 808 * u;
    double t = (double)c.t / 60.0;
    for (int i = 0; i < 3; i++) {
        bool sel = cur == i;
        float a = x0 + i * (cw + gap), lift = sel ? 14 * u : 0;
        float cy0 = y0 - lift, cy1 = y1 - lift;
        if (sel) {
            float p = 0.5f + 0.5f * (float)std::sin(t * 4.0);
            c.rrect(a - 10 * u, cy0 - 10 * u, a + cw + 10 * u, cy1 + 10 * u, 26 * u, rgba(255, 112, 28, (int)(50 + 40 * p)), rgba(255, 112, 28, 20));
            c.rrect(a - 3 * u, cy0 - 3 * u, a + cw + 3 * u, cy1 + 3 * u, 20 * u, ACCENT, ACCENT_D);
        }
        c.rrect(a, cy0, a + cw, cy1, 18 * u, sel ? rgba(24, 27, 36, 246) : PANEL, sel ? rgba(10, 11, 16, 250) : PANEL_D);
        uint32_t band = i == 0 ? LIC_BLUE : LIC_RED;
        c.rrect(a, cy0, a + cw, cy0 + 200 * u, 18 * u, (band & 0x00FFFFFFu) | 0x50000000u, (band & 0x00FFFFFFu) | 0x00000000u);
        lic_badge(c, i, a + cw * 0.5f, cy0 + 150 * u, 220 * u);
        c.layer();
        const LicClass& L = kLic[i];
        float tx = a + 40 * u, ty = cy0 + 330 * u;
        std::string nm = L.name;
        float cap = 30 * u;
        if (c.text_w(nm, cap, 0) > cw - 80 * u) cap *= (cw - 80 * u) / c.text_w(nm, cap, 0);
        c.text(nm, tx, ty, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text("8 TESTS", tx, ty + 48 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
        float ly = ty + 100 * u;
        for (const std::string& l : fe_wrap(L.desc, 21 * u, cw - 80 * u)) {
            c.text(l, tx, ly, 21 * u, sel ? SOFT : DIM, sel ? SOFT : DIM, -1, 1);
            ly += 36 * u;
        }
    }
    c.footer({{2, "Move"}, {0, "Tests"}, {1, "Back"}});
}

// ---- licence tests --------------------------------------------------------------------

void licence_tests(FeCanvas& c, int cls) {
    float u = c.u;
    const LicClass& L = kLic[cls];
    frame(c, "fe_licence", 0.55f, "SIMULATION MODE  /  LICENSE CENTER", std::string(L.name));
    rail(c, 8, false);
    int cur = gt_lic_cursor(S_LIC_B + (uint32_t)cls), n = btn_count();
    // the times the game prints: one per test (in the test's row), then the total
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
        std::string o;   // "--:--:---" as "--'--.---", times as the game's "0:00:000" -> "0'00.000"
        int colons = 0;
        for (char ch : t) {
            if (ch == ' ') continue;
            if (ch == ':') { o += colons++ == 0 ? '\'' : '.'; continue; }
            o += ch;
        }
        return o;
    };
    // left: the emblem and the selected test
    float lx0 = c.X0 + 300 * u, lx1 = lx0 + 470 * u, ly0 = 236 * u, ly1 = 900 * u;
    c.slant(lx0, ly0, lx1, ly1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(lx0, ly0, lx1, ly0 + 6 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE_D : LIC_RED_D);
    lic_badge(c, cls, (lx0 + lx1) * 0.5f, ly0 + 150 * u, 210 * u);
    c.layer();
    c.text("LICENSE TESTS", lx0 + 40 * u, ly0 + 300 * u, 18 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    if (cur >= 0 && cur < 8) {
        char code[8];
        snprintf(code, sizeof code, "%s-%d", L.tag, cur + 1);
        c.text(code, lx0 + 40 * u, ly0 + 356 * u, 48 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
        float ty = ly0 + 420 * u;
        for (const std::string& l : fe_wrap(L.tests[cur], 26 * u, lx1 - lx0 - 80 * u)) {
            c.text(l, lx0 + 40 * u, ty, 26 * u, SOFT, SOFT, -1, 1);
            ty += 40 * u;
        }
        c.stat(lx0 + 40 * u, lx1 - 40 * u, ly1 - 150 * u, "YOUR TIME", shown(times[cur]), 26 * u);
    } else {
        float ty = ly0 + 360 * u;
        for (const std::string& l : fe_wrap(L.desc, 22 * u, lx1 - lx0 - 80 * u)) {
            c.text(l, lx0 + 40 * u, ty, 22 * u, SOFT, SOFT, -1, 1);
            ty += 38 * u;
        }
    }
    c.stat(lx0 + 40 * u, lx1 - 40 * u, ly1 - 70 * u, "TOTAL TIME", shown(total), 26 * u);
    // right: the eight tests
    float rx0 = lx1 + 40 * u, rx1 = c.X1 - 96 * u, rh = 66 * u, rgap = 12 * u, ry = ly0;
    for (int i = 0; i < 8; i++, ry += rh + rgap) {
        bool sel = i == cur;
        float shift = sel ? 18 * u : 0;
        c.card(rx0 + shift, ry, rx1, ry + rh, sel, false, cls == 0 ? LIC_BLUE : LIC_RED);
        uint32_t tc = sel ? rgba(16, 18, 24) : WHITE, dc = sel ? rgba(60, 64, 76) : DIM;
        char code[8];
        snprintf(code, sizeof code, "%s-%d", L.tag, i + 1);
        float my = ry + rh * 0.5f;
        c.text(code, rx0 + shift + 52 * u, my, 20 * u, dc, dc, -1, 1);
        c.text(L.tests[i], rx0 + shift + 130 * u, my, 25 * u, tc, tc, -1, 1);
        std::string tt = shown(times[i]);
        c.text(tt, rx1 - 40 * u, my, 25 * u, tt.find('-') != std::string::npos ? dc : tc, tt.find('-') != std::string::npos ? dc : tc, 1, 1);
        hd_trophy(c, menu_award(cls, i), rx1 - 250 * u, my, rh * 0.86f);
        c.layer();
    }
    c.footer({{3, "Choose"}, {0, "Take the test"}, {1, "Back"}});
}

// ---- machine test -----------------------------------------------------------------------

// A gauge face with a needle and a label ("400", "1000", "MAX").
void gauge(FeCanvas& c, float cx, float cy, float r, const char* label, float needle, bool hot) {
    float u = c.u;
    c.disc(cx, cy, r + 4 * u, rgba(255, 255, 255, 50), rgba(255, 255, 255, 50));
    c.disc(cx, cy, r, rgba(26, 28, 36), rgba(8, 9, 12));
    const float a0 = 3.14159f * 0.75f, a1 = 3.14159f * 2.25f;
    for (int i = 0; i <= 20; i++) {
        float a = a0 + (a1 - a0) * i / 20.0f, ca = std::cos(a), sa = std::sin(a);
        bool major = i % 5 == 0;
        float r0 = r * (major ? 0.74f : 0.82f);
        uint32_t col = i >= 16 ? rgba(255, 70, 50) : rgba(230, 234, 242);
        c.line(cx + ca * r0, cy + sa * r0, cx + ca * r * 0.9f, cy + sa * r * 0.9f, (major ? 4.0f : 2.0f) * u, col);
    }
    float a = a0 + (a1 - a0) * needle, ca = std::cos(a), sa = std::sin(a);
    c.line(cx - ca * r * 0.12f, cy - sa * r * 0.12f, cx + ca * r * 0.78f, cy + sa * r * 0.78f, 5 * u, hot ? ACCENT : rgba(255, 80, 60));
    c.disc(cx, cy, r * 0.1f, rgba(230, 234, 242), rgba(160, 166, 180));
    c.text(label, cx, cy + r * 0.48f, r * 0.24f, WHITE, SOFT, 0, 0);
}

struct MTest { const char* name; const char* label; const char* tag; const char* desc; float needle; };
const MTest kMTests[3] = {
    {"0-400 m TIME TRIAL", "400", "Try the 400 meter test!!", "From a standing start over 400 meters: free time measurement.", 0.55f},
    {"0-1000 m TIME TRIAL", "1000", "Try the 1,000 meter test!!", "From a standing start over 1,000 meters.", 0.75f},
    {"TEST YOUR MAXIMUM SPEED", "MAX", "Go for maximum speed!!", "Challenge the limits of your car: flat out down the test course's straight.", 0.97f},
};

void car_panel(FeCanvas& c, float x0, float y0, float x1, float y1) {
    float u = c.u;
    FeGtCar car = fe_gt_current_car();
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x0 + 8 * u, y1, ACCENT, ACCENT_D);
    c.text("YOUR CAR", x0 + 40 * u, y0 + 40 * u, 18 * u, DIM, DIM, -1, 1);
    float tx = x0 + 40 * u, my = (y0 + y1) * 0.5f + 16 * u;
    if (car.ok && car.logo) {
        c.disc(tx + 44 * u, my, 46 * u, rgba(22, 24, 32), rgba(10, 11, 15));
        c.logo(car.logo, tx + 44 * u, my, 74 * u);
        tx += 112 * u;
    }
    if (car.ok) {
        float cap = 36 * u, room = x1 - 40 * u - tx, w = c.text_w(car.name, cap, 0);
        if (w > room) cap *= room / w;
        c.text(car.name, tx, my - 12 * u, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text(car.grade, tx + 2 * u, my + 30 * u, 20 * u, SOFT, SOFT, -1, 1);
    } else {
        c.text("No car", tx, my, 36 * u, WHITE, SOFT, -1, 0);
    }
}

void machine_test(FeCanvas& c) {
    float u = c.u;
    frame(c, "fe_test", 0.4f, "SIMULATION MODE  /  MACHINE TEST", "MACHINE TEST");
    c.text("Test the performance of your car.  No fee required.", c.X0 + 96 * u, 176 * u, 22 * u, SOFT, SOFT, -1, 1);
    rail(c, 3, true);
    int cur = cursor();
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u, gap = 40 * u, cw = (x1 - x0 - 2 * gap) / 3, y0 = 268 * u, y1 = 720 * u;
    for (int i = 0; i < 3; i++) {
        bool sel = cur == i;
        float a = x0 + i * (cw + gap), lift = sel ? 14 * u : 0, cy0 = y0 - lift, cy1 = y1 - lift;
        if (sel) c.rrect(a - 3 * u, cy0 - 3 * u, a + cw + 3 * u, cy1 + 3 * u, 20 * u, ACCENT, ACCENT_D);
        c.rrect(a, cy0, a + cw, cy1, 18 * u, sel ? rgba(24, 27, 36, 246) : PANEL, sel ? rgba(10, 11, 16, 250) : PANEL_D);
        const MTest& m = kMTests[i];
        float wob = sel ? 0.02f * (float)std::sin((double)c.t * 0.5) : 0;
        gauge(c, a + cw * 0.5f, cy0 + 150 * u, 108 * u, m.label, m.needle + wob, sel);
        c.layer();
        float cap = 28 * u;
        if (c.text_w(m.name, cap, 0) > cw - 70 * u) cap *= (cw - 70 * u) / c.text_w(m.name, cap, 0);
        c.text(m.name, a + 36 * u, cy0 + 312 * u, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        float ly = cy0 + 360 * u;
        for (const std::string& l : fe_wrap(m.desc, 20 * u, cw - 72 * u)) {
            c.text(l, a + 36 * u, ly, 20 * u, sel ? SOFT : DIM, sel ? SOFT : DIM, -1, 1);
            ly += 34 * u;
        }
    }
    car_panel(c, x0, 760 * u, x0 + 2 * cw + gap, 900 * u);
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

void machine_test_entry(FeCanvas& c, int which) {
    float u = c.u;
    const MTest& m = kMTests[which];
    frame(c, "fe_test", 0.25f, "SIMULATION MODE  /  MACHINE TEST", m.name);
    rail(c, 1, false);
    int cur = cursor();
    // the test: a panel at the left, the gauge
    float x0 = c.X0 + 300 * u, x1 = x0 + 860 * u, y0 = 236 * u, y1 = 730 * u;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, ACCENT, ACCENT_D);
    gauge(c, x1 - 170 * u, y0 + 170 * u, 118 * u, m.label, m.needle, true);
    c.layer();
    c.text(m.tag, x0 + 44 * u, y0 + 64 * u, 22 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    c.text(which == 2 ? "MAXIMUM SPEED" : which == 1 ? "0-1000 m" : "0-400 m", x0 + 40 * u, y0 + 138 * u, 64 * u, WHITE,
           rgba(210, 218, 234), -1, 0, 0, 4 * u);
    float ty = y0 + 210 * u;
    for (const std::string& l : fe_wrap(m.desc, 23 * u, 470 * u)) {
        c.text(l, x0 + 44 * u, ty, 23 * u, SOFT, SOFT, -1, 1);
        ty += 38 * u;
    }
    c.stat(x0 + 44 * u, x1 - 44 * u, y1 - 160 * u, "COURSE", "Test Course", 26 * u);
    c.stat(x0 + 44 * u, x1 - 44 * u, y1 - 90 * u, "QUALIFICATIONS", "No restrictions on license or car type", 22 * u);
    car_panel(c, x0, 760 * u, x1, 900 * u);
    // ENTRY at the right
    float bx0 = x1 + 48 * u, bx1 = c.X1 - 96 * u, by0 = 236 * u, by1 = 900 * u;
    bool sel = cur == 0;
    double t = (double)c.t / 60.0;
    if (sel) {
        float p = 0.5f + 0.5f * (float)std::sin(t * 4.0);
        c.rrect(bx0 - 10 * u, by0 - 10 * u, bx1 + 10 * u, by1 + 10 * u, 28 * u, rgba(255, 112, 28, (int)(50 + 40 * p)), rgba(255, 112, 28, 20));
    }
    c.rrect(bx0, by0, bx1, by1, 20 * u, sel ? ACCENT : PANEL, sel ? ACCENT_D : PANEL_D);
    float cx = (bx0 + bx1) * 0.5f, cy = (by0 + by1) * 0.5f - 40 * u;
    c.disc(cx, cy, 110 * u, sel ? rgba(255, 255, 255, 60) : rgba(255, 255, 255, 24), sel ? rgba(255, 255, 255, 20) : rgba(255, 255, 255, 8));
    icon(c, I_GO, cx + 8 * u, cy, 90 * u, sel ? WHITE : SOFT);
    c.layer();
    c.text("ENTRY", cx, cy + 180 * u, 46 * u, sel ? WHITE : SOFT, sel ? rgba(255, 230, 210) : DIM, 0, 0, 0, 3 * u);
    c.text("Drive the test", cx, cy + 232 * u, 20 * u, sel ? rgba(255, 236, 220) : DIM, sel ? rgba(255, 236, 220) : DIM, 0, 1);
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// ---- car wash -------------------------------------------------------------------------------

void car_wash(FeCanvas& c) {
    float u = c.u;
    frame(c, "fe_wash", 0.1f, "SIMULATION MODE  /  CAR WASH", "CAR WASH");
    rail(c, 1, false);
    uint32_t e = current_entry();
    bool dirty = e && mem_r16(e + 90) != 0;
    // before its page is set up GTMENU still has the last screen's pointer: show where it goes
    int cur = g_wash_on ? cursor() : dirty ? WASH_BTN : EXIT_BTN;
    bool clean_in = g_wash_on ? g_wash_clean_in : !dirty;
    // the car: the game's 3D layer, enlarged (its native spot: about x 60..250, y 45..165 of 320 x 240)
    float sx0 = 40, sy0 = 36, sx1 = 280, sy1 = 176, k = 4.0f * u;
    float cx = c.X0 + 860 * u, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, dy0 = 300 * u;
    // (the game draws nothing over the car while it washes: its sprites in this area are only the pointer
    // gliding to EXIT and the old screen's button tiles, so none are re-placed)
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();
    {   // just washed (the dirt went to 0 on this screen): bubbles rise over the car, a banner
        static uint32_t last_entry = 0;
        static bool was_dirty = false;
        static uint64_t washed_at = ~0ull;
        if (e && e == last_entry && was_dirty && !dirty) washed_at = c.t;
        last_entry = e;
        was_dirty = dirty;
        uint64_t age = washed_at == ~0ull ? ~0ull : c.t - washed_at;
        if (age < 180) {
            float f = (float)age / 180.0f, fade = f < 0.75f ? 1.0f : (1.0f - f) / 0.25f;
            for (int i = 0; i < 46; i++) {
                float rx = std::fmod(std::fabs(std::sin(i * 12.9898f) * 43758.5453f), 1.0f);
                float ry = std::fmod(std::fabs(std::sin(i * 78.233f) * 12345.678f), 1.0f);
                float r = (10 + 26 * ry) * u, sp = 0.6f + 0.8f * rx;
                float bx = cx - dw * 0.45f + rx * dw * 0.9f + std::sin((float)age * 0.05f + i) * 12 * u;
                float by = dy0 + dh * (0.95f - ry * 0.3f) - (float)age * sp * 3.2f * u;
                if (by < dy0 - 40 * u) continue;
                int a = (int)(150 * fade);
                c.disc(bx, by, r + 2 * u, rgba(220, 240, 255, a), rgba(160, 210, 255, a));
                c.disc(bx, by, r, rgba(120, 190, 255, a / 4), rgba(200, 230, 255, a / 3));
                c.disc(bx - r * 0.35f, by - r * 0.35f, r * 0.25f, rgba(255, 255, 255, a), rgba(255, 255, 255, a));
            }
            float bw = 640 * u, by = dy0 + dh + 30 * u, slide = std::min(1.0f, (float)age / 12.0f);
            uint32_t a = (uint32_t)(240 * fade * slide);
            c.slant(cx - bw * 0.5f, by, cx + bw * 0.5f, by + 76 * u, 14 * u, rgba(40, 170, 255, a), rgba(20, 110, 200, a));
            c.text("SPARKLING CLEAN", cx + 7 * u, by + 38 * u, 40 * u, rgba(255, 255, 255, a), rgba(220, 240, 255, a), 0, 0, 0, 2 * u);
        }
    }
    if (clean_in && e) {   // the car came in clean: say so (the pointer is already on EXIT)
        float bw = 640 * u, by = dy0 + dh + 30 * u;
        c.slant(cx - bw * 0.5f, by, cx + bw * 0.5f, by + 76 * u, 14 * u, rgba(36, 44, 60, 235), rgba(22, 27, 38, 235), 1.5f * u);
        c.text("YOUR CAR IS ALREADY CLEAN", cx + 7 * u, by + 38 * u, 34 * u, WHITE, rgba(210, 218, 234), 0, 0, 0, 2 * u);
    }
    c.layer();
    // right: the price, the car's state, WASH
    float px0 = c.X1 - 96 * u - 470 * u, px1 = c.X1 - 96 * u, py0 = 236 * u, py1 = 900 * u;
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, rgba(40, 170, 255), rgba(20, 110, 200));
    c.text("ONE WASH", px0 + 40 * u, py0 + 50 * u, 18 * u, DIM, DIM, -1, 1);
    c.text("50 Cr.", px0 + 38 * u, py0 + 108 * u, 52 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
    FeGtCar car = fe_gt_current_car();
    float ty = py0 + 180 * u;
    if (car.ok) {
        float cap = 26 * u, w = c.text_w(car.name, cap, 1);
        if (w > px1 - px0 - 80 * u) cap *= (px1 - px0 - 80 * u) / w;
        c.text(car.name, px0 + 40 * u, ty, cap, SOFT, SOFT, -1, 1);
        ty += 46 * u;
    }
    {   // the car's state, one or two lines, each shrunk to fit inside the panel
        uint32_t col = dirty ? rgba(255, 186, 0) : DIM;
        auto line = [&](const char* s) {
            float cap = 21 * u, w = c.text_w(s, cap, 1), room = px1 - px0 - 80 * u;
            if (w > room) cap *= room / w;
            c.text(s, px0 + 40 * u, ty, cap, col, col, -1, 1);
            ty += 32 * u;
        };
        if (dirty) {
            line("Dirty:");
            line("a wash brings back its shine.");
        } else {
            line(car.ok ? "Clean: nothing to wash." : "No car to wash.");
        }
    }
    // WASH: a round button
    bool sel = cur == 0;
    float bx = (px0 + px1) * 0.5f, by = py1 - 230 * u, br = 130 * u;
    double t = (double)c.t / 60.0;
    if (sel && dirty) {
        float p = 0.5f + 0.5f * (float)std::sin(t * 4.0);
        c.disc(bx, by, br * 1.35f, rgba(40, 170, 255, (int)(60 + 50 * p)), rgba(40, 170, 255, 0));
    }
    uint32_t ring = !dirty ? rgba(90, 96, 110) : sel ? rgba(80, 200, 255) : rgba(40, 140, 220);
    c.disc(bx, by, br + 6 * u, ring, ring);
    c.disc(bx, by, br, dirty ? (sel ? rgba(30, 150, 240) : rgba(18, 60, 110)) : rgba(30, 32, 40),
           dirty ? (sel ? rgba(10, 90, 190) : rgba(8, 30, 60)) : rgba(16, 17, 22));
    icon(c, I_WASH, bx, by - 30 * u, 70 * u, dirty ? WHITE : FAINT);
    c.layer();
    c.text("WASH", bx, by + 66 * u, 40 * u, dirty ? WHITE : FAINT, dirty ? rgba(210, 236, 255) : FAINT, 0, 0, 0, 2 * u);
    c.footer({{2, "Move"}, {0, "Wash"}, {1, "Back"}});
}

// The briefing: the test's emblem and code, its name and description, the
// test car and time limit (from the description's last sentences), AT / MT.
void licence_brief(FeCanvas& c) {
    float u = c.u;
    const Brief& b = g_brief_shown;
    std::string code = b.code;   // "License/B-5" -> "B-5"
    size_t sl = code.find('/');
    if (sl != std::string::npos) code = code.substr(sl + 1);
    int cls = code.rfind("IA", 0) == 0 ? 2 : code.rfind("A", 0) == 0 ? 1 : 0;
    // the description in reading order, its sentences apart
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
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop("fe_licence", 0.5f);
    c.header("SIMULATION MODE  /  LICENSE TEST", fe_upper(kLic[cls].name));
    // left: the emblem and the code
    float lx0 = c.X0 + 96 * u, lx1 = lx0 + 470 * u, y0 = 236 * u, y1 = 900 * u;
    c.slant(lx0, y0, lx1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(lx0, y0, lx1, y0 + 6 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE_D : LIC_RED_D);
    lic_badge(c, cls, (lx0 + lx1) * 0.5f, y0 + 170 * u, 240 * u);
    c.layer();
    c.text("LICENSE TEST", (lx0 + lx1) * 0.5f, y0 + 350 * u, 18 * u, ACCENT, rgba(255, 150, 80), 0, 1);
    c.text(code, (lx0 + lx1) * 0.5f, y0 + 430 * u, 92 * u, WHITE, rgba(210, 218, 234), 0, 0, 0, 5 * u);
    if (!car.empty()) c.stat(lx0 + 40 * u, lx1 - 40 * u, y1 - 150 * u, "TEST CAR", car, 24 * u);
    if (!limit.empty()) c.stat(lx0 + 40 * u, lx1 - 40 * u, y1 - 80 * u, "TIME LIMIT", limit, 24 * u);
    // right: the test
    float rx0 = lx1 + 40 * u, rx1 = c.X1 - 96 * u, ry1 = 660 * u;
    c.slant(rx0, y0, rx1, ry1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(rx0, y0, rx0 + 8 * u, ry1, ACCENT, ACCENT_D);
    float cap = 50 * u, tw = c.text_w(b.title, cap, 0);
    if (tw > rx1 - rx0 - 100 * u) cap *= (rx1 - rx0 - 100 * u) / tw;
    c.text(b.title, rx0 + 50 * u, y0 + 76 * u, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
    float ty = y0 + 150 * u;
    for (const std::string& l : fe_wrap(desc, 26 * u, rx1 - rx0 - 100 * u)) {
        c.text(l, rx0 + 52 * u, ty, 26 * u, SOFT, SOFT, -1, 1);
        ty += 44 * u;
    }
    // AT / MT
    bool mt = mem_r8(BRIEF_MT) != 0;
    float by0 = 700 * u, by1 = 900 * u, bw = (rx1 - rx0 - 30 * u) * 0.5f;
    c.text("TRANSMISSION", rx0, by0 - 18 * u, 18 * u, DIM, DIM, -1, 1);
    for (int i = 0; i < 2; i++) {
        bool sel = (i == 1) == mt;
        float x0 = rx0 + i * (bw + 30 * u), x1 = x0 + bw;
        c.card(x0, by0 + 10 * u, x1 - 40 * u, by1, sel, false, sel ? ACCENT : rgba(255, 255, 255, 60));
        uint32_t tc = sel ? rgba(16, 18, 24) : WHITE, dc = sel ? rgba(60, 64, 76) : DIM;
        c.text(i ? "MT" : "AT", x0 + 60 * u, (by0 + by1) * 0.5f - 18 * u, 56 * u, tc, tc, -1, 0);
        c.text(i ? "MANUAL" : "AUTOMATIC", x0 + 190 * u, (by0 + by1) * 0.5f - 30 * u, 26 * u, tc, tc, -1, 1);
        c.text(i ? "You shift up and down yourself." : "The car shifts for you.", x0 + 190 * u, (by0 + by1) * 0.5f + 14 * u, 19 * u,
               dc, dc, -1, 1);
    }
    c.footer({{2, "Transmission"}, {0, "Start the test"}, {1, "Back"}});
}

// "Test Results" right after a test, over the game's own view of the car:
// PASS / FAIL and the time, with the test it was.
void licence_result(FeCanvas& c) {
    float u = c.u;
    std::string code = g_brief_shown.code;   // the header the results print too: "License/B-1"
    size_t sl = code.find('/');
    if (sl != std::string::npos) code = code.substr(sl + 1);
    int cls = code.rfind("IA", 0) == 0 ? 2 : code.rfind("A", 0) == 0 ? 1 : 0;
    size_t dash = code.find('-');
    int test = dash == std::string::npos ? 0 : std::clamp(atoi(code.c_str() + dash + 1) - 1, 0, 7);
    bool pass = g_result_pass;
    c.brand = "GRAN TURISMO  SIMULATION";
    // the game's view (the car where it stopped), the full output
    c.rect(0, 0, c.W, c.H, rgba(0, 0, 0), rgba(0, 0, 0));
    c.game(0, 0, 320, 240, c.X0, 0, c.X1, c.H);
    c.rect(0, 0, c.W, 300 * u, rgba(0, 0, 0, 200), rgba(0, 0, 0, 0));
    c.rect(0, c.H - 520 * u, c.W, c.H, rgba(0, 0, 0, 0), rgba(0, 0, 0, 225));
    c.layer();
    c.header("SIMULATION MODE  /  LICENSE TEST", "TEST RESULTS");
    // the test, bottom left
    float y0 = 640 * u, y1 = 930 * u, lx0 = c.X0 + 96 * u, lx1 = lx0 + 760 * u;
    c.slant(lx0, y0, lx1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(lx0, y0, lx1, y0 + 6 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE_D : LIC_RED_D);
    lic_badge(c, cls, lx0 + 150 * u, (y0 + y1) * 0.5f, 190 * u);
    c.layer();
    float tx = lx0 + 290 * u;
    c.text("LICENSE TEST", tx, y0 + 62 * u, 18 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    c.text(code, tx, y0 + 132 * u, 70 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 4 * u);
    float ty = y0 + 204 * u;
    for (const std::string& l : fe_wrap(kLic[cls].tests[test], 23 * u, lx1 - tx - 30 * u)) {
        c.text(l, tx, ty, 23 * u, SOFT, SOFT, -1, 1);
        ty += 34 * u;
    }
    // the result, bottom right
    float rx1 = c.X1 - 96 * u, rx0 = rx1 - 780 * u;
    uint32_t r0 = pass ? rgba(40, 190, 110) : rgba(226, 32, 36), r1 = pass ? rgba(14, 120, 66) : rgba(140, 14, 20);
    double t = (double)c.t / 60.0;
    float p = 0.5f + 0.5f * (float)std::sin(t * 3.0);
    c.slant(rx0 - 10 * u, y0 - 10 * u, rx1 + 10 * u, y0 + 170 * u, 40 * u, (r0 & 0x00FFFFFFu) | ((uint32_t)(40 + 40 * p) << 24),
            r0 & 0x00FFFFFFu, 14 * u);
    c.slant(rx0, y0, rx1, y0 + 160 * u, 36 * u, r0, r1, 1.5f * u);
    c.slant(rx0, y0, rx1, y0 + 40 * u, 9 * u, rgba(255, 255, 255, 50), rgba(255, 255, 255, 0), 1.5f * u);
    c.layer();
    c.text(pass ? "PASS" : "FAIL", (rx0 + rx1) * 0.5f + 18 * u, y0 + 80 * u, 104 * u, WHITE, rgba(226, 232, 244), 0, 0, 0, 5 * u);
    c.text(pass ? "License test cleared" : "License test not cleared", (rx0 + rx1) * 0.5f, y0 + 210 * u, 22 * u, SOFT, SOFT, 0, 1);
    if (!g_result_time.empty()) {   // the game's "0:25:200" as "0'25.200"
        std::string tm;
        int colons = 0;
        for (char ch : g_result_time) {
            if (ch == ' ') continue;
            tm += ch == ':' ? (colons++ == 0 ? '\'' : '.') : ch;
        }
        c.slant(rx0 + 120 * u, y0 + 240 * u, rx1, y1, 0, PANEL, PANEL_D, 1.5f * u);
        c.layer();
        c.text("TIME", rx0 + 160 * u, (y0 + 240 * u + y1) * 0.5f, 20 * u, DIM, DIM, -1, 1);
        c.text(tm, rx1 - 40 * u, (y0 + 240 * u + y1) * 0.5f, 44 * u, WHITE, rgba(210, 218, 234), 1, 0, 0, 2 * u);
    }
    c.footer({{0, "Continue"}});
}

// "GOLD PRIZE!" after a test passed: the trophy in the award's metal, rising
// in over the game's first 30 frames, the words at 31, Continue at 90 (as the game).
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
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop("fe_licence", 0.78f);
    c.header("SIMULATION MODE  /  LICENSE TEST", fe_upper(kLic[cls].name), code);
    float k = std::clamp(g_prize_timer / 30.0f, 0.0f, 1.0f), ease = 1 - (1 - k) * (1 - k) * (1 - k);
    float cx = c.X0 + 960 * u, cy = 480 * u;
    double t = (double)c.t / 60.0;
    // light behind it: a glow and slowly turning rays in the metal's colour
    uint32_t lc = light & 0x00FFFFFFu;
    c.disc(cx, cy, 470 * u, lc | ((uint32_t)(96 * ease) << 24), lc);
    const int rays = 18;
    for (int i = 0; i < rays; i++) {
        float a0 = (float)(t * 0.12) + 6.2831853f * i / rays, a1 = a0 + 6.2831853f / rays * 0.45f, r = 760 * u;
        uint32_t rc = lc | ((uint32_t)(34 * ease) << 24);
        c.quad(cx, cy, cx, cy, cx + std::cos(a1) * r, cy + std::sin(a1) * r, cx + std::cos(a0) * r, cy + std::sin(a0) * r, rc, lc);
    }
    c.layer();
    float s = 560 * u * (0.72f + 0.28f * ease), rise = (1 - ease) * 60 * u;
    hd_trophy(c, a, cx, cy + rise, s, (int)(255 * ease));
    c.layer();
    if (g_prize_timer >= 31) {
        float f = std::clamp((g_prize_timer - 31) / 12.0f, 0.0f, 1.0f);
        uint32_t al = (uint32_t)(255 * f) << 24;
        std::string word = a == 3 ? "GOLD PRIZE" : a == 2 ? "SILVER PRIZE" : a == 1 ? "BRONZE PRIZE" : fe_upper(g_prize_text);
        c.text(word, cx, 840 * u, 76 * u, (light & 0x00FFFFFFu) | al, (rgba((int)(m.l[0] * 0.8f), (int)(m.l[1] * 0.7f), (int)(m.l[2] * 0.6f)) & 0x00FFFFFFu) | al, 0, 0, 0, 4 * u);
        std::string line = code + "   " + kLic[cls].tests[test];
        c.text(line, cx, 916 * u, 26 * u, (SOFT & 0x00FFFFFFu) | al, (SOFT & 0x00FFFFFFu) | al, 0, 1);
    }
    if (g_prize_timer >= 90) c.footer({{0, "Continue"}});
}

// A licence the tests need first (the message GTMENU shows over the A / IA tests).
// Also the one over a race's entry page: the race's licence.
void licence_needed(FeCanvas& c) {
    float u = c.u;
    uint32_t prev = mem_r32(SCR_PREV) & 0xFFFF;
    int need = prev == S_LIC_IA ? 1 : 0;   // the A tests need B, International A needs A
    int race = gt_race_licence_needed(prev);
    if (race >= 0) {
        need = race;
        frame(c, "fe_race", 0.6f, "SIMULATION MODE  /  GO RACE", "GO RACE");
    } else {
        frame(c, "fe_licence", 0.6f, "SIMULATION MODE  /  LICENSE CENTER", "LICENSE");
    }
    float cx = c.X0 + 960 * u, x0 = cx - 560 * u, x1 = cx + 560 * u, y0 = 300 * u, y1 = 820 * u;
    c.slant(x0, y0, x1, y1, 0, rgba(14, 16, 22, 236), rgba(6, 7, 10, 244), 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, need == 0 ? LIC_BLUE : LIC_RED, need == 0 ? LIC_BLUE_D : LIC_RED_D);
    lic_badge(c, need, x0 + 200 * u, (y0 + y1) * 0.5f - 50 * u, 220 * u);
    c.layer();
    float tx = x0 + 380 * u;
    c.text("LICENSE REQUIRED", tx, y0 + 110 * u, 20 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    float cap = need == 2 ? 40 * u : 50 * u;
    c.text(need == 0 ? "B-CLASS LICENSE" : need == 1 ? "A-CLASS LICENSE" : "INTERNATIONAL A-CLASS LICENSE", tx - 2 * u, y0 + 176 * u, cap,
           WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
    float ty = y0 + 250 * u;
    const char* msg = need == 0 ? "A B-grade license is required to compete at this level. Pass the eight B-Class tests first."
                      : need == 1 ? "An A-grade license is required to compete at this level. Pass the eight A-Class tests first."
                                  : "An International A-grade license is required to compete at this level. Pass the eight "
                                    "International A-Class tests first.";
    for (const std::string& l : fe_wrap(msg, 24 * u, x1 - tx - 60 * u)) {
        c.text(l, tx, ty, 24 * u, SOFT, SOFT, -1, 1);
        ty += 40 * u;
    }
    bool sel = cursor() == 0;
    float bx0 = x1 - 300 * u, bx1 = x1 - 60 * u, by0 = y1 - 130 * u, by1 = y1 - 56 * u;
    c.card(bx0, by0, bx1, by1, sel, false, ACCENT);
    c.text("OK", (bx0 + bx1) * 0.5f + 8 * u, (by0 + by1) * 0.5f, 32 * u, sel ? rgba(16, 18, 24) : WHITE, sel ? rgba(16, 18, 24) : WHITE, 0, 0);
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
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop("fe_licence", 0.55f);
    c.header("SIMULATION MODE  /  LICENSE TEST", fe_upper(L.name));
    // left: the test and its award
    float lx0 = c.X0 + 96 * u, lx1 = lx0 + 470 * u, y0 = 236 * u, y1 = 900 * u;
    c.slant(lx0, y0, lx1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(lx0, y0, lx1, y0 + 6 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE_D : LIC_RED_D);
    lic_badge(c, cls, (lx0 + lx1) * 0.5f, y0 + 130 * u, 180 * u);
    c.layer();
    float mx = (lx0 + lx1) * 0.5f;
    c.text("LICENSE TEST", mx, y0 + 270 * u, 18 * u, ACCENT, rgba(255, 150, 80), 0, 1);
    c.text(code, mx, y0 + 336 * u, 76 * u, WHITE, rgba(210, 218, 234), 0, 0, 0, 4 * u);
    float ty = y0 + 410 * u;
    for (const std::string& l : fe_wrap(L.tests[test], 24 * u, lx1 - lx0 - 80 * u)) {
        c.text(l, mx, ty, 24 * u, SOFT, SOFT, 0, 1);
        ty += 38 * u;
    }
    int aw = post_award(test);
    medal(c, aw, mx, y1 - 130 * u, 44 * u);
    c.layer();
    c.text(kAward[aw], mx, y1 - 50 * u, 22 * u, aw ? kAwardCol[aw] : DIM, aw ? kAwardCol[aw] : DIM, 0, 1);
    // right, top: the class's tests and their awards
    float rx0 = lx1 + 40 * u, rx1 = c.X1 - 96 * u;
    int n = std::clamp((int)mem_r8(SESSION_COUNT), 1, 8);
    float cw = (rx1 - rx0 - 14 * u * (n - 1)) / n, cy0 = y0, cy1 = y0 + 150 * u;
    for (int i = 0; i < n; i++) {
        float a = rx0 + i * (cw + 14 * u);
        bool here = i == test;
        if (here) c.rrect(a - 3 * u, cy0 - 3 * u, a + cw + 3 * u, cy1 + 3 * u, 14 * u, ACCENT, ACCENT_D);
        c.rrect(a, cy0, a + cw, cy1, 12 * u, PANEL, PANEL_D);
        char k[8];
        snprintf(k, sizeof k, "%s-%d", L.tag, i + 1);
        c.layer();
        c.text(k, a + cw * 0.5f, cy0 + 30 * u, 19 * u, here ? WHITE : DIM, here ? WHITE : DIM, 0, 1);
        medal(c, post_award(i), a + cw * 0.5f, cy0 + 100 * u, 24 * u);
        c.layer();
    }
    // right: the menu
    const PostMenu& m = g_post;
    int items = (int)m.items.size();
    float my0 = cy1 + 40 * u, gap = 12 * u;
    float rh = std::min(76.0f * u, (y1 - my0 - gap * (items - 1)) / std::max(1, items));
    float ry = my0;
    for (int i = 0; i < items; i++, ry += rh + gap) {
        const PostItem& it = m.items[i];
        bool sel = i == m.cur, session = it.type == 8;
        std::string label = session ? "Try Session" : it.label;
        float shift = sel ? 18 * u : 0;
        uint32_t col = post_colour(label) & 0x00FFFFFFu;
        c.card(rx0 + shift, ry, rx1, ry + rh, sel, it.dim, 0);   // no stripe: a smooth one below
        float sh = rh - 20 * u, sx = rx0 + shift + 10 * u;
        if (session) col = rgba(200, 204, 214) & 0x00FFFFFFu;   // the flag's badge is near black: a light stripe
        c.slant(sx, ry + 10 * u, sx + 10 * u, ry + rh - 10 * u, sh * 0.22f, col | 0xFF000000u, col | 0xC0000000u, 1.2f * u);
        uint32_t tc = sel ? rgba(16, 18, 24) : it.dim ? DIM : WHITE, dc = sel ? rgba(60, 64, 76) : DIM;
        float yy = ry + rh * 0.5f;
        post_icon(c, label, rx0 + shift + 76 * u, yy, std::min(27 * u, rh * 0.38f), it.dim ? 150 : 255);
        c.layer();
        std::string up = fe_upper(label);
        bool more = up.size() > 4 && up.compare(up.size() - 4, 4, " ...") == 0;
        if (more) up.resize(up.size() - 4);
        if (!session) {
            c.text(up, rx0 + shift + 124 * u, yy, 27 * u, tc, tc, -1, 1);
            if (more) c.text("...", rx1 - 50 * u, yy, 27 * u, dc, dc, 1, 1);
            continue;
        }
        // Try Session: the tests from test n on, one after another
        int st = std::clamp((int)mem_r8(SESSION_TEST), 0, 7);
        char k[8];
        snprintf(k, sizeof k, "%s-%d", L.tag, st + 1);
        c.text(up, rx0 + shift + 124 * u, yy - 13 * u, 27 * u, tc, tc, -1, 1);
        c.text(std::string("From ") + L.tests[st], rx0 + shift + 124 * u, yy + 19 * u, 18 * u, dc, dc, -1, 1);
        float kx = rx1 - 120 * u;
        c.text(k, kx, yy, 30 * u, tc, tc, 0, 0);
        if (sel && mem_r8(SESSION_ARROWS)) {
            uint32_t ac = rgba(16, 18, 24);
            float wob = std::sin((float)c.t * 0.12f) * 4 * u, hw = 62 * u, sz = 11 * u;
            c.quad(kx - hw - wob - sz, yy, kx - hw - wob, yy - sz, kx - hw - wob, yy + sz, kx - hw - wob - sz, yy, ac, ac, 1.2f * u);
            c.quad(kx + hw + wob + sz, yy, kx + hw + wob, yy + sz, kx + hw + wob, yy - sz, kx + hw + wob + sz, yy, ac, ac, 1.2f * u);
        }
    }
    bool on_session = m.cur >= 0 && m.cur < items && m.items[m.cur].type == 8;
    if (on_session) c.footer({{3, "Choose"}, {2, "First test"}, {0, "Start the session"}});
    else c.footer({{3, "Choose"}, {0, "OK"}});
}


// ---- Records and Save Replay after a test (GTMAIN) ---------------------------------------

std::string ms_text(uint32_t ms) {
    char b[24];
    snprintf(b, sizeof b, "%u'%02u.%03u", ms / 60000, ms / 1000 % 60, ms % 1000);
    return b;
}

// The left panel both screens share: the emblem and a test.
void test_panel(FeCanvas& c, int cls, int test, const char* label, bool arrows) {
    float u = c.u;
    const LicClass& L = kLic[cls];
    float lx0 = c.X0 + 96 * u, lx1 = lx0 + 470 * u, y0 = 236 * u, y1 = 900 * u, mx = (lx0 + lx1) * 0.5f;
    c.slant(lx0, y0, lx1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(lx0, y0, lx1, y0 + 6 * u, cls == 0 ? LIC_BLUE : LIC_RED, cls == 0 ? LIC_BLUE_D : LIC_RED_D);
    lic_badge(c, cls, mx, y0 + 150 * u, 210 * u);
    c.layer();
    char code[8];
    snprintf(code, sizeof code, "%s-%d", L.tag, test + 1);
    c.text(label, mx, y0 + 320 * u, 18 * u, ACCENT, rgba(255, 150, 80), 0, 1);
    c.text(code, mx, y0 + 396 * u, 76 * u, WHITE, rgba(210, 218, 234), 0, 0, 0, 4 * u);
    if (arrows) c.arrows(mx, y0 + 396 * u, 140 * u, 16 * u, true);
    float ty = y0 + 480 * u;
    for (const std::string& l : fe_wrap(L.tests[test], 24 * u, lx1 - lx0 - 80 * u)) {
        c.text(l, mx, ty, 24 * u, SOFT, SOFT, 0, 1);
        ty += 38 * u;
    }
}

void records(FeCanvas& c) {
    float u = c.u;
    int cls = post_class(), ses = std::clamp(g_records_session, 0, 7);
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop("fe_licence", 0.6f);
    c.header("SIMULATION MODE  /  LICENSE TEST", "RECORDS");
    test_panel(c, cls, ses, "SESSION", true);
    float rx0 = c.X0 + 96 * u + 510 * u, rx1 = c.X1 - 96 * u, y0 = 236 * u, rh = 72 * u, gap = 12 * u;
    c.text("RANK", rx0 + 40 * u, y0 - 22 * u, 16 * u, DIM, DIM, -1, 1);
    c.text("DRIVER", rx0 + 200 * u, y0 - 22 * u, 16 * u, DIM, DIM, -1, 1);
    c.text("TIME", rx1 - 50 * u, y0 - 22 * u, 16 * u, DIM, DIM, 1, 1);
    for (int i = 0; i < 8; i++) {
        float ry = y0 + i * (rh + gap), my = ry + rh * 0.5f;
        const Record& r = g_records[i];
        bool empty = r.name.empty();
        int aw = i == 0 ? 3 : i == 1 ? 2 : 1;
        c.card(rx0, ry, rx1, ry + rh, false, empty, empty ? rgba(255, 255, 255, 40) : kAwardCol[aw]);
        c.layer();
        c.text(std::to_string(i + 1), rx0 + 64 * u, my, 30 * u, empty ? DIM : WHITE, empty ? DIM : SOFT, 0, 0);
        if (empty) {
            c.text("- NO ENTRY -", (rx0 + rx1) * 0.5f + 40 * u, my, 22 * u, DIM, DIM, 0, 1);
            continue;
        }
        medal(c, aw, rx0 + 136 * u, my + 6 * u, 17 * u);
        c.layer();
        c.text(r.name, rx0 + 200 * u, my, 26 * u, WHITE, WHITE, -1, 1);
        c.text(ms_text(r.ms), rx1 - 50 * u, my, 28 * u, WHITE, SOFT, 1, 0);
    }
    c.footer({{2, "Session"}, {1, "Back"}});
}

// The title both card screens take from the post-test menu ("SAVE REPLAY").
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

// The game's 3D car in a panel (native: about x 60..250, y 90..178 of 320 x 240).
void card_car(FeCanvas& c, float px0, float py0, float px1, float py1) {
    float u = c.u;
    c.slant(px0, py0, px1, py1, 0, rgba(10, 12, 18, 200), rgba(4, 5, 8, 220), 1.5f * u);
    float sx0 = 46, sy0 = 92, sx1 = 274, sy1 = 182, k = std::min((px1 - px0 - 40 * u) / (sx1 - sx0), (py1 - py0 - 40 * u) / (sy1 - sy0));
    float cx = (px0 + px1) * 0.5f, cy = (py0 + py1) * 0.5f, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f);
    c.layer();
}

// "- New File -" -> "NEW FILE"
std::string row_label(std::string s) {
    while (!s.empty() && (s[0] == '-' || s[0] == ' ')) s.erase(0, 1);
    while (!s.empty() && (s.back() == '-' || s.back() == ' ')) s.pop_back();
    return s;
}

// The memory card's file list: its rows as cards, the selected row's line,
// what a new file needs and what the card has free.
void card_files(FeCanvas& c) {
    float u = c.u;
    const Files& f = g_files_shown;
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop(settings_flow() ? "fe_race" : "fe_licence", 0.62f);
    c.header(settings_flow() ? "SIMULATION MODE  /  GO RACE  /  CAR SETTINGS" : "SIMULATION MODE  /  LICENSE TEST", card_title());
    float py0 = 236 * u, py1 = 900 * u;
    card_car(c, c.X0 + 96 * u, py0, c.X0 + 760 * u, py1);
    float rx0 = c.X0 + 800 * u, rx1 = c.X1 - 96 * u;
    c.slant(rx0, py0, rx1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(rx0, py0, rx0 + 8 * u, py1, ACCENT, ACCENT_D);
    float tx = rx0 + 50 * u;
    std::string hint, choice;
    std::vector<std::string> stats;
    std::vector<CardText> info = f.info;
    std::stable_sort(info.begin(), info.end(), [](const CardText& a, const CardText& b) { return a.y < b.y; });
    for (const CardText& t : info) {
        if (t.y < 60) hint = t.s;
        else if (t.y >= 205) choice = t.s;
        else stats.push_back(t.s);
    }
    c.text("FILES ON THE CARD", tx, py0 + 50 * u, 18 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    // the rows (the game's scroll: the ones it draws)
    float ry = py0 + 90 * u, rh = 66 * u, gap = 12 * u;
    int shown = std::min(f.nrows, 6);
    for (int i = 0; i < shown; i++, ry += rh + gap) {
        bool sel = f.row_item[i] == f.cur;
        std::vector<FileRow> r = f.rows[i];
        std::stable_sort(r.begin(), r.end(), [](const FileRow& a, const FileRow& b) { return a.x < b.x; });
        std::string main = r.empty() ? std::string() : row_label(r[0].s), rest;
        for (size_t k = 1; k < r.size(); k++) rest += (rest.empty() ? "" : "  ") + r[k].s;
        bool exit = main == "Exit";
        c.card(tx, ry, rx1 - 50 * u, ry + rh, sel, false, exit ? rgba(230, 200, 40) : main == "New File" ? rgba(40, 200, 120) : rgba(60, 120, 255));
        uint32_t tc = sel ? rgba(16, 18, 24) : WHITE, dc = sel ? rgba(60, 64, 76) : DIM;
        c.layer();
        c.text(fe_upper(main), tx + 50 * u, ry + rh * 0.5f, 25 * u, tc, tc, -1, 1);
        if (!rest.empty()) c.text(rest, rx1 - 80 * u, ry + rh * 0.5f, 20 * u, dc, dc, 1, 1);
    }
    if (f.count > shown) c.text("MORE BELOW", (tx + rx1 - 50 * u) * 0.5f, ry + 4 * u, 15 * u, DIM, DIM, 0, 1);
    if (!choice.empty()) c.text(choice, tx, py1 - 210 * u, 26 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    // card use: "need 12 sector", "0 files  81/81 sector free" (with a meter of the free part)
    float sy = py1 - 150 * u;
    for (const std::string& s : stats) {
        int a = 0, b = 0;
        size_t sl = s.find('/');
        if (sl != std::string::npos) {
            size_t st = s.rfind(' ', sl);
            a = atoi(s.c_str() + (st == std::string::npos ? 0 : st + 1));
            b = atoi(s.c_str() + sl + 1);
        }
        c.text(s, tx, sy, 20 * u, SOFT, SOFT, -1, 1);
        if (b > 0) {
            c.layer();
            c.meter(tx, sy + 22 * u, rx1 - 50 * u, sy + 34 * u, (float)a / (float)b, 20, rgba(60, 120, 255));
        }
        sy += 58 * u;
    }
    c.footer({{3, "Choose"}, {0, "OK"}});
    if (!hint.empty()) c.text(hint, tx, py0 - 22 * u, 17 * u, DIM, DIM, -1, 1);
}

// The name entry: the name with its caret, the keys (ASCII 0x20.. in rows of
// sixteen) and END.
void card_keyboard(FeCanvas& c) {
    float u = c.u;
    const Keyboard& k = g_kb;
    bool settings = settings_flow(), licence = !settings && licence_flow(), arcade = !settings && !licence && gtmain_from_arcade();
    c.brand = arcade ? "GRAN TURISMO  ARCADE" : "GRAN TURISMO  SIMULATION";
    bool replay = settings || kb_replay();
    c.backdrop(licence ? "fe_licence" : "fe_race", 0.66f);
    c.header(settings  ? "SIMULATION MODE  /  GO RACE  /  CAR SETTINGS"
             : licence ? "SIMULATION MODE  /  LICENSE TEST"
             : (arcade ? std::string("ARCADE") : std::string("SIMULATION MODE  /  GO RACE")) +
                   (gt_prerace_course().empty() ? std::string() : "  /  " + fe_upper(gt_prerace_course())),
             replay ? card_title() : std::string("NEW RECORD"));
    float x0 = c.X0 + 230 * u, x1 = c.X1 - 230 * u;
    // the name
    c.text(settings_flow() ? "NAME THE SETTINGS" : replay ? "NAME THE REPLAY" : "ENTER YOUR NAME", x0, 250 * u, 18 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    float fy0 = 272 * u, fy1 = 360 * u;
    c.slant(x0, fy0, x1, fy1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, fy1 - 4 * u, x1, fy1, ACCENT, ACCENT_D);
    c.layer();
    float nx = x0 + 40 * u, cap = 40 * u, my = (fy0 + fy1) * 0.5f;
    c.text(k.name, nx, my, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    int caret = std::clamp(k.caret, 0, (int)k.name.size());
    float cx = nx + c.text_w(k.name.substr(0, (size_t)caret), cap, 0) + 4 * u;
    if ((c.t / 20) % 2 == 0) c.rect(cx, my - cap * 0.6f, cx + 4 * u, my + cap * 0.6f, ACCENT, ACCENT);
    // the keys
    float ky0 = 410 * u, kh = 62 * u, kg = 10 * u, kw = (x1 - x0 - 15 * kg) / 16;
    for (int row = 0; row < 6; row++)
        for (int col = 0; col < (row == 5 ? 15 : 16); col++) {
            bool sel = k.row == row && k.col == col;
            float a = x0 + col * (kw + kg), b = ky0 + row * (kh + kg);
            if (sel) {
                c.rrect(a - 4 * u, b - 4 * u, a + kw + 4 * u, b + kh + 4 * u, 12 * u, rgba(255, 112, 28, 90), rgba(255, 112, 28, 40));
                c.rrect(a, b, a + kw, b + kh, 9 * u, rgba(250, 251, 255), rgba(212, 218, 232));
            } else {
                c.rrect(a, b, a + kw, b + kh, 9 * u, PANEL, PANEL_D);
            }
            c.layer();
            char ch = (char)(0x20 + 16 * row + col);
            uint32_t tc = sel ? rgba(16, 18, 24) : WHITE;
            if (ch == ' ') c.text("SP", a + kw * 0.5f, b + kh * 0.5f, 16 * u, sel ? tc : DIM, sel ? tc : DIM, 0, 1);
            else c.text(std::string(1, ch), a + kw * 0.5f, b + kh * 0.5f, 28 * u, tc, tc, 0, 1);
        }
    // END
    bool end = k.row >= 6;
    float ey0 = ky0 + 6 * (kh + kg) + 14 * u, ex0 = (x0 + x1) * 0.5f - 200 * u, ex1 = (x0 + x1) * 0.5f + 200 * u;
    c.card(ex0, ey0, ex1, ey0 + kh, end, false, ACCENT);
    c.layer();
    uint32_t ec = end ? rgba(16, 18, 24) : WHITE;
    c.text("END", (ex0 + ex1) * 0.5f + 10 * u, ey0 + kh * 0.5f, 28 * u, ec, ec, 0, 1);
    c.footer({{3, "Move"}, {0, end ? "Done" : "Type"}});
}

// The memory card dialog (Save Replay): the game's 3D car in a panel, the
// dialog's title and message, the line for the selected choice and the two choices.
void card_dialog(FeCanvas& c) {
    float u = c.u;
    const Card& d = g_card_shown;
    c.brand = "GRAN TURISMO  SIMULATION";
    bool settings = settings_flow();
    c.backdrop(settings ? "fe_race" : "fe_licence", settings ? 0.5f : 0.62f);
    c.header(settings ? "SIMULATION MODE  /  GO RACE  /  CAR SETTINGS" : "SIMULATION MODE  /  LICENSE TEST", card_title());
    float px0 = c.X0 + 96 * u, px1 = c.X0 + 1060 * u, py0 = 236 * u, py1 = 900 * u;
    if (settings) {   // no 3D car here: the car the settings are for, and what is kept
        c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
        c.rect(px0, py0, px1, py0 + 6 * u, rgba(60, 120, 255), rgba(30, 70, 190));
        float cx = (px0 + px1) * 0.5f, cy = py0 + 250 * u;
        c.disc(cx, cy, 130 * u, rgba(24, 27, 35), rgba(24, 27, 35));
        c.image("parttile_suspension", cx - 110 * u, cy - 110 * u, cx + 110 * u, cy + 110 * u);
        c.layer();
        c.text("YOUR CAR", px0 + 50 * u, py1 - 200 * u, 16 * u, DIM, DIM, -1, 1);
        std::string car = gt_prerace_car();
        c.text(car, px0 + 50 * u, py1 - 150 * u, 34 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text("Its settings, kept in a slot on the memory card.", px0 + 50 * u, py1 - 90 * u, 22 * u, SOFT, SOFT, -1, 1);
    } else {
        card_car(c, px0, py0, px1, py1);
    }
    // right: the dialog
    float rx0 = px1 + 40 * u, rx1 = c.X1 - 96 * u;
    c.slant(rx0, py0, rx1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(rx0, py0, rx0 + 8 * u, py1, ACCENT, ACCENT_D);
    float tx = rx0 + 50 * u, ty = py0 + 70 * u;
    // a memory card icon by the title
    c.rrect(tx, ty - 26 * u, tx + 38 * u, ty + 26 * u, 5 * u, SOFT, DIM);
    c.rect(tx + 8 * u, ty - 18 * u, tx + 30 * u, ty - 4 * u, rgba(30, 32, 40), rgba(30, 32, 40));
    c.layer();
    c.text(d.title.empty() ? "MEMORY CARD" : fe_upper(d.title), tx + 60 * u, ty, 24 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    ty += 90 * u;
    std::vector<CardText> lines = d.lines;
    std::stable_sort(lines.begin(), lines.end(), [](const CardText& a, const CardText& b) { return a.y < b.y; });
    for (const CardText& l : lines)
        for (const std::string& w : fe_wrap(l.s, 34 * u, rx1 - tx - 50 * u)) {
            c.text(w, tx, ty, 34 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
            ty += 56 * u;
        }
    if (!d.choice_line.empty()) c.text(d.choice_line, tx, ty + 10 * u, 24 * u, SOFT, SOFT, -1, 1);
    bool two = d.cur >= 0 && !d.opt[0].empty();
    if (two) {
        float by0 = py1 - 150 * u, by1 = py1 - 60 * u, gap = 30 * u, bw = (rx1 - tx - 50 * u - gap) * 0.5f;
        for (int i = 0; i < 2; i++) {
            bool sel = i == d.cur;
            float x0 = tx + i * (bw + gap), x1 = x0 + bw;
            c.card(x0, by0, x1, by1, sel, false, sel ? ACCENT : rgba(255, 255, 255, 60));
            uint32_t tc = sel ? rgba(16, 18, 24) : WHITE;
            c.layer();
            c.text(fe_upper(d.opt[i]), (x0 + x1) * 0.5f + 10 * u, (by0 + by1) * 0.5f, 26 * u, tc, tc, 0, 1);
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
    float w = c.text_w(g_rail_tag.name, 18 * u, 1) + 30 * u;
    c.slant(x + 14 * u, y - 17 * u, x + 14 * u + w, y + 17 * u, 6 * u, rgba(250, 251, 255, 245), rgba(212, 218, 232, 245));
    c.text(g_rail_tag.name, x + 30 * u, y, 18 * u, rgba(16, 18, 24), rgba(16, 18, 24), -1, 1);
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
    bool pole = !champ && p.kind == 0 && p.place == 0;   // the game's "Pole Position" (qualifying)
    int place = std::clamp(p.place, 0, 15) + 1;
    int metal = pole || place == 1 ? 3 : place == 2 ? 2 : place == 3 ? 1 : 0;
    c.brand = "GRAN TURISMO  SIMULATION";   // (GTMENU's status corner reads GTMENU's memory: not here)
    c.backdrop("fe_race", 0.62f);
    c.header("SIMULATION MODE  /  GO RACE", champ ? "CHAMPIONSHIP BONUS" : pole ? "POLE POSITION" : "RACE RESULT");
    auto fade = [&](int at) { return std::clamp((p.timer - at) / 12.0f, 0.0f, 1.0f); };
    auto with = [](uint32_t col, float f) { return (col & 0x00FFFFFFu) | ((uint32_t)(((col >> 24) & 0xFF) * f) << 24); };
    double t = (double)c.t / 60.0;

    float cx = c.X0 + 960 * u, x0 = cx - 760 * u, x1 = cx + 760 * u, y0 = 250 * u, y1 = 860 * u;
    c.slant(x0, y0, x1, y1, 0, rgba(14, 16, 22, 232), rgba(6, 7, 10, 242), 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, ACCENT, ACCENT_D);
    c.layer();

    // left: the place (and the trophy at a championship's end)
    float lx = x0 + 330 * u, ly = (y0 + y1) * 0.5f;
    float fp = fade(54);
    if (fp > 0) {
        const Metal& m = kMetal[metal];
        uint32_t light = rgba((int)m.l[0], (int)m.l[1], (int)m.l[2]), dark = rgba((int)(m.l[0] * 0.75f), (int)(m.l[1] * 0.65f), (int)(m.l[2] * 0.55f));
        if (metal == 0) light = WHITE, dark = rgba(200, 208, 224);
        uint32_t lc = light & 0x00FFFFFFu;
        c.disc(lx, ly - 30 * u, 270 * u, lc | ((uint32_t)(70 * fp) << 24), lc);
        if (metal) {
            const int rays = 14;
            for (int i = 0; i < rays; i++) {
                float a0 = (float)(t * 0.12) + 6.2831853f * i / rays, a1 = a0 + 6.2831853f / rays * 0.45f, r = 300 * u;
                c.quad(lx, ly - 30 * u, lx, ly - 30 * u, lx + std::cos(a1) * r, ly - 30 * u + std::sin(a1) * r, lx + std::cos(a0) * r,
                       ly - 30 * u + std::sin(a0) * r, lc | ((uint32_t)(26 * fp) << 24), lc);
            }
        }
        c.layer();
        if (champ && metal) {
            hd_trophy(c, metal, lx, ly - 70 * u, 330 * u * (0.85f + 0.15f * fp), (int)(255 * fp));
            c.layer();
            c.text(ordinal(place), lx, ly + 160 * u, 72 * u, with(light, fp), with(dark, fp), 0, 0, 0, 4 * u);
            c.text("IN THE CHAMPIONSHIP", lx, ly + 222 * u, 20 * u, with(SOFT, fp), with(SOFT, fp), 0, 1);
        } else {
            c.text(pole ? "POLE" : ordinal(place), lx, ly - 30 * u, 150 * u * (0.9f + 0.1f * fp), with(light, fp), with(dark, fp), 0, 0, 0, 6 * u);
            c.text(champ ? "IN THE CHAMPIONSHIP" : pole ? "FASTEST IN QUALIFYING" : "PLACE", lx, ly + 90 * u, 22 * u, with(SOFT, fp), with(SOFT, fp), 0, 1);
        }
    }
    c.rect(x0 + 640 * u, y0 + 70 * u, x0 + 642 * u, y1 - 70 * u, rgba(255, 255, 255, 30), rgba(255, 255, 255, 30));

    // right: the prize, then the bank
    float rx0 = x0 + 720 * u, rx1 = x1 - 80 * u;
    float f1 = fade(66), f2 = fade(78), f3 = fade(90);
    if (f1 > 0) {
        c.text(champ ? "CHAMPIONSHIP BONUS" : pole ? "POLE POSITION BONUS" : "PRIZE MONEY", rx0, y0 + 110 * u, 22 * u, with(ACCENT, f1), with(rgba(255, 150, 80), f1), -1, 1);
        // the prize as it pays in: the full amount struck in gold, what is still to pay below it
        c.text(commas(p.first) + " Cr.", rx0, y0 + 190 * u, 74 * u, with(rgba(255, 214, 130), f1), with(rgba(255, 170, 60), f1), -1, 0, 0, 3 * u);
    }
    if (f2 > 0) {
        float by = y0 + 300 * u;
        c.rect(rx0, by, rx1, by + 2 * u, with(rgba(255, 255, 255, 40), f2), with(rgba(255, 255, 255, 40), f2));
        // the bar: how much of the prize has gone in
        float k = p.first > 0 ? std::clamp(1.0f - (float)p.left / (float)p.first, 0.0f, 1.0f) : 1.0f;
        float bx0 = rx0, bx1 = rx1, bt = by + 40 * u, bb = bt + 14 * u;
        c.rect(bx0, bt, bx1, bb, with(rgba(255, 255, 255, 26), f2), with(rgba(255, 255, 255, 26), f2));
        if (k > 0) c.rect(bx0, bt, bx0 + (bx1 - bx0) * k, bb, with(ACCENT, f2), with(rgba(255, 150, 80), f2));
        c.text(p.left > 0 ? "TO PAY IN  " + commas(p.left) + " Cr." : "PAID IN", rx1, bb + 30 * u, 19 * u, with(DIM, f2), with(DIM, f2), 1, 1);
    }
    if (f3 > 0) {
        float sy = y0 + 470 * u;
        c.text("TOTAL CREDITS", rx0, sy, 22 * u, with(SOFT, f3), with(SOFT, f3), -1, 1);
        bool counting = p.left > 0 && p.timer >= 130;
        uint32_t vc = counting ? rgba(255, 236, 190) : WHITE;
        c.text(commas((int64_t)p.total - p.left) + " Cr.", rx0, sy + 80 * u, 64 * u, with(vc, f3), with(rgba(210, 218, 234), f3), -1, 0, 0, 3 * u);
    }
    if (p.timer >= 170) c.footer({{0, "Continue"}});
    else if (p.timer >= 130 && p.left > 0) c.footer({{0, "Skip"}});
}

namespace {
uint32_t fade_col(uint32_t col, float f) { return (col & 0x00FFFFFFu) | ((uint32_t)(((col >> 24) & 0xFF) * f) << 24); }
constexpr uint32_t PRIZE_GOLD = rgba(255, 214, 130), PRIZE_GOLD_D = rgba(255, 170, 60);

// The panel both championship-end screens sit in, and the slow gold rays
// behind their centrepiece at (cx, gy).
void champ_frame(FeCanvas& c, const char* title, float& cx, float& x0, float& x1, float& y0, float& y1) {
    float u = c.u;
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop("fe_race", 0.62f);
    c.header("SIMULATION MODE  /  GO RACE", title);
    cx = c.X0 + 960 * u, x0 = cx - 760 * u, x1 = cx + 760 * u, y0 = 230 * u, y1 = 900 * u;
    c.slant(x0, y0, x1, y1, 0, rgba(14, 16, 22, 232), rgba(6, 7, 10, 242), 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, ACCENT, ACCENT_D);
    c.layer();
}
void champ_rays(FeCanvas& c, float cx, float gy, float r, float f) {
    double t = (double)c.t / 60.0;
    const uint32_t glow = rgba(255, 216, 86, 0);
    c.disc(cx, gy, r * 0.8f, glow | ((uint32_t)(54 * f) << 24), glow);
    const int rays = 18;
    for (int i = 0; i < rays; i++) {
        float a0 = (float)(t * 0.08) + 6.2831853f * i / rays, a1 = a0 + 6.2831853f / rays * 0.42f;
        c.quad(cx, gy, cx, gy, cx + std::cos(a1) * r, gy + std::sin(a1) * r * 0.62f, cx + std::cos(a0) * r, gy + std::sin(a0) * r * 0.62f,
               glow | ((uint32_t)(22 * f) << 24), glow);
    }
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

// "You Have a New Car!": the prize car itself (tools/hd_cars.py's picture),
// its maker and name. Kind 1 is the game's "Bonus Item Acquired!" (no car).
void gt_new_car_build(FeCanvas& c) {
    float u = c.u, cx, x0, x1, y0, y1;
    int timer = g_newcar_timer;
    bool bonus = g_newcar_kind == 1;
    const std::string& code = g_prize_car;
    auto fade = [&](int at) { return std::clamp((timer - at) / 10.0f, 0.0f, 1.0f); };
    champ_frame(c, bonus ? "BONUS ITEM" : "PRIZE CAR", cx, x0, x1, y0, y1);

    float f1 = fade(0);
    c.text(bonus ? "BONUS ITEM ACQUIRED!" : "YOU HAVE A NEW CAR!", cx, y0 + 84 * u, 62 * u * (0.92f + 0.08f * f1), fade_col(PRIZE_GOLD, f1),
           fade_col(PRIZE_GOLD_D, f1), 0, 0, 0, 3 * u);
    if (bonus) {
        if (timer >= 60) c.footer({{0, "Continue"}});
        return;
    }

    // the car on the gold glow
    float gy = y0 + 350 * u, ph = 300 * u, pw = ph * 560.0f / 264.0f, fc = fade(6);
    champ_rays(c, cx, gy, 520 * u, fc);
    c.disc(cx, gy + ph * 0.42f, pw * 0.42f, rgba(255, 255, 255, (int)(26 * fc)), rgba(255, 255, 255, 0));   // the floor
    c.layer();
    float py0 = gy - ph * 0.5f, slide = (1 - fc) * 60 * u;
    if (!code.empty())
        c.image("car_" + code, cx - pw * 0.5f + slide, py0, cx + pw * 0.5f + slide, py0 + ph, rgba(255, 255, 255, (int)(255 * fc)));
    else
        c.image("car_covered", cx - pw * 0.5f, py0, cx + pw * 0.5f, py0 + ph, rgba(255, 255, 255, (int)(235 * fc)));
    c.layer();

    // the maker and the car's name, then where it went
    float ny = y1 - 140 * u, f3 = fade(16);
    if (f3 > 0) {
        std::string name = gtmain_car_name(code);
        std::string nm = name.empty() ? std::string("A NEW CAR") : fe_upper(name);
        float cap = 46 * u, room = x1 - x0 - 320 * u;
        float w = c.text_w(nm, cap);
        if (w > room) { cap *= room / w; w = room; }
        const char* logo = code_logo(code);
        float ls = 84 * u, gap = 26 * u, tw = w + (logo ? ls + gap : 0), tx = cx - tw * 0.5f;
        if (logo) {
            c.logo(logo, tx + ls * 0.5f, ny, ls, rgba(255, 255, 255, (int)(255 * f3)));
            tx += ls + gap;
        }
        c.layer();
        c.text(nm, tx, ny, cap, fade_col(WHITE, f3), fade_col(rgba(210, 218, 234), f3), -1, 0, 0, 2.5f * u);
        c.text("CHECK YOUR GARAGE", cx, ny + 66 * u, 20 * u, fade_col(SOFT, f3), fade_col(SOFT, f3), 0, 1);
    }
    if (timer >= 60) c.footer({{0, "Continue"}});
}
#endif

