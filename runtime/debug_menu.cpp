// Debug menu for testing GT mode progress: award licences and mark events
// complete without driving them. Off for players: it only opens when
// gtrecomp.ini has [dev] debug_menu=1 (or GT_DEBUGMENU=1 is set), with F8,
// on GT mode's menus (GTMENU), and while it is up the game sees an idle pad.
//
// It writes straight into GTMENU's copy of the save block (0x8009B8F0), so
// autosave (autosave.cpp) writes the change to the card like any progress:
//   licences  block + 0x2B54 + 8 * class (class 0 B, 1 A, 2 International A):
//             8 bytes, one per test (0 none, 1 bronze, 2 silver, 3 gold); the
//             8th test is the licence itself (GTMENU 0x800126B4 checks it,
//             0x8001260C opens it once tests 1-7 are passed)
//   events    block + 0x406C + event: the best finish (0 never finished, 1 won,
//             2 second, ...); GTMAIN 0x80022DA4 keeps the best at a series' end.
//             Event ids follow GTMENU's entry table 0x80058AB0 and GTMAIN's
//             event table 0x8008F544 (24 bytes each, its course list at +0).
// Pages the game has already set up (an event list, the licence lists) show
// a change when they are next opened.
//
// GT_DEBUGMENU=1 turns it on like the ini; GT_DEBUGMENU=2 also opens it by
// itself once GTMENU is up (for screenshots).
// Headless / scripted: GT_DEBUG_PROGRESS="lic=<0-3>,events=<0-6>" applies the
// same once GTMENU is running (lic: every test of every class; events: every
// event's best finish, 1 = won).
#include "rt.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#ifndef GT_HEADLESS_ONLY
#include "ui.h"
#endif

namespace {

constexpr uint32_t BLOCK = 0x8009B8F0u, LIC = BLOCK + 0x2B54u, EVENTS = BLOCK + 0x406Cu;
constexpr int N_EVENTS = 22;

const char* const kLicence[3] = {"B Licence", "A Licence", "International A Licence"};
const char* const kAward[4] = {"None", "Bronze", "Silver", "Gold"};
const char* const kEvent[N_EVENTS] = {
    "Sunday Cup", "Clubman Cup", "Gran Turismo Cup", "GT World Cup",
    "Normal Car Speed Contest", "Hard-Tuned Car Speed Contest", "Lightweight K Cup", "FF Challenge",
    "FR Challenge", "4WD Challenge",
    "Spot Race: High Speed Ring", "Spot Race: Grand Valley East", "Spot Race: Autumn Ring Mini",
    "Spot Race: Trial Mountain", "Spot Race: Deep Forest",
    "Megaspeed Cup", "US vs Japan", "UK vs Japan", "UK vs US",
    "Grand Valley 300km", "All-Night Endurance I", "All-Night Endurance II",
};

bool in_gtmenu() {
    const char* name = nullptr;
    dispatch_lookup(0x80010000u, &name);
    return name && strcmp(name, "gtmenu") == 0;
}

// A licence class as one value: the award every test has, or -1 when they differ.
int licence_level(int cls) {
    int a = mem_r8(LIC + 8u * (uint32_t)cls);
    for (uint32_t t = 1; t < 8; t++)
        if (mem_r8(LIC + 8u * (uint32_t)cls + t) != a) return -1;
    return a;
}
int licence_passed(int cls) {
    int n = 0;
    for (uint32_t t = 0; t < 8; t++) n += mem_r8(LIC + 8u * (uint32_t)cls + t) != 0;
    return n;
}
void set_licence(int cls, int award) {
    for (uint32_t t = 0; t < 8; t++) mem_w8(LIC + 8u * (uint32_t)cls + t, (uint8_t)std::clamp(award, 0, 3));
}
int event_result(int e) { return mem_r8(EVENTS + (uint32_t)e); }
void set_event(int e, int place) { mem_w8(EVENTS + (uint32_t)e, (uint8_t)std::clamp(place, 0, 6)); }

void log_change(const char* what) { rt_log(0, "debug menu: %s", what); }

// ---- rows ----
enum Row { R_LIC0, R_LIC1, R_LIC2, R_ALL_GOLD, R_NO_LIC, R_WIN_ALL, R_CLEAR_EVENTS, R_EVENT0 };
constexpr int N_ROWS = R_EVENT0 + N_EVENTS;

bool g_open = false;
int g_row = 0, g_top = 0;

std::string row_label(int r) {
    if (r <= R_LIC2) return kLicence[r - R_LIC0];
    switch (r) {
    case R_ALL_GOLD: return "Award every licence (all gold)";
    case R_NO_LIC: return "Take every licence away";
    case R_WIN_ALL: return "Win every event";
    case R_CLEAR_EVENTS: return "Clear every event result";
    default: return kEvent[r - R_EVENT0];
    }
}
std::string row_value(int r) {
    if (r <= R_LIC2) {
        int cls = r - R_LIC0, l = licence_level(cls);
        if (l >= 0 && l <= 3) return kAward[l];
        char b[48];
        snprintf(b, sizeof b, "Mixed (%d/8 passed)", licence_passed(cls));
        return b;
    }
    if (r >= R_EVENT0) {
        int v = event_result(r - R_EVENT0);
        if (v == 0) return "Not finished";
        if (v == 1) return "Won";
        static const char* const kPlace[] = {"", "", "2nd", "3rd", "4th", "5th", "6th"};
        return v <= 6 ? kPlace[v] : std::to_string(v) + "th";
    }
    return "";
}

void step(int r, int dir) {   // Left / Right on a value row
    if (r <= R_LIC2) {
        int cls = r - R_LIC0, l = licence_level(cls);
        if (l < 0) l = dir > 0 ? 0 : 3;   // mixed: Right starts from None, Left from Gold
        else l = (l + dir + 4) % 4;
        set_licence(cls, l);
        log_change(kLicence[cls]);
    } else if (r >= R_EVENT0) {
        int e = r - R_EVENT0, v = event_result(e);
        // order: Not finished, Won, 2nd .. 6th
        v = (std::min(v, 6) + dir + 7) % 7;
        set_event(e, v);
        log_change(kEvent[e]);
    }
}
void activate(int r) {   // Cross / Enter
    switch (r) {
    case R_ALL_GOLD: for (int c = 0; c < 3; c++) set_licence(c, 3); log_change("all licences gold"); break;
    case R_NO_LIC: for (int c = 0; c < 3; c++) set_licence(c, 0); log_change("licences cleared"); break;
    case R_WIN_ALL: for (int e = 0; e < N_EVENTS; e++) set_event(e, 1); log_change("every event won"); break;
    case R_CLEAR_EVENTS: for (int e = 0; e < N_EVENTS; e++) set_event(e, 0); log_change("event results cleared"); break;
    default: step(r, 1); break;
    }
}

// GT_DEBUG_PROGRESS, once GTMENU has been up a little while (its block loaded).
void scripted() {
    static const char* spec = getenv("GT_DEBUG_PROGRESS");
    static int seen = 0;
    static bool done = false;
    if (!spec || done) return;
    if (!in_gtmenu()) { seen = 0; return; }
    if (++seen < 120) return;
    done = true;
    const char* l = strstr(spec, "lic=");
    const char* e = strstr(spec, "events=");
    if (l) for (int c = 0; c < 3; c++) set_licence(c, atoi(l + 4));
    if (e) for (int i = 0; i < N_EVENTS; i++) set_event(i, atoi(e + 7));
    rt_log(0, "debug menu: GT_DEBUG_PROGRESS %s applied", spec);
}

}  // namespace

// The game sees an idle pad while it is up (sio_pad.cpp).
bool debug_menu_pad(uint8_t& lo, uint8_t& hi) {
    if (!g_open) return false;
    lo = hi = 0xFF;
    return true;
}

// Once a frame, windowed or headless (host_headless.cpp headless_frame).
void debug_menu_tick() { scripted(); }

#ifndef GT_HEADLESS_ONLY
int config_int(const char* key, int def);
void input_suppress_until_release();

namespace {
bool enabled() {
    static const bool on = getenv("GT_DEBUGMENU") ? atoi(getenv("GT_DEBUGMENU")) != 0 : config_int("dev.debug_menu", 0) != 0;
    return on;
}
}  // namespace

// F8 (host_win32.cpp).
void debug_menu_toggle() {
    if (!enabled()) return;
    if (g_open) { g_open = false; return; }
    if (!in_gtmenu()) { rt_log(0, "debug menu: only on GT mode's menus"); return; }
    g_open = true;
}


// Once a frame with the menu input (host_win32.cpp); returns true while open.
bool debug_menu_frame(const MenuInput& in) {
    // GT_DEBUGMENU=2: opens by itself once GTMENU has been up 2 s (screenshots of it)
    static int auto_wait = 0;
    static bool auto_done = false;
    if (!auto_done && getenv("GT_DEBUGMENU") && atoi(getenv("GT_DEBUGMENU")) == 2) {
        if (!in_gtmenu()) auto_wait = 0;
        else if (++auto_wait == 120) { g_open = true; auto_done = true; rt_log(0, "debug menu: opened (GT_DEBUGMENU=2)"); }
    }
    if (!g_open) return false;
    if (!in_gtmenu()) { g_open = false; return false; }
    if (in.back || in.toggle) {
        rt_log(0, "debug menu: closed");
        g_open = false;
        input_suppress_until_release();
        return false;
    }
    if (in.up) g_row = (g_row + N_ROWS - 1) % N_ROWS;
    if (in.down) g_row = (g_row + 1) % N_ROWS;
    if (in.left) step(g_row, -1);
    if (in.right) step(g_row, 1);
    if (in.accept) activate(g_row);
    return true;
}

namespace {
uint32_t rgba(int r, int g, int b, int a = 255) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}
void box(UiItem::Kind k, float x0, float y0, float x1, float y1, float r, uint32_t c0, uint32_t c1) {
    UiItem it;
    it.kind = k; it.x0 = x0; it.y0 = y0; it.x1 = x1; it.y1 = y1; it.r = r; it.c0 = c0; it.c1 = c1;
    g_ui.push_back(it);
}
void text(const std::string& s, float x, float y, float cap, uint32_t c, int align) {
    UiItem it;
    it.kind = UiItem::TEXT; it.x0 = x; it.y0 = y; it.r = cap; it.c0 = c; it.c1 = c; it.align = align; it.shadow = 1;
    it.text = s;
    g_ui.push_back(it);
}
}  // namespace

// Appends the panel to g_ui (after ui_overlay_build).
void debug_menu_build() {
    if (!g_open) return;
    int W, H;
    ui_output_size(W, H);
    float u = std::min(H / 1080.0f, W / 1240.0f);
    float pw = 1000 * u, rh = 34 * u;
    const int visible = std::min(N_ROWS, (int)((H - 260 * u) / rh));
    if (g_row < g_top) g_top = g_row;
    if (g_row >= g_top + visible) g_top = g_row - visible + 1;
    float ph = 150 * u + visible * rh;
    float x0 = (W - pw) * 0.5f, y0 = (H - ph) * 0.5f, x1 = x0 + pw;
    box(UiItem::RECT, 0, 0, (float)W, (float)H, 0, rgba(0, 0, 0, 150), rgba(0, 0, 0, 150));
    box(UiItem::RRECT, x0, y0, x1, y0 + ph, 14 * u, rgba(30, 33, 44, 248), rgba(14, 16, 22, 248));
    box(UiItem::RECT, x0 + 14 * u, y0 + 70 * u, x1 - 14 * u, y0 + 73 * u, 0, rgba(255, 122, 24), rgba(255, 122, 24));
    text("DEBUG: GT MODE PROGRESS", x0 + 34 * u, y0 + 38 * u, 26 * u, rgba(255, 255, 255), -1);
    text("Saved by autosave", x1 - 34 * u, y0 + 38 * u, 18 * u, rgba(150, 156, 170), 1);
    float y = y0 + 96 * u;
    for (int i = 0; i < visible; i++) {
        int r = g_top + i;
        float cy = y + i * rh + rh * 0.5f;
        bool sel = r == g_row;
        if (sel) box(UiItem::RRECT, x0 + 20 * u, cy - rh * 0.46f, x1 - 20 * u, cy + rh * 0.46f, 8 * u,
                     rgba(255, 122, 24, 70), rgba(255, 122, 24, 50));
        bool action = r >= R_ALL_GOLD && r < R_EVENT0;
        uint32_t lc = action ? rgba(255, 200, 150) : rgba(235, 238, 245);
        text(row_label(r), x0 + 40 * u, cy, 19 * u, lc, -1);
        std::string v = row_value(r);
        if (!v.empty()) {
            text(sel ? "<  " + v + "  >" : v, x1 - 40 * u, cy, 19 * u,
                 v == "Won" || v == "Gold" ? rgba(255, 214, 90) : rgba(170, 196, 255), 1);
        }
        // section gaps: a thin line before the actions and before the events
        if (r == R_ALL_GOLD || r == R_EVENT0)
            box(UiItem::RECT, x0 + 40 * u, cy - rh * 0.5f, x1 - 40 * u, cy - rh * 0.5f + 1.5f * u, 0,
                rgba(80, 86, 100), rgba(80, 86, 100));
    }
    if (g_top > 0) text("more above", (x0 + x1) * 0.5f, y0 + 84 * u, 14 * u, rgba(130, 136, 150), 0);
    if (g_top + visible < N_ROWS) text("more below", (x0 + x1) * 0.5f, y0 + ph - 44 * u, 14 * u, rgba(130, 136, 150), 0);
    text("Up/Down: choose   Left/Right: change   Enter/A: apply   Back/B or F8: close", (x0 + x1) * 0.5f,
         y0 + ph - 22 * u, 16 * u, rgba(150, 156, 170), 0);
}
#endif
