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
//
// CAR SETTINGS (the SETTINGS menu's screens):
//   PARTS SETTINGS (0x800450F0) and CHANGE PARTS (0x800456E0) are a column of
//   category icons and a table (0x8004BD78, hooked: ot, table, x, y, -,
//   alpha, row mode). Table +0 rows, +1 cursor, +4 rows {type, data} of 8
//   bytes, +8 the category ("SUSPENSION"), +12 / +16 the column heads. Row
//   types (&0x1F; 0x20 = fixed, drawn grey): 0 two values {label, s16 front,
//   s16 rear, s8 decimals, s8 unit}, 1 one value {label, s16, s8 decimals, s8
//   unit}, 2 gear ratios {label, s8 count, names[], s16 ratios at +40, 3
//   decimals}, 3 a part {label, name}. The icons: lists 0x800927C4 / 0x80093080
//   (+0 count, +13 cursor), their tables at 0x80092D14 / 0x80092D58. Row mode
//   (the cursor in the table) = s8 0x800B5344.
//   A setting's sliders (SUSPENSION:DAMPER ...): 0x8004D998 per slider (hooked:
//   ot, item, x, y, alpha, selected): item +0 label, s16 min +4, max +6, value
//   +8, s8 decimals +10, unit +11 >> 4, s16 offset +12 (shown = value - offset).
//   A part's choices (SUSPENSION:TIRES ...): the list menu from 0x80045D74
//   (0x40 = not owned).
// Titles settle at y = 1 and slide in / out together: the screen shown is the
// one whose title is nearest that.
#include "rt.h"
#include "front_end.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

bool gtmain_from_arcade();   // hooks.cpp

namespace {
constexpr uint32_t RA_TT_MENU = 0x80036658u, RA_SESSION_MENU = 0x800443A8u, RA_SETTINGS_MENU = 0x80044CA4u,
                   RA_RESULT_MENU = 0x800329F4u;
constexpr uint32_t C_RES_LABEL = 0x8003240Cu, C_RES_RECORD = 0x80032234u, C_RES_LAP = 0x800322C0u, C_RES_LAPN = 0x80032328u,
                   T_RES_CAR = 0x80032548u, T_RES_COURSE = 0x80032574u, T_TIME = 0x8003ACCCu;
constexpr uint32_t C_TITLE = 0x8003B0FCu, C_HELP = 0x80043F8Cu, C_CAR = 0x8004403Cu, C_COURSE = 0x800440A0u, C_TT_CAR = 0x80036238u,
                   C_TT_COURSE = 0x8003628Cu, C_ENTRY_NAME = 0x8004487Cu;
constexpr uint32_t T_TT_TITLE = 0x8003B1A0u, T_QUESTION = 0x80046CF4u, T_ENTRY = 0x8003A9A8u;
constexpr uint32_t RA_PART_MENU = 0x80045D74u, RA_TABLE_SETTINGS = 0x80045210u, RA_TABLE_PARTS = 0x80045800u,
                   C_PARTS_CAR = 0x80045180u, C_PARTS_CAR2 = 0x80045770u, ROW_MODE = 0x800B5344u;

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

// ---- CAR SETTINGS ----
std::string g_title;          // the last title drawn, and its y (the screen it belongs to)
int g_title_y = 0, g_menu_title_y = 0;
std::map<std::string, std::string> g_help;   // the selected line per title
struct PRow {
    int type = 0;
    bool fixed = false;
    std::string label, text;    // text: a part's name (type 3)
    int v[2] = {0, 0}, dec = 0, unit = 0, n = 0;
    std::vector<std::pair<std::string, int>> gears;
};
struct PTable {
    int screen = 0;             // 0 PARTS SETTINGS, 1 CHANGE PARTS
    std::string title, header, col[2];
    std::vector<PRow> rows;
    std::vector<std::string> cats;
    int cur = -1, cat = -1, title_y = 0;
    bool row_mode = false;
};
struct PSlider { std::string label; int min = 0, max = 0, value = 0, off = 0, dec = 0, unit = 0; bool sel = false; };
struct PSliders { std::string title; int title_y = 0; std::vector<PSlider> s; };
struct PChooser { std::string title; int title_y = 0, cur = -1; std::vector<Item> items; };
PTable g_table, g_table_pending;
PSliders g_sliders, g_sliders_pending;
PChooser g_chooser;
std::string g_parts_car;
uint64_t g_table_seen = ~0ull, g_slider_seen = ~0ull, g_chooser_seen = ~0ull, g_parts_frame = ~0ull;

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
    if (ra == RA_PART_MENU) {
        if (!in_gtmain()) return;
        PChooser ch;
        ch.title = g_title;
        ch.title_y = g_title_y;
        int n = (int8_t)mem_r8(m);
        ch.cur = (int8_t)mem_r8(m + 1);
        uint32_t it = mem_r32(m + 4);
        for (int i = 0; i < n && i < 16; i++) {
            uint32_t e = it + 8u * (uint32_t)i;
            uint8_t t = mem_r8(e);
            ch.items.push_back({t & 0x3F, (int)mem_r8(e + 1), (t & 0x40) != 0, ram_str(mem_r32(e + 4))});
        }
        g_chooser = std::move(ch);
        g_chooser_seen = frame_no();
        return;
    }
    if (ra != RA_TT_MENU && ra != RA_SESSION_MENU && ra != RA_SETTINGS_MENU && ra != RA_RESULT_MENU) return;
    next_frame();
    g_menu_title_y = g_title_y;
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
        g_title = s;
        g_title_y = y;
        p.title = s;
        if (s == "ENTRY LIST") g_entry_seen = frame_no();
        break;
    case C_HELP: p.help = s; g_help[g_title] = s; break;
    case C_PARTS_CAR: case C_PARTS_CAR2: g_parts_car = s; break;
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

namespace {
void parts_frame() {   // the table and sliders draw once a frame: the last complete frame's are shown
    uint64_t now = frame_no();
    if (now == g_parts_frame) return;
    if (g_parts_frame != ~0ull) {
        if (!g_table_pending.header.empty()) g_table = std::move(g_table_pending);
        if (!g_sliders_pending.s.empty()) g_sliders = std::move(g_sliders_pending);
    }
    g_table_pending = PTable{};
    g_sliders_pending = PSliders{};
    g_parts_frame = now;
}
}  // namespace

extern "C" void hook_parts_table(CPU* c, RecompFunc orig) {
    uint32_t ra = c->r[31], tab = c->r[5];
    if (in_gtmain() && (ra == RA_TABLE_SETTINGS || ra == RA_TABLE_PARTS)) {
        parts_frame();
        PTable t;
        t.screen = ra == RA_TABLE_PARTS ? 1 : 0;
        t.title = g_title;
        t.title_y = g_title_y;
        t.header = ram_str(mem_r32(tab + 8));
        t.col[0] = ram_str(mem_r32(tab + 12));
        t.col[1] = ram_str(mem_r32(tab + 16));
        int n = (int8_t)mem_r8(tab);
        t.cur = (int8_t)mem_r8(tab + 1);
        t.row_mode = (int8_t)mem_r8(ROW_MODE) != 0;
        uint32_t rows = mem_r32(tab + 4);
        for (int i = 0; i < n && i < 16; i++) {
            uint32_t r = rows + 8u * (uint32_t)i, d = mem_r32(r + 4);
            uint8_t ty = mem_r8(r);
            PRow row;
            row.type = ty & 0x1F;
            row.fixed = (ty & 0x20) != 0;
            row.label = ram_str(mem_r32(d));
            switch (row.type) {
            case 0:
                row.v[0] = (int16_t)mem_r16(d + 4);
                row.v[1] = (int16_t)mem_r16(d + 6);
                row.dec = (int8_t)mem_r8(d + 8);
                row.unit = (int8_t)mem_r8(d + 9);
                row.n = 2;
                break;
            case 1:
                row.v[0] = (int16_t)mem_r16(d + 4);
                row.dec = (int8_t)mem_r8(d + 6);
                row.unit = (int8_t)mem_r8(d + 7);
                row.n = 1;
                break;
            case 2: {
                int k = (int8_t)mem_r8(d + 4);
                for (int g = 0; g < k && g < 8; g++)
                    row.gears.push_back({ram_str(mem_r32(d + 8 + 4u * (uint32_t)g)), (int16_t)mem_r16(d + 40 + 2u * (uint32_t)g)});
                row.dec = 3;
                break;
            }
            case 3: row.text = ram_str(mem_r32(d + 4)); break;
            }
            t.rows.push_back(std::move(row));
        }
        // the categories: the icon list beside the table
        uint32_t list = t.screen ? 0x80093080u : 0x800927C4u, tabs = t.screen ? 0x80092D58u : 0x80092D14u;
        int nc = (int8_t)mem_r8(list);
        t.cat = (int8_t)mem_r8(list + 13);   // (+1 is not the cursor)
        for (int i = 0; i < nc && i < 8; i++) {
            uint32_t ti = mem_r32(tabs + 4u * (uint32_t)i);
            t.cats.push_back((ti >> 24) == 0x80 ? ram_str(mem_r32(ti + 8)) : std::string());
        }
        static const bool mlog = dev_env("GT_MENULOG") != nullptr;
        if (mlog) {
            static std::string last;
            std::string l = "table " + t.title + " / " + t.header + " cur=" + std::to_string(t.cur) + (t.row_mode ? " rows" : " cats") +
                            " cat=" + std::to_string(t.cat) + ":";
            for (const std::string& k : t.cats) l += " " + k;
            for (const PRow& r : t.rows)
                l += " [" + std::to_string(r.type) + (r.fixed ? "f " : " ") + r.label + " " + std::to_string(r.v[0]) + "," + std::to_string(r.v[1]) +
                     " d" + std::to_string(r.dec) + " u" + std::to_string(r.unit) + " " + r.text + "]";
            if (l != last) rt_log(0, "%s", l.c_str());
            last = l;
        }
        // during a slide two titles' tables can draw: keep the settled one
        if (g_table_pending.header.empty() || std::abs(t.title_y - 1) < std::abs(g_table_pending.title_y - 1)) g_table_pending = std::move(t);
        g_table_seen = frame_no();
    }
    orig(c);
}

extern "C" void hook_parts_slider(CPU* c, RecompFunc orig) {
    if (in_gtmain()) {
        parts_frame();
        uint32_t it = c->r[5];
        PSlider sl;
        sl.label = ram_str(mem_r32(it));
        sl.min = (int16_t)mem_r16(it + 4);
        sl.max = (int16_t)mem_r16(it + 6);
        sl.value = (int16_t)mem_r16(it + 8);
        sl.dec = (int8_t)mem_r8(it + 10);
        sl.unit = mem_r8(it + 11) >> 4;
        sl.off = (int16_t)mem_r16(it + 12);
        sl.sel = mem_r32(c->r[29] + 20) != 0;
        static const bool mlog = dev_env("GT_MENULOG") != nullptr;
        if (mlog) {
            static std::string last;
            char b[200];
            snprintf(b, sizeof b, "slider %s '%s' min=%d max=%d v=%d off=%d dec=%d unit=%d b11=%02x sel=%d", g_title.c_str(), sl.label.c_str(),
                     sl.min, sl.max, sl.value, sl.off, sl.dec, sl.unit, mem_r8(it + 11), sl.sel);
            if (last != b) rt_log(0, "%s", b);
            last = b;
        }
        PSliders& ps = g_sliders_pending;
        if (ps.s.empty()) { ps.title = g_title; ps.title_y = g_title_y; }
        if (ps.title == g_title && ps.s.size() < 8) ps.s.push_back(sl);
        g_slider_seen = frame_no();
    }
    orig(c);
}

namespace {
bool recent(uint64_t seen) { return seen != ~0ull && frame_no() - seen <= 4; }
// Which car settings screen shows (0 none, 1 the table, 2 sliders, 3 a part's choices): the one whose title is
// nearest its settled y, unless the menu's is nearer.
int parts_screen() {
    int best = 0, by = 1 << 30;
    auto take = [&](int k, uint64_t seen, int ty) {
        if (!recent(seen)) return;
        int d = std::abs(ty - 1);
        if (d < by || (d == by && k > best)) { best = k; by = d; }
    };
    take(1, g_table_seen, g_table.title_y);
    take(2, g_slider_seen, g_sliders.title_y);
    take(3, g_chooser_seen, g_chooser.title_y);
    if (best && recent(g_menu_seen) && !g_shown.items.empty() && std::abs(g_menu_title_y - 1) < by) return 0;
    return best;
}
}  // namespace

#ifdef GT_HEADLESS_ONLY
std::string gt_prerace_course() { return g_shown.course; }
std::string gt_prerace_car() { return g_parts_car.empty() ? g_shown.car : g_parts_car; }
#endif
bool gt_prerace_active() {
    if (!in_gtmain()) return false;
    if (parts_screen()) return true;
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
    c.brand = gtmain_from_arcade() ? "GRAN TURISMO  ARCADE" : "GRAN TURISMO  SIMULATION";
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
    frame(c, 0.45f, (gtmain_from_arcade() ? "ARCADE  /  " : "SIMULATION MODE  /  GO RACE  /  ") + fe_upper(p.course), title);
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
                    else if (s.size() > 2 && s.compare(s.size() - 2, 2, "lb") == 0) lb = fe_weight_lb(s.substr(0, s.size() - 2));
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
std::string gt_prerace_course() { return g_shown.course; }
std::string gt_prerace_car() { return car_name(g_parts_car.empty() ? g_shown.car : g_parts_car); }
namespace {
// ---- CAR SETTINGS --------------------------------------------------------------------

const uint32_t SET_BLUE = rgba(60, 120, 255), SET_BLUE_D = rgba(30, 70, 190);

// "SUSPENSION:DAMPER" -> {"SUSPENSION", "DAMPER"}
std::pair<std::string, std::string> split_title(const std::string& t) {
    size_t k = t.find(':');
    if (k == std::string::npos) return {fe_upper(t), ""};
    return {fe_upper(t.substr(0, k)), fe_upper(t.substr(k + 1))};
}
// A value with its decimals (negative: tens), as the game prints it.
std::string fixed_num(int v, int dec) {
    if (dec <= 0) {
        for (int i = 0; i < -dec; i++) v *= 10;
        return std::to_string(v);
    }
    bool neg = v < 0;
    int a = neg ? -v : v, p = 1;
    for (int i = 0; i < dec; i++) p *= 10;
    char b[32];
    snprintf(b, sizeof b, "%s%d.%0*d", neg ? "-" : "", a / p, dec, a % p);
    return b;
}
// The unit beside a setting (the game draws it as a small picture): by its name.
const char* unit_of(const std::string& label) {
    std::string k = fe_upper(label);
    if (k.find("SPRING") != std::string::npos) return "kg/mm";
    if (k.find("HEIGHT") != std::string::npos) return "mm";
    if (k.find("CAMBER") != std::string::npos) return "deg";
    if (k.find("DOWNFORCE") != std::string::npos || k.find("GEAR") != std::string::npos || k.find("FINAL") != std::string::npos) return "";
    return "level";
}
// The category's picture (the tune shops' HD pictograms).
const char* category_pic(const std::string& cat) {
    std::string k = fe_upper(cat);
    if (k.find("SUSPENSION") != std::string::npos) return "parttile_suspension";
    if (k.find("ENGINE") != std::string::npos) return "parttile_engine";
    if (k.find("DRIVETRAIN") != std::string::npos || k.find("TRANSMISSION") != std::string::npos) return "parttile_transmission";
    if (k.find("ASPIRATION") != std::string::npos || k.find("TURBO") != std::string::npos) return "parttile_turbo";
    if (k.find("BRAKE") != std::string::npos) return "parttile_brake";
    if (k.find("TIRE") != std::string::npos) return "parttile_tire";
    return "parttile_others";
}
// A part's picture (tools/hd_parts.py) from its choice screen's title and the choice.
const char* part_pic(const std::string& what, const std::string& choice) {
    std::string k = fe_upper(what), ch = fe_upper(choice);
    if (k.find("TIRE") != std::string::npos) return ch.compare(0, 6, "RACING") == 0 ? "partpic_slick" : "partpic_tyre";
    if (k.find("BRAKE") != std::string::npos) return "partpic_brake";
    if (k.find("STABILIZER") != std::string::npos) return "partpic_stabilizer";
    if (k.find("SUSPENSION") != std::string::npos) return "partpic_suspension";
    if (k.find("COMPUTER") != std::string::npos || k.find("ROM") != std::string::npos) return "partpic_rom";
    if (k.find("TURBINE") != std::string::npos || k.find("TURBO") != std::string::npos) return "partpic_turbo";
    if (k.find("NA") == 0 || k.find("TUNING") != std::string::npos) return "partpic_natune";
    if (k.find("GEAR") != std::string::npos) return "partpic_gearbox";
    if (k.find("FLYWHEEL") != std::string::npos) return "partpic_flywheel";
    if (k.find("CLUTCH") != std::string::npos) return "partpic_clutch";
    if (k.find("SHAFT") != std::string::npos) return "partpic_shaft";
    if (k.find("MUFFLER") != std::string::npos) return "partpic_muffler";
    if (k.find("INTERCOOLER") != std::string::npos) return "partpic_intercooler";
    if (k.find("WEIGHT") != std::string::npos) return "partpic_weight";
    if (k.find("PORT") != std::string::npos) return "partpic_ports";
    if (k.find("BALANC") != std::string::npos) return "partpic_balance";
    if (k.find("DISPLACEMENT") != std::string::npos || k.find("BORE") != std::string::npos) return "partpic_bore";
    return nullptr;
}
// "Semi-R : S H" -> "SEMI-RACING", "FRONT SOFT / REAR HARD"; else the name and "".
std::pair<std::string, std::string> choice_label(const std::string& s) {
    size_t k = s.find(':');
    if (k == std::string::npos) return {fe_upper(s), ""};
    std::string a = s.substr(0, k), b = s.substr(k + 1);
    while (!a.empty() && a.back() == ' ') a.pop_back();
    std::string kind = fe_upper(a) == "SEMI-R" ? "SEMI-RACING" : fe_upper(a);
    std::vector<char> c;
    for (char ch : b)
        if (ch == 'S' || ch == 'H' || ch == 'M') c.push_back(ch);
    auto word = [](char ch) { return ch == 'S' ? "SOFT" : ch == 'H' ? "HARD" : "MEDIUM"; };
    if (c.size() == 2) return {kind, std::string("FRONT ") + word(c[0]) + "  /  REAR " + word(c[1])};
    return {kind, fe_upper(b)};
}
float fit_cap(FeCanvas& c, const std::string& s, float cap, float room, int font = 0) {
    float w = c.text_w(s, cap, font);
    return w > room ? cap * room / w : cap;
}
// A value and its unit, right-aligned at x.
void value_unit(FeCanvas& c, const std::string& v, const char* unit, float x, float y, float cap, uint32_t col) {
    float uw = 0;
    if (unit && *unit) uw = c.text(unit, x, y + cap * 0.18f, cap * 0.5f, DIM, DIM, 1, 1) + 8 * c.u;
    c.text(v, x - uw, y, cap, col, col, 1, 0);
}

void car_settings_frame(FeCanvas& c, const std::string& title, const std::string& crumb) {
    frame(c, 0.5f, crumb, title);
}

// The categories down the left (the game's icon column).
void category_tabs(FeCanvas& c, const PTable& t, float x0, float x1, float y0) {
    float u = c.u, h = 118 * u, gap = 14 * u;
    for (size_t i = 0; i < t.cats.size(); i++) {
        bool sel = (int)i == t.cat, active = sel && !t.row_mode;
        float y = y0 + i * (h + gap), sh = sel ? 18 * u : 0;
        c.card(x0 + sh, y, x1, y + h, active, false, sel ? SET_BLUE : rgba(70, 76, 92));
        if (sel && t.row_mode) c.rect(x0 + sh, y, x0 + sh + 8 * u, y + h, SET_BLUE, SET_BLUE_D);
        float ix = x0 + sh + 78 * u, iy = y + h * 0.5f;
        uint32_t bg = active ? rgba(40, 30, 26) : rgba(24, 27, 35);
        c.disc(ix, iy, 46 * u, bg, bg);
        c.image(category_pic(t.cats[i]), ix - 40 * u, iy - 40 * u, ix + 40 * u, iy + 40 * u, sel ? WHITE : rgba(150, 156, 170));
        c.layer();
        uint32_t tc = active ? INK : sel ? WHITE : DIM;
        std::string name = fe_upper(t.cats[i]);
        c.text(name, ix + 64 * u, iy, fit_cap(c, name, 24 * u, x1 - ix - 84 * u), tc, tc, -1, 0);
    }
}

// PARTS SETTINGS / CHANGE PARTS: the categories, the table, the car.
void parts_table_screen(FeCanvas& c, const Pre& p) {
    const PTable& t = g_table;
    float u = c.u;
    std::string title = t.screen ? "CHANGE PARTS" : "PARTS SETTINGS";
    car_settings_frame(c, title, "SIMULATION MODE  /  GO RACE  /  CAR SETTINGS");
    float lx0 = c.X0 + 96 * u, lx1 = c.X0 + 470 * u, y0 = 236 * u;
    c.text("CATEGORY", lx0, 214 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    category_tabs(c, t, lx0, lx1, y0);
    // the table
    float tx0 = lx1 + 40 * u, tx1 = c.X1 - 96 * u - 500 * u, ty1 = 820 * u;
    c.slant(tx0, y0, tx1, ty1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(tx0, y0, tx1, y0 + 6 * u, SET_BLUE, SET_BLUE_D);
    float px = tx0 + 40 * u, py = y0 + 54 * u;
    c.text(fe_upper(t.header), px, py, 30 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    bool two = !t.col[0].empty() || !t.col[1].empty();
    float c1 = tx1 - 270 * u, c2 = tx1 - 50 * u;   // right edges of the two value columns
    if (t.screen == 0 && two) {
        c.text(fe_upper(t.col[0]), c1, py, 16 * u, DIM, DIM, 1, 1);
        c.text(fe_upper(t.col[1]), c2, py, 16 * u, DIM, DIM, 1, 1);
    } else if (t.screen == 1) {
        c.text("FITTED", c2, py, 16 * u, DIM, DIM, 1, 1);
    }
    float ry = y0 + 96 * u, rh = 72 * u;
    for (size_t i = 0; i < t.rows.size() && ry < ty1 - 40 * u; i++) {
        const PRow& r = t.rows[i];
        bool sel = t.row_mode && (int)i == t.cur;
        float h = r.type == 2 ? std::max<float>(rh, (float)r.gears.size() * 44 * u + 28 * u) : rh;
        if (r.type == 2) {   // a tall row: a plain panel (a card's slanted stripe would cross the label)
            uint32_t bg = sel ? rgba(255, 255, 255, 235) : rgba(255, 255, 255, 14);
            c.rect(px - 16 * u, ry, tx1 - 24 * u, ry + h - 10 * u, bg, bg);
            uint32_t st = r.fixed ? rgba(70, 76, 92) : SET_BLUE;
            c.rect(px - 16 * u, ry, px - 8 * u, ry + h - 10 * u, st, st);
            c.layer();
        } else {
            c.card(px - 16 * u, ry, tx1 - 24 * u, ry + h - 10 * u, sel, false, r.fixed ? rgba(70, 76, 92) : SET_BLUE);
        }
        uint32_t lc = sel ? INK : r.fixed ? DIM : WHITE, vc = sel ? INK : r.fixed ? SOFT : WHITE;
        float my = ry + (rh - 10 * u) * 0.5f;
        std::string lab = fe_upper(r.label);
        float room = (r.type == 0 ? c1 - 200 * u : r.type == 2 ? c1 - 150 * u : c2 - 260 * u) - px - 30 * u;
        c.text(lab, px + 30 * u, my, fit_cap(c, lab, 24 * u, room), lc, lc, -1, 1);
        const char* unit = unit_of(r.label);
        switch (r.type) {
        case 0:
            value_unit(c, fixed_num(r.v[0], r.dec), unit, c1, my, 32 * u, vc);
            value_unit(c, fixed_num(r.v[1], r.dec), unit, c2, my, 32 * u, vc);
            break;
        case 1: value_unit(c, fixed_num(r.v[0], r.dec), unit, c2, my, 32 * u, vc); break;
        case 2: {
            float gy = ry + 34 * u;
            for (const auto& g : r.gears) {
                c.text(fe_upper(g.first), c1 - 120 * u, gy, 20 * u, sel ? rgba(60, 64, 76) : DIM, sel ? rgba(60, 64, 76) : DIM, -1, 1);
                c.text(fixed_num(g.second, 3), c2, gy, 28 * u, vc, vc, 1, 0);
                gy += 44 * u;
            }
            break;
        }
        case 3: {
            std::string v = r.text.empty() ? std::string("----") : fe_upper(r.text);
            uint32_t col = r.text.empty() ? (sel ? rgba(60, 64, 76) : FAINT) : vc;
            c.text(v, c2, my, fit_cap(c, v, 28 * u, c2 - c1 + 120 * u), col, col, 1, 0);
            break;
        }
        }
        ry += h;
    }
    // the selected line
    auto it = g_help.find(t.title);
    if (it != g_help.end() && !it->second.empty()) {
        float hy = ty1 + 40 * u;
        c.rect(tx0, hy, tx0 + 6 * u, hy + 44 * u, ACCENT, ACCENT_D);
        c.text(it->second, tx0 + 26 * u, hy + 22 * u, 24 * u, SOFT, SOFT, -1, 1);
    }
    info_panel(c, p, c.X1 - 96 * u - 460 * u, y0, c.X1 - 96 * u, 900 * u);
    if (t.row_mode)
        c.footer({{3, "Choose"}, {0, t.screen ? "Change" : "Adjust"}, {1, "Back"}});
    else
        c.footer({{3, "Category"}, {2, "Into the table"}, {1, "Back"}});
}

// A setting's sliders (SUSPENSION:DAMPER): front / rear, min to max.
void sliders_screen(FeCanvas& c, const Pre& p) {
    const PSliders& ps = g_sliders;
    float u = c.u;
    auto tt = split_title(ps.title);
    car_settings_frame(c, tt.second.empty() ? tt.first : tt.second, "SIMULATION MODE  /  GO RACE  /  PARTS SETTINGS  /  " + tt.first);
    float x0 = c.X0 + 96 * u, x1 = c.X1 - 96 * u - 560 * u, y0 = 236 * u;
    c.text("ADJUST", x0, 214 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    float rh = 150 * u, y = y0;
    std::string unit = unit_of(tt.second);
    for (const PSlider& s : ps.s) {
        bool sel = s.sel;
        c.slant(x0 + (sel ? 0 : 18 * u), y, x1, y + rh - 18 * u, 0, sel ? rgba(30, 22, 18, 236) : PANEL, sel ? rgba(14, 10, 8, 240) : PANEL_D, 1.5f * u);
        c.rect(x0 + (sel ? 0 : 18 * u), y, x0 + (sel ? 8 : 26) * u, y + rh - 18 * u, sel ? ACCENT : rgba(70, 76, 92), sel ? ACCENT_D : rgba(70, 76, 92));
        float lx = x0 + 50 * u, my = y + 50 * u;
        c.text(fe_upper(s.label), lx, my, 30 * u, sel ? ACCENT : WHITE, sel ? rgba(255, 150, 80) : rgba(210, 218, 234), -1, 0);
        value_unit(c, fixed_num(s.value - s.off, s.dec), unit.c_str(), lx + 420 * u, my, 46 * u, WHITE);
        // the bar: min .. max, the value's notch
        float bx0 = lx + 480 * u, bx1 = x1 - 60 * u, by = my;
        int span = s.max - s.min;
        float f = span > 0 ? std::clamp((float)(s.value - s.min) / (float)span, 0.0f, 1.0f) : 0.0f;
        c.rrect(bx0, by - 6 * u, bx1, by + 6 * u, 6 * u, rgba(255, 255, 255, 30), rgba(255, 255, 255, 30));
        if (f > 0) c.rrect(bx0, by - 6 * u, bx0 + (bx1 - bx0) * f, by + 6 * u, 6 * u, sel ? ACCENT : SET_BLUE, sel ? ACCENT_D : SET_BLUE_D);
        if (span > 0 && span <= 30)
            for (int k = 0; k <= span; k++) {
                float tx = bx0 + (bx1 - bx0) * (float)k / (float)span;
                c.rect(tx - 1 * u, by + 14 * u, tx + 1 * u, by + 24 * u, rgba(255, 255, 255, 60), rgba(255, 255, 255, 60));
            }
        float nx = bx0 + (bx1 - bx0) * f;
        c.disc(nx, by, 15 * u, sel ? WHITE : SOFT, sel ? WHITE : SOFT);
        c.layer();
        c.text("MIN  " + fixed_num(s.min - s.off, s.dec), bx0, by + 46 * u, 16 * u, DIM, DIM, -1, 1);
        c.text(fixed_num(s.max - s.off, s.dec) + "  MAX", bx1, by + 46 * u, 16 * u, DIM, DIM, 1, 1);
        y += rh;
    }
    // the game's drawing of the car with the part marked (its 2D sprites, about (0, 100)-(320, 180))
    float dy0 = y + 10 * u, dy1 = 820 * u;
    if (dy1 - dy0 > 120 * u) {
        c.rrect(x0, dy0, x1, dy1, 18 * u, rgba(8, 10, 14, 200), rgba(4, 5, 8, 220));
        float k = std::min((x1 - x0 - 40 * u) / 320.0f, (dy1 - dy0 - 30 * u) / 80.0f);
        float cx = (x0 + x1) * 0.5f, cy = (dy0 + dy1) * 0.5f;
        c.sprite(0, 100, 320, 180, cx - 160 * k, cy - 40 * k, cx + 160 * k, cy + 40 * k);
    }
    auto it = g_help.find(ps.title);
    if (it != g_help.end() && !it->second.empty()) {
        float hy = 850 * u;
        c.rect(x0, hy, x0 + 6 * u, hy + 44 * u, ACCENT, ACCENT_D);
        c.text(it->second, x0 + 26 * u, hy + 22 * u, 24 * u, SOFT, SOFT, -1, 1);
    }
    info_panel(c, p, c.X1 - 96 * u - 520 * u, y0, c.X1 - 96 * u, 900 * u);
    c.footer({{2, "Adjust"}, {3, "Front / Rear"}, {0, "OK"}, {1, "Cancel"}});
}

// A part's choices (SUSPENSION:TIRES): the parts you have, the part's picture.
void chooser_screen(FeCanvas& c, const Pre& p) {
    const PChooser& ch = g_chooser;
    float u = c.u;
    auto tt = split_title(ch.title);
    car_settings_frame(c, tt.second.empty() ? tt.first : tt.second, "SIMULATION MODE  /  GO RACE  /  CHANGE PARTS  /  " + tt.first);
    float x0 = c.X0 + 96 * u, x1 = c.X0 + 960 * u, y0 = 236 * u;
    c.text("FIT A PART YOU OWN", x0, 214 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    size_t n = ch.items.size();
    float rh = std::min(78.0f * u, (660 * u) / (float)std::max<size_t>(1, n));
    float y = y0;
    std::string sel_label;
    for (size_t i = 0; i < n; i++) {
        const Item& it = ch.items[i];
        bool sel = (int)i == ch.cur;
        if (sel) sel_label = it.label;
        auto lab = choice_label(it.label);
        float sh = sel ? 22 * u : 0;
        c.card(x0 + sh, y, x1, y + rh - 10 * u, sel, it.dim, it.dim ? rgba(70, 76, 92) : SET_BLUE);
        uint32_t tc = it.dim ? FAINT : sel ? INK : WHITE;
        float my = y + (rh - 10 * u) * 0.5f;
        float cap = std::min(28 * u, rh * 0.38f);
        float tag = it.dim ? c.text_w("NOT OWNED", 15 * u, 1) + 50 * u : 30 * u;
        float w = c.text(lab.first, x0 + sh + 50 * u, my, cap, tc, tc, -1, 0);
        if (!lab.second.empty()) {
            uint32_t sc = it.dim ? FAINT : sel ? rgba(60, 64, 76) : SOFT;
            float sx = x0 + sh + 50 * u + w + 24 * u;
            c.text(lab.second, sx, my, fit_cap(c, lab.second, cap * 0.7f, x1 - tag - sx, 1), sc, sc, -1, 1);
        }
        if (it.dim) c.text("NOT OWNED", x1 - 30 * u, my, 15 * u, FAINT, FAINT, 1, 1);
        y += rh;
    }
    // the part
    float px0 = x1 + 50 * u, px1 = c.X1 - 96 * u, py1 = 700 * u;
    c.slant(px0, y0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, y0, px1, y0 + 6 * u, SET_BLUE, SET_BLUE_D);
    c.text(tt.second.empty() ? tt.first : tt.second, px0 + 40 * u, y0 + 50 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    auto lab = choice_label(sel_label);
    c.text(lab.first, px0 + 40 * u, y0 + 100 * u, fit_cap(c, lab.first, 40 * u, px1 - px0 - 80 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    if (!lab.second.empty()) c.text(lab.second, px0 + 40 * u, y0 + 146 * u, 20 * u, SOFT, SOFT, -1, 1);
    if (const char* pic = part_pic(tt.second, sel_label)) {
        float bx0 = px0 + 40 * u, bx1 = px1 - 40 * u, by0 = y0 + 180 * u, by1 = py1 - 30 * u;
        float cx = (bx0 + bx1) * 0.5f, cy = (by0 + by1) * 0.5f;
        float w = std::min(bx1 - bx0, (by1 - by0) * 2.2f), h = w / 2.2f;
        c.image(pic, cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
        c.layer();
    }
    auto it = g_help.find(ch.title);
    if (it != g_help.end() && !it->second.empty()) {
        float hy = py1 + 40 * u;
        c.rect(px0, hy, px0 + 6 * u, hy + 44 * u, ACCENT, ACCENT_D);
        c.text(it->second, px0 + 26 * u, hy + 22 * u, 24 * u, SOFT, SOFT, -1, 1);
    }
    std::string car = car_name(g_parts_car.empty() ? p.car : g_parts_car);
    if (!car.empty()) {
        c.text("YOUR CAR", px0 + 40 * u, 860 * u, 16 * u, DIM, DIM, -1, 1);
        c.text(car, px0 + 40 * u, 900 * u, 26 * u, WHITE, WHITE, -1, 0);
    }
    c.footer({{3, "Choose"}, {0, "Fit"}, {1, "Back"}});
}
}  // namespace

void gt_prerace_build(FeCanvas& c) {
    const Pre& p = g_shown;
    switch (parts_screen()) {
    case 1: parts_table_screen(c, p); return;
    case 2: sliders_screen(c, p); return;
    case 3: chooser_screen(c, p); return;
    }
    uint64_t now = frame_no();
    if (g_entry_seen != ~0ull && now - g_entry_seen <= 4 && (g_menu_seen == ~0ull || g_entry_seen >= g_menu_seen))
        entry_list(c, p);
    else if (p.menu_ra == RA_RESULT_MENU)
        result_screen(c, p);
    else
        menu_screen(c, p);
}
#endif
