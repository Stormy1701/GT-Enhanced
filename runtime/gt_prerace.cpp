// GT mode's pre-race menus redrawn (GTMAIN): see front_end.h.
//
// Before a race GTMAIN shows its general list menu (0x8003B9F8, hooked in
// gt_screens.cpp: struct +0 count, +1 cursor, +4 items {type, colour, -, -,
// string}) from a few places, told apart by the caller:
//   0x80036658  the time trial's menu (Start, Load Ghost Replay, Exit) over
//               the game's turning 3D car; its title "Time Trial" is a small
//               string (0x8003B1A0), the car and course big ones (0x80036238
//               / 0x8003628C)
//   0x800443A8  QUALIFY / FREE SESSION (Start Qualify, Test Run, Car
//               Settings, Entry List, Exit) and the race's own menus
//   0x80044CA4  SETTINGS (Settings, Change Parts, Save / Load Settings,
//               Start or Return)
// Those two screens print their title through 0x8003A874 from 0x8003B0FC,
// the selected item's line from 0x80043F8C, the car and course from
// 0x8004403C / 0x800440A0. ENTRY LIST (same title call) has a row per car:
// position and drivetrain / power / weight as small letters (0x8003A9A8,
// one call per letter), the name big (0x8004487C).
// After a session, its result (0x800329F4's one empty item): the title small
// (0x8003B1A0: "New Record!"), car / course small (0x80032548 / 0x80032574),
// labels and the ranking big from 0x8003240C ("Ranking", "6th", "Total
// Time", "Lap Time"), "New Record!" beside a time (0x80032234), each lap's
// "Lap" and number (0x800322C0 / 0x80032328), the times as small letters
// (0x8003ACCC, one call per letter). Labels slide in, drawn several times a
// frame at other x: kept by y.
// A question over the menu ("Start Qualify?" Yes / No, "Transmission" AT /
// MT) is the two-choice bar 0x80046B84 (struct +4 / +8 the labels, +12 the
// choice), its question a small string from 0x80046CF4.
#include "rt.h"
#include "front_end.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
constexpr uint32_t RA_TT_MENU = 0x80036658u, RA_SESSION_MENU = 0x800443A8u, RA_SETTINGS_MENU = 0x80044CA4u,
                   RA_RESULT_MENU = 0x800329F4u;
constexpr uint32_t C_RES_LABEL = 0x8003240Cu, C_RES_RECORD = 0x80032234u, C_RES_LAP = 0x800322C0u, C_RES_LAPN = 0x80032328u,
                   T_RES_CAR = 0x80032548u, T_RES_COURSE = 0x80032574u, T_TIME = 0x8003ACCCu;
constexpr uint32_t C_TITLE = 0x8003B0FCu, C_HELP = 0x80043F8Cu, C_CAR = 0x8004403Cu, C_COURSE = 0x800440A0u, C_TT_CAR = 0x80036238u,
                   C_TT_COURSE = 0x8003628Cu, C_ENTRY_NAME = 0x8004487Cu;
constexpr uint32_t T_TT_TITLE = 0x8003B1A0u, T_QUESTION = 0x80046CF4u, T_ENTRY = 0x8003A9A8u;

struct Item { int type, colour; bool dim; std::string label; };
struct Letter { int x, y; char ch; };
struct Entry { int y; std::string name; };
struct YStr { int y; std::string s; };
struct Pre {
    uint32_t menu_ra = 0;
    std::vector<Item> items;
    int cur = -1;
    std::string title, help, car, course, tt_title, question, opt[2];
    int choice = -1;
    std::vector<Entry> entries;
    std::vector<Letter> letters;
    std::vector<YStr> labels, records, laps;   // the result: big labels, "New Record!", lap numbers (by y)
    std::vector<Letter> times;                  // the result's time letters
};
void add_ystr(std::vector<YStr>& v, int y, const std::string& s) {
    for (const YStr& e : v)
        if (e.y == y && e.s == s) return;
    if (v.size() < 32) v.push_back({y, s});
}
Pre g_pending, g_shown, g_raw;   // raw: the last frame as drawn
uint64_t g_frame = ~0ull, g_menu_seen = ~0ull, g_choice_seen = ~0ull, g_entry_seen = ~0ull;

uint64_t frame_no() { return g_cpu.cycles / CYCLES_PER_FRAME; }
void next_frame() {
    uint64_t now = frame_no();
    if (now == g_frame) return;
    if (g_frame != ~0ull) {
        // keep the last frame's parts that this frame did not draw yet (some draw every other frame)
        Pre p = std::move(g_pending);
        if (p.items.empty() && now - g_menu_seen <= 4) { p.items = g_shown.items; p.cur = g_shown.cur; p.menu_ra = g_shown.menu_ra; }
        auto keep = [&](std::string& a, const std::string& b) { if (a.empty()) a = b; };
        keep(p.title, g_shown.title); keep(p.car, g_shown.car); keep(p.course, g_shown.course); keep(p.tt_title, g_shown.tt_title);
        keep(p.help, g_shown.help);
        if (p.question.empty() && now - g_choice_seen <= 4) { p.question = g_shown.question; }
        if (p.menu_ra == RA_RESULT_MENU && p.labels.empty()) { p.labels = g_shown.labels; p.records = g_shown.records; p.laps = g_shown.laps; p.times = g_shown.times; }
        // the entry list draws its rows over two frames: this frame's and the last frame's together
        Pre raw = p;
        if (now - g_entry_seen <= 4) {
            for (const Entry& e : g_raw.entries) {
                bool have = false;
                for (const Entry& f : p.entries) have |= f.name == e.name;
                if (!have) p.entries.push_back(e);
            }
            for (const Letter& L : g_raw.letters) {
                bool have = false;
                for (const Letter& M : p.letters) have |= M.x == L.x && M.y == L.y;
                if (!have) p.letters.push_back(L);
            }
        }
        g_raw = std::move(raw);
        g_shown = std::move(p);
    }
    g_pending = Pre{};
    g_frame = now;
}
bool in_gtmain() {
    const char* m = nullptr;
    dispatch_lookup(0x80010000u, &m);
    return m && strcmp(m, "gtmain") == 0;
}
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

void gt_prerace_menu(uint32_t ra, uint32_t m) {
    if (ra != RA_TT_MENU && ra != RA_SESSION_MENU && ra != RA_SETTINGS_MENU && ra != RA_RESULT_MENU) return;
    next_frame();
    Pre& p = g_pending;
    p.menu_ra = ra;
    p.items.clear();
    int n = (int8_t)mem_r8(m);
    p.cur = (int8_t)mem_r8(m + 1);
    uint32_t it = mem_r32(m + 4);
    for (int i = 0; i < n && i < 16; i++) {
        uint32_t e = it + 8u * (uint32_t)i;
        uint8_t t = mem_r8(e);
        p.items.push_back({t & 0x3F, (int)mem_r8(e + 1), (t & 0x40) != 0, ram_str(mem_r32(e + 4))});
    }
    g_menu_seen = frame_no();
}

void gt_prerace_big(uint32_t caller, int x, int y, const std::string& s) {
    (void)x;
    if (!in_gtmain()) return;
    next_frame();
    Pre& p = g_pending;
    switch (caller) {
    case C_TITLE:
        p.title = s;
        if (s == "ENTRY LIST") g_entry_seen = frame_no();
        break;
    case C_HELP: p.help = s; break;
    case C_CAR: case C_TT_CAR: p.car = s; break;
    case C_COURSE: case C_TT_COURSE: p.course = s; break;
    case C_ENTRY_NAME: if (p.entries.size() < 16) p.entries.push_back({y, s}); g_entry_seen = frame_no(); break;
    case C_RES_LABEL: add_ystr(p.labels, y, s); break;
    case C_RES_RECORD: add_ystr(p.records, y, s); break;
    case C_RES_LAPN: add_ystr(p.laps, y, s); break;
    }
}

void gt_prerace_text(uint32_t ra, int x, int y, const std::string& s) {
    if (ra != T_TT_TITLE && ra != T_QUESTION && ra != T_ENTRY && ra != T_TIME && ra != T_RES_CAR && ra != T_RES_COURSE) return;
    if (!in_gtmain()) return;
    next_frame();
    Pre& p = g_pending;
    if (ra == T_TT_TITLE) p.tt_title = s;
    else if (ra == T_QUESTION) { p.question = s; g_choice_seen = frame_no(); }
    else if (ra == T_RES_CAR) p.car = s;
    else if (ra == T_RES_COURSE) p.course = s;
    else if (ra == T_TIME) {
        if (s.size() == 1 && p.times.size() < 400) {
            bool have = false;
            for (const Letter& L : p.times) have |= L.x == x && L.y == y;
            if (!have) p.times.push_back({x, y, s[0]});
        }
    }
    else if (s.size() == 1 && p.letters.size() < 600) p.letters.push_back({x, y, s[0]});
}

void gt_prerace_choice(const std::string& a, const std::string& b, int cur) {
    if (!in_gtmain()) return;
    next_frame();
    g_pending.opt[0] = a;
    g_pending.opt[1] = b;
    g_pending.choice = cur;
    g_shown.opt[0] = a;   // the bar draws after the question: current at once
    g_shown.opt[1] = b;
    g_shown.choice = cur;
    g_choice_seen = frame_no();
}

bool gt_prerace_active() {
    if (!in_gtmain()) return false;
    uint64_t now = frame_no();
    bool menu = g_menu_seen != ~0ull && now - g_menu_seen <= 4 && !g_shown.items.empty();
    bool entries = g_entry_seen != ~0ull && now - g_entry_seen <= 4 && !g_shown.entries.empty();
    return menu || entries;
}

#ifdef GT_HEADLESS_ONLY
void gt_prerace_build(FeCanvas&) {}
#else
using namespace fe;

namespace {
const uint32_t INK = rgba(16, 18, 24), RACE = rgba(226, 36, 40), RACE_D = rgba(140, 16, 20);

uint32_t item_colour(int c) {
    switch (c) {
    case 0x04: return rgba(230, 40, 40);
    case 0x00: case 0x03: case 0x09: return rgba(255, 120, 30);
    case 0x05: case 0x0A: case 0x0B: return rgba(50, 110, 255);
    case 0x17: return rgba(40, 190, 120);
    case 0x16: return rgba(230, 200, 40);
    case 0x08: return rgba(150, 110, 240);
    }
    return ACCENT;
}

// Backdrop and header (GTMENU's credits / day are not in GTMAIN's memory: no status).
void frame(FeCanvas& c, float dim, const std::string& crumb, const std::string& title) {
    c.brand = "GRAN TURISMO  SIMULATION";
    c.backdrop("fe_race", dim);
    c.quad(0, 0, c.X0 + 980 * c.u, 0, c.X0 + 860 * c.u, c.H, 0, c.H, rgba(0, 0, 0, 110), rgba(0, 0, 0, 140), 120 * c.u);
    c.header(crumb, title);
}

// "Load Ghost Replay ..." -> "LOAD GHOST REPLAY"
std::string label(std::string s) {
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    return fe_upper(s);
}
// The game squeezes names: "S13SILVIA'88 Q's" -> "S13 SILVIA '88 Q's" where it can.
std::string car_name(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        char ch = s[i];
        if (i > 0 && ch == '\'' && isalnum((unsigned char)s[i - 1]) && i + 1 < s.size() && isdigit((unsigned char)s[i + 1])) o += ' ';
        if (i > 0 && isalpha((unsigned char)ch) && isdigit((unsigned char)s[i - 1]) && i >= 3 && isupper((unsigned char)ch) &&
            isalpha((unsigned char)s[i - 3]))
            o += ' ';
        o += ch;
    }
    return o;
}
std::string title_of(const Pre& p) {
    if (p.menu_ra == RA_TT_MENU) return "TIME TRIAL";
    if (p.title.empty()) return "RACE";
    std::string t;
    for (char ch : fe_upper(p.title)) t += ch == '/' ? std::string(" / ") : std::string(1, ch);
    return t;
}
const char* line_of(const std::string& item) {   // a line for the time trial items (the game prints none)
    std::string k = fe_upper(item);
    if (k.compare(0, 5, "START") == 0) return "Set out on the course and set the best time you can.";
    if (k.compare(0, 4, "LOAD") == 0) return "Race against a ghost saved on your memory card.";
    if (k.compare(0, 4, "EXIT") == 0) return "Back to the course choice.";
    return "";
}

// The car and course panel at the right; the time trial's with the game's 3D car.
void info_panel(FeCanvas& c, const Pre& p, float x0, float y0, float x1, float y1) {
    float u = c.u, tx = x0 + 40 * u, room = x1 - x0 - 80 * u;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, RACE, RACE_D);
    c.text("COURSE", tx, y0 + 50 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    std::string course = fe_upper(p.course);
    float cap = 34 * u, w = c.text_w(course, cap, 0);
    if (w > room) cap *= room / w;
    c.text(course, tx, y0 + 100 * u, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 2.5f * u);
    float my0 = y0 + 140 * u, my1 = p.menu_ra == RA_TT_MENU ? y0 + 310 * u : y1 - 170 * u;
    if (const char* f = fe_gt_course_file(p.course)) fe_course_map(c, f, x0 + 30 * u, my0, x1 - 30 * u, my1);
    c.layer();
    if (p.menu_ra == RA_TT_MENU) {   // the game's car turning on its floor: about (80, 100)-(270, 238) of 320 x 240
        float sx0 = 80, sy0 = 100, sx1 = 270, sy1 = 238;
        float k = std::min((x1 - x0 - 40 * u) / (sx1 - sx0), (y1 - 150 * u - my1) / (sy1 - sy0));
        float cx = (x0 + x1) * 0.5f, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, dy = my1 + 10 * u;
        c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy, cx + dw * 0.5f, dy + dh);
        c.layer();
    }
    c.rect(tx, y1 - 140 * u, x1 - 40 * u, y1 - 139 * u, rgba(255, 255, 255, 28), rgba(255, 255, 255, 28));
    c.text("YOUR CAR", tx, y1 - 104 * u, 16 * u, DIM, DIM, -1, 1);
    std::string car = car_name(p.car);
    cap = 30 * u;
    w = c.text_w(car, cap, 0);
    if (w > room) cap *= room / w;
    c.text(car, tx, y1 - 58 * u, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
}

// A question over the menu: its two choices.
void choice(FeCanvas& c, const Pre& p) {
    float u = c.u;
    c.rect(0, 0, c.W, c.H, rgba(0, 0, 0, 120), rgba(0, 0, 0, 150));
    float cx = c.X0 + 960 * u, x0 = cx - 440 * u, x1 = cx + 440 * u, y0 = 380 * u, y1 = 700 * u;
    c.slant(x0, y0, x1, y1, 0, rgba(14, 16, 22, 244), rgba(6, 7, 10, 250), 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, ACCENT, ACCENT_D);
    c.layer();
    std::string q = p.question;
    c.text(fe_upper(q), cx, y0 + 90 * u, 40 * u, WHITE, rgba(210, 218, 234), 0, 0, 0, 3 * u);
    float bw = 300 * u, gap = 40 * u, by0 = y1 - 140 * u, by1 = y1 - 60 * u;
    for (int i = 0; i < 2; i++) {
        float bx0 = cx - gap * 0.5f - bw + i * (bw + gap);
        bool sel = p.choice == i;
        c.card(bx0, by0, bx0 + bw, by1, sel, false, ACCENT);
        c.text(fe_upper(p.opt[i]), bx0 + bw * 0.5f + 8 * u, (by0 + by1) * 0.5f, 30 * u, sel ? INK : WHITE, sel ? INK : WHITE, 0, 0);
    }
}

void menu_screen(FeCanvas& c, const Pre& p) {
    float u = c.u;
    std::string title = title_of(p);
    frame(c, 0.45f, "SIMULATION MODE  /  GO RACE", title);
    // the items, down the left
    float x0 = c.X0 + 96 * u, x1 = c.X0 + 900 * u, y = 250 * u, rh = 78 * u;
    c.text(p.menu_ra == RA_SETTINGS_MENU ? "CAR SETTINGS" : p.menu_ra == RA_TT_MENU ? "BEAT THE RECORD" : "BEFORE THE RACE", x0, 214 * u,
           17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    for (size_t i = 0; i < p.items.size(); i++) {
        const Item& it = p.items[i];
        bool sel = (int)i == p.cur;
        if (it.type == 5 || it.type == 13) y += 22 * u;   // an item after a gap
        float sh = sel ? 22 * u : 0;
        c.card(x0 + sh, y, x1, y + rh - 12 * u, sel, it.dim, it.type == 12 || it.type == 0x0C ? item_colour(it.colour) : ACCENT);
        uint32_t tc = it.dim ? FAINT : sel ? INK : WHITE;
        c.text(label(it.label), x0 + sh + 60 * u, y + (rh - 12 * u) * 0.5f, 28 * u, tc, tc, -1, 0);
        y += rh;
    }
    // the selected item's line
    std::string line = p.help;
    if (p.menu_ra == RA_TT_MENU && p.cur >= 0 && p.cur < (int)p.items.size()) line = line_of(p.items[(size_t)p.cur].label);
    if (!line.empty() && p.question.empty()) {
        y += 30 * u;
        c.rect(x0, y, x0 + 6 * u, y + 44 * u, ACCENT, ACCENT_D);
        c.text(line, x0 + 26 * u, y + 22 * u, 24 * u, SOFT, SOFT, -1, 1);
    }
    info_panel(c, p, c.X1 - 96 * u - 760 * u, 236 * u, c.X1 - 96 * u, 900 * u);
    bool asking = !p.question.empty() && !p.opt[0].empty() && frame_no() - g_choice_seen <= 4;
    if (asking) {
        choice(c, p);
        c.footer({{2, "Choose"}, {0, "OK"}, {1, "Cancel"}});
    } else {
        c.footer({{3, "Choose"}, {0, "OK"}, {1, "Cancel"}});
    }
}

// "1:43:166" -> "1'43.166"
std::string time_text(const std::string& t) {
    std::string o;
    int colons = 0;
    for (char ch : t) {
        if (ch == ' ') continue;
        if (ch == ':') { o += colons++ == 0 ? '\'' : '.'; continue; }
        o += ch;
    }
    return o;
}
// The result's time on a line (letters within 2 px of y), "" if none.
std::string time_at(const Pre& p, int y) {
    std::vector<Letter> l;
    for (const Letter& L : p.times)
        if (std::abs(L.y - y) <= 2) l.push_back(L);
    std::sort(l.begin(), l.end(), [](const Letter& a, const Letter& b) { return a.x < b.x; });
    std::string s;
    for (const Letter& L : l) s += L.ch;
    return time_text(s);
}
bool record_at(const Pre& p, int y) {
    for (const YStr& r : p.records)
        if (std::abs(r.y - y) <= 4) return true;
    return false;
}

void result_screen(FeCanvas& c, const Pre& p) {
    float u = c.u;
    std::string title = p.tt_title.empty() ? std::string("RESULT") : fe_upper(p.tt_title);
    frame(c, 0.45f, "SIMULATION MODE  /  GO RACE  /  " + fe_upper(p.course), title);
    // the labels: the ranking, the total time (the time line under "Total Time"), the laps
    std::string rank;
    int total_y = -1000;
    for (const YStr& l : p.labels) {
        if (!l.s.empty() && isdigit((unsigned char)l.s[0])) rank = l.s;
        if (l.s == "Total Time") total_y = l.y;
    }
    std::string total;
    int total_line = -1000;
    for (const Letter& L : p.times)   // the first time line below the label
        if (L.y > total_y && L.y - total_y <= 24 && (total_line < -999 || L.y < total_line)) total_line = L.y;
    if (total_line > -1000) total = time_at(p, total_line);
    std::vector<YStr> laps = p.laps;
    std::sort(laps.begin(), laps.end(), [](const YStr& a, const YStr& b) { return a.y < b.y; });
    float x0 = c.X0 + 96 * u, x1 = c.X0 + 900 * u, y0 = 236 * u, y1 = 900 * u;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, RACE, RACE_D);
    float tx = x0 + 44 * u, tx1 = x1 - 44 * u, y = y0 + 60 * u;
    if (!rank.empty()) {
        c.text("RANKING", tx, y, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
        c.text(rank, tx - 4 * u, y + 80 * u, 92 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 4 * u);
        y += 160 * u;
    }
    if (!total.empty()) {
        c.text("TOTAL TIME", tx, y, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
        c.text(total, tx, y + 56 * u, 56 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
        if (record_at(p, total_line)) {
            float w = c.text_w("NEW RECORD", 18 * u, 1) + 30 * u, bx = tx1 - w;
            c.slant(bx, y + 40 * u, bx + w, y + 72 * u, 6 * u, rgba(40, 110, 255), rgba(20, 60, 170));
            c.text("NEW RECORD", bx + w * 0.5f + 3 * u, y + 56 * u, 18 * u, WHITE, WHITE, 0, 1);
        }
        y += 120 * u;
    }
    if (!laps.empty()) {
        c.text("LAP TIMES", tx, y, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
        y += 30 * u;
        float rh = std::min(56.0f * u, (y1 - 30 * u - y) / (float)laps.size());
        for (const YStr& l : laps) {
            std::string t = time_at(p, l.y);
            bool rec = record_at(p, l.y);
            c.card(tx, y, tx1, y + rh - 8 * u, false, false, rec ? rgba(40, 110, 255) : RACE);
            float my = y + (rh - 8 * u) * 0.5f;
            c.text("LAP " + l.s, tx + 50 * u, my, 22 * u, SOFT, SOFT, -1, 1);
            c.text(t, tx + 260 * u, my, 26 * u, WHITE, WHITE, -1, 0);
            if (rec) c.text("NEW RECORD", tx1 - 30 * u, my, 17 * u, rgba(120, 170, 255), rgba(120, 170, 255), 1, 1);
            y += rh;
        }
    }
    // the car turning behind (the game's 3D layer: about (30, 50)-(300, 235) of 320 x 240) and the course
    float px0 = x1 + 60 * u, px1 = c.X1 - 96 * u;
    float sx0 = 30, sy0 = 50, sx1 = 300, sy1 = 235;
    float k = std::min((px1 - px0) / (sx1 - sx0), (y1 - 250 * u - y0) / (sy1 - sy0));
    float cx = (px0 + px1) * 0.5f, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, y0, cx + dw * 0.5f, y0 + dh);
    c.layer();
    float iy = y1 - 200 * u;
    c.slant(px0, iy, px1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.text("YOUR CAR", px0 + 40 * u, iy + 44 * u, 16 * u, DIM, DIM, -1, 1);
    c.text(car_name(p.car), px0 + 40 * u, iy + 96 * u, 32 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text(fe_upper(p.course), px0 + 40 * u, iy + 150 * u, 20 * u, SOFT, SOFT, -1, 1);
    c.footer({{0, "Continue"}});
}

// ENTRY LIST: a row per car (position, name; drivetrain, power, weight).
void entry_list(FeCanvas& c, const Pre& p) {
    float u = c.u;
    frame(c, 0.5f, "SIMULATION MODE  /  GO RACE  /  " + fe_upper(p.course), p.title.empty() ? std::string("ENTRY LIST") : fe_upper(p.title));
    // the small letters into words per line: a row's line is a few px under its name
    struct Line { int y; std::vector<Letter> l; };
    std::vector<Line> lines;
    for (const Letter& L : p.letters) {
        Line* ln = nullptr;
        for (Line& x : lines)
            if (std::abs(x.y - L.y) <= 2) ln = &x;
        if (!ln) { lines.push_back({L.y, {}}); ln = &lines.back(); }
        ln->l.push_back(L);
    }
    auto words = [](std::vector<Letter> l) {
        std::sort(l.begin(), l.end(), [](const Letter& a, const Letter& b) { return a.x < b.x; });
        std::vector<std::pair<int, std::string>> out;
        int last = -100;
        for (const Letter& L : l) {
            if (out.empty() || L.x - last > 14) out.push_back({L.x, std::string()});
            out.back().second += L.ch;
            last = L.x;
        }
        return out;
    };
    std::vector<Entry> es = p.entries;
    std::sort(es.begin(), es.end(), [](const Entry& a, const Entry& b) { return a.y < b.y; });
    std::string mine = p.car;
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u, y0 = 236 * u;
    float rh = std::min(100.0f * u, (660 * u) / std::max<size_t>(1, es.size()));
    c.slant(x0, y0, x1, 900 * u, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, RACE, RACE_D);
    float cx_drive = x0 + 900 * u, cx_hp = x0 + 1100 * u, cx_lb = x1 - 60 * u;
    c.text("DRIVETRAIN", cx_drive, y0 + 40 * u, 15 * u, DIM, DIM, 0, 1);
    c.text("POWER", cx_hp, y0 + 40 * u, 15 * u, DIM, DIM, 1, 1);
    c.text("WEIGHT", cx_lb, y0 + 40 * u, 15 * u, DIM, DIM, 1, 1);
    float ry = y0 + 64 * u;
    for (size_t i = 0; i < es.size() && i < 8; i++, ry += rh) {
        const Entry& e = es[i];
        std::string pos = std::to_string(i + 1), drive, hp, lb;
        for (const Line& ln : lines) {
            int d = ln.y - e.y;
            if (d >= 2 && d <= 8) {   // the position's line (the name sits a few px above)
                for (auto& w : words(ln.l))
                    if (w.first < 50 && isdigit((unsigned char)w.second[0])) pos = w.second.substr(0, w.second.find('.'));
            } else if (d >= 13 && d <= 21) {
                for (auto& w : words(ln.l)) {
                    const std::string& s = w.second;
                    if (s.size() > 2 && s.compare(s.size() - 2, 2, "HP") == 0) hp = s.substr(0, s.size() - 2) + " HP";
                    else if (s.size() > 2 && s.compare(s.size() - 2, 2, "lb") == 0) lb = s.substr(0, s.size() - 2) + " lb";
                    else if (drive.empty()) drive = s;
                }
            }
        }
        bool me = e.name == mine;
        float my = ry + rh * 0.5f - 6 * u;
        c.card(x0 + 24 * u, ry + 4 * u, x1 - 24 * u, ry + rh - 8 * u, me, false, me ? ACCENT : RACE);
        uint32_t tc = me ? INK : WHITE, dc = me ? rgba(60, 64, 76) : SOFT;
        c.text(pos, x0 + 96 * u, my, 34 * u, tc, tc, 0, 0);
        c.text(car_name(e.name), x0 + 150 * u, my, 28 * u, tc, tc, -1, 0);
        c.text(drive, cx_drive, my, 22 * u, dc, dc, 0, 1);
        c.text(hp, cx_hp, my, 22 * u, dc, dc, 1, 1);
        c.text(lb, cx_lb, my, 22 * u, dc, dc, 1, 1);
    }
    c.footer({{1, "Back"}});
}
}  // namespace

void gt_prerace_build(FeCanvas& c) {
    const Pre& p = g_shown;
    uint64_t now = frame_no();
    if (g_entry_seen != ~0ull && now - g_entry_seen <= 4 && (g_menu_seen == ~0ull || g_entry_seen >= g_menu_seen))
        entry_list(c, p);
    else if (p.menu_ra == RA_RESULT_MENU)
        result_screen(c, p);
    else
        menu_screen(c, p);
}
#endif
