// HD race HUD for Gran Turismo: capture (hooks, every build) and the HD
// text drawing (windowed build). See gt_hud.h.
//
// GTMAIN's text system: 0x8006C770 selects one of four font sizes (0: the
// 6 px tachometer numerals, 1: 8 px labels and timers, 2: 12 px values, 3:
// the large position digit), 0x8006C644 places the text cursor, 0x8006C55C
// prints one character there (0x8006C700 prints a string, 0x8006C6A8 a
// printf through it) and 0x800723F8 prints a proportional string (font,
// ot, x, y, str on the stack). Every glyph is one 20-byte sprite packet
// (x at +8, y at +10, w at +16, h at +18) from the packet bump pointer
// 0x800BFE7C, linked into the ordering-table entry of the HUD element.
//
// HUD elements (a0 = ordering-table entry, a1/a2 = x/y in 320x240):
//   0x8002D8C0 total time      0x8002D9F8 lap time (+ earlier laps)
//   0x8002DBAC total record    0x8002DCC0 fastest lap
//   0x8002FC9C lap counter     0x8002FB70 race position (box + digit + suffix)
//   0x8002C2E0 tachometer (a3 = car): dial, needle, gear box, speed
//
// While an element runs, each glyph it prints is recorded with its character
// and the cell the game put its sprite in; afterwards only those glyph
// sprites are unlinked from the element's ordering-table chain. The game's
// own shapes (position box, tachometer dial and needle, gear box) stay, and
// the renderer draws every character in its original cell, colour and
// outline at output resolution, so the HUD keeps its look without the
// 320x240 bitmap font. The game's code still runs in full, so the emulated
// CPU time (and the race timing) is unchanged.
#include "gt_hud.h"
#include "rt.h"
#include "pgxp.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>

bool arcade_course_without_map();   // arcade_courses.cpp
void units_tach_begin(uint32_t car, uint16_t& speed, uint8_t& flag, bool& on);   // gt_units.cpp
void units_tach_end(uint32_t car, uint16_t speed, uint8_t flag, bool on);

bool g_gt_hud_on = false;
// Frame capture for the course previews (GT_CAPTURE, render_d3d11.cpp): races and
// replays without any HUD (every element's packets are unlinked again).
bool g_capture_clean = dev_env("GT_CAPTURE") != nullptr;
bool g_gt_hud_edges = false;

extern std::string g_race_course_name;   // arcade_courses.cpp: the course raced

namespace {

enum Role : uint8_t { R_NONE, R_LAP, R_POS, R_TOTAL, R_LAPTIME, R_RECORD, R_FASTEST, R_TACH, R_TITLE, R_COUNT, R_LAPPOP, R_SPLIT, R_PAUSE, R_MSG, R_REPLAY, R_RESLIST, R_RESBOX, R_BIG };

// One printed character and the cell (native px) of its sprite.
// rgb: the sprite's tint (0xBBGGRR, 0x808080 = the texture as is).
struct Glyph { char ch; uint8_t role, font; int16_t x0, y0, x1, y1; uint32_t rgb; };
// A car on the course map: centre (native px) and colour (0xBBGGRR).
struct MapDot { float x, y; uint32_t rgb; };
// A flat box an element drew (results bars), native px; rgb 0xBBGGRR.
struct Box { int16_t x0, y0, x1, y1; uint32_t rgb; bool semi; };
struct Tach { bool on = false; float x = 0, y = 0, rpm = 0, full = 1; int n = 0, red = 0; };
// Endurance races' tyre graphic (0x8002C95C): a 16x26 car seen from above at
// (x, y) native, its tyres (front left, front right, rear left, rear right)
// coloured by the signed byte at wheel +215 (see tyre_colour).
struct Tyres { bool on = false; float x = 0, y = 0; float v[4] = {}; };
struct Frame {
    Tach tach;
    Tach tach2;   // split screen: the lower half's tachometer
    Tyres tyres;
    std::vector<Glyph> glyphs;
    std::vector<Box> boxes;
    std::vector<std::pair<uint32_t, uint32_t>> elem_pkts;   // packets (24-bit) the HUD elements wrote
    bool any = false;
    // course map: origin of the map (native px) and its car dots, the player's first
    bool map = false;
    float map_x = 0, map_y = 0;
    std::vector<MapDot> dots;
    // the results' two buttons (Replay / NEXT): labels, the selected one, their boxes (native px)
    bool bar = false;
    std::string bar_opt[2];
    int bar_sel = 0;
    int16_t bar_box[2][4] = {};
};
// The frame being built, the one on screen. In the 2 Player Battle the game
// draws each half of the screen as a frame of its own (0x8002B8A0 with
// player 1 / 2, each ended by 0x8007029C): each half is built apart
// (frames[1] / frames[2]) and the HUD shows the last of both together.
Frame frames[3], shown;
Frame split_last[2];        // the last complete frame of each half
uint64_t split_at[2] = {~0ull, ~0ull};
int cur_frame = 0;          // 0 full screen, 1 / 2 split screen player 1 / 2
int hud_yoff = 0;           // native px the half being drawn is moved down
bool split_on = false;      // the split screen was drawn lately
#define building frames[cur_frame]
uint8_t role = R_NONE;
uint8_t font_size = 1;
// packet ranges (24-bit) of the glyph sprites printed by the running element
std::vector<std::pair<uint32_t, uint32_t>> glyph_pkts;
constexpr uint32_t PKT_PTR = 0x800BFE7C;   // GPU packet bump pointer
constexpr uint32_t HUD_OT = 0x800B6398;    // ordering-table entry of the race HUD (pointer)
constexpr uint32_t MENU_OT = 0x800B6338;   // ordering-table entry of the pause menu (pointer)

bool ram_ptr(uint32_t a) { return a >= 0x80000000u && a < 0x80200000u; }

bool descends(char ch) { return ch == 'g' || ch == 'j' || ch == 'p' || ch == 'q' || ch == 'y'; }
// marks whose sprite is shorter than the line (quotes sit high, the full stop
// low): they join the line around them and do not set its baseline
bool short_mark(char ch) { return ch == '\'' || ch == '"' || ch == '.' || ch == ',' || ch == '-' || ch == '`'; }

// main RAM or the runtime's extended RAM (strings the enhancements add,
// such as the pause menu's "Restart", live there)
bool str_ptr(uint32_t a) { return ram_ptr(a) || (a >= 0x80800000u && a < 0x81000000u); }

std::string read_str(uint32_t a, int max = 40) {
    std::string s;
    if (!str_ptr(a)) return s;
    for (int i = 0; i < max; i++) {
        uint8_t ch = (uint8_t)mem_r8(a + i);
        if (!ch) break;
        s += (char)ch;
    }
    return s;
}

// Glyph sprites written between two packet pointers, matched in order to
// the printed characters that have ink (spaces print nothing).
void record(const std::string& text, uint32_t p0, uint32_t p1) {
    if (p1 <= p0 || p1 - p0 > 0x10000) return;
    size_t ci = 0;
    for (uint32_t p = p0, len; p < p1; p += len) {
        uint32_t words = mem_r32(p) >> 24;
        len = 4 * (words + 1);
        if ((words != 4 || (mem_r8(p + 7) & 0xFC) != 0x64)) continue;   // draw mode etc.: not a glyph
        glyph_pkts.push_back({p & 0xFFFFFF, (p + 20) & 0xFFFFFF});
        while (ci < text.size() && text[ci] == ' ') ci++;
        if (ci >= text.size()) break;
        int16_t x = (int16_t)mem_r16(p + 8), y = (int16_t)mem_r16(p + 10);
        int w = mem_r16(p + 16), h = mem_r16(p + 18);
        y = (int16_t)(y + hud_yoff);
        building.glyphs.push_back({text[ci], role, font_size, x, y, (int16_t)(x + w), (int16_t)(y + h), mem_r32(p + 4) & 0xFFFFFF});
        ci++;
    }
}

// Unlink the packets for which drop() holds from the ordering-table entry
// ot (everything linked in front of its old head old_head).
template <class F> void unlink(uint32_t ot, uint32_t old_head, F drop) {
    uint32_t node = ot;
    for (int guard = 0; guard < 20000; guard++) {
        uint32_t w = mem_r32(node), next = w & 0xFFFFFF;
        if (next == old_head || next == 0xFFFFFF) break;
        uint32_t na = 0x80000000u | next;
        if (drop(next)) mem_w32(node, (w & 0xFF000000u) | (mem_r32(na) & 0xFFFFFF));
        else node = na;
    }
}

// Run a HUD element with its text captured, then unlink its glyph sprites
// from its ordering-table chain (everything it linked in front of the old
// head of the entry). Its other primitives are drawn as usual.
// Widescreen with hud=2: the HUD elements of each half are moved out by the
// width the 16:9 picture adds on that side, in the game's own 320x240
// coordinates, so every primitive (boxes, dial, text) moves together. The
// renderer squeezes the race HUD about the screen centre (render_d3d11.cpp),
// so native x -53 lands at the left edge of the 16:9 picture.
int edge_shift(int x) {
    if (!g_gt_hud_edges || !pgxp_ws_active()) return 0;
    double ws = pgxp_ws_scale();
    if (ws >= 1.0 || ws <= 0.1) return 0;
    int d = (int)std::lround(160.0 / ws - 160.0);
    return x < 160 ? -d : d;
}

// The tachometer's own geometry (0x8002C530 builds it, 0x8002BFF0 draws it):
// tick i of n at angle 1399 + 2298 * i / (n - 1) (4096 per turn, y down)
// about (x + 36, y + 36); the band runs from radius 32 to 39 (black, red from
// tick `red` on), major ticks (every 4th, white) span the band, the others
// (grey) start at radius 34.75 (odd) / 33.4 (even); numeral i / 4 sits at
// radius 26. The needle (0x8002C2E0) is the quad (37.6, +-0.56) (-9.75,
// +-1.5) turned to 1399 + 2298 * rpm / full. The game rounds all of this to
// whole pixels; the HD HUD draws it exactly instead.

bool tach_dial_prim(uint32_t p) {
    uint32_t words = mem_r32(p) >> 24;
    uint8_t cmd = (uint8_t)mem_r8(p + 7);
    return (words == 2 && (cmd & 0xFE) == 0x40) ||   // ticks
           (words == 5 && cmd == 0x28) ||             // band (the gear box is 0x29)
           (words == 8 && (cmd & 0xFE) == 0x38);      // needle
}

// Run a HUD element with its text captured, then unlink its glyph sprites
// from its ordering-table chain (everything it linked in front of the old
// head of the entry). Its other primitives are drawn as usual.
// Centred elements (start messages, countdown, the lap and split time
// pop-ups, the pause menu) stay put; the pop-ups take no (ot, x, y): they
// print into the HUD's ordering-table entry (HUD_OT) at fixed places. The
// pause menu (0x8002D198, no arguments) draws its box from the rectangle at
// 0x800B39D4 and its items, centred in it, into MENU_OT; the selected item
// blinks red.
bool centred(Role r) { return r == R_TITLE || r == R_COUNT || r == R_LAPPOP || r == R_SPLIT || r == R_PAUSE || r == R_MSG || r == R_REPLAY || r == R_RESLIST || r == R_RESBOX || r == R_BIG; }

void element(CPU* c, RecompFunc orig, Role r) {
    uint32_t pkt0 = mem_r32(PKT_PTR);
    bool popup = r == R_LAPPOP || r == R_SPLIT || r == R_REPLAY;
    if (g_capture_clean) {
        uint32_t ot = popup ? mem_r32(HUD_OT) : r == R_PAUSE ? mem_r32(MENU_OT) : c->r[4];
        uint32_t head = ram_ptr(ot) ? mem_r32(ot) : 0;
        orig(c);
        if (ram_ptr(ot)) mem_w32(ot, head);
        return;
    }
    int shift = centred(r) ? 0 : edge_shift((int)c->r[5]);
    c->r[5] += (uint32_t)shift;
    // The position box is a fixed rectangle {x0, y0, x1, y1} (a3, drawn by
    // 0x8006F4D0): moved with its element for the call.
    uint32_t box = r == R_POS && shift && ram_ptr(c->r[7]) ? c->r[7] : 0;
    int16_t bx0 = 0, bx1 = 0;
    if (box) {
        bx0 = (int16_t)mem_r16(box);
        bx1 = (int16_t)mem_r16(box + 4);
        mem_w16(box, (uint16_t)(bx0 + shift));
        mem_w16(box + 4, (uint16_t)(bx1 + shift));
    }
    auto run = [&] {
        orig(c);
        if (box) { mem_w16(box, (uint16_t)bx0); mem_w16(box + 4, (uint16_t)bx1); }
    };
    if (g_gt_hud_on && role != R_NONE) {
        // called from inside another element (the countdown runs within the
        // start messages): its glyphs get its own role, and the outer
        // element unlinks them with its own
        uint8_t outer = role;
        role = r;
        run();
        role = outer;
        return;
    }
    uint32_t ot = popup ? mem_r32(HUD_OT) : r == R_PAUSE ? mem_r32(MENU_OT) : c->r[4], car = c->r[7];
    if (!g_gt_hud_on || !ram_ptr(ot)) {
        run();
        building.elem_pkts.push_back({pkt0 & 0xFFFFFF, mem_r32(PKT_PTR) & 0xFFFFFF});
        return;
    }
    int ex = (int)c->r[5], ey = (int)c->r[6];
    uint32_t old_head = mem_r32(ot) & 0xFFFFFF;
    role = r;
    glyph_pkts.clear();
    run();
    role = R_NONE;
    building.any = true;
    uint32_t pkt1 = mem_r32(PKT_PTR);
    building.elem_pkts.push_back({pkt0 & 0xFFFFFF, pkt1 & 0xFFFFFF});
    bool dial = false;
    if (r == R_TACH && ram_ptr(car)) {
        uint32_t d = car + 2344;
        Tach& t = building.tach;
        t.n = (int16_t)mem_r16(d + 6);
        t.red = (int16_t)mem_r16(d + 8);
        t.full = (float)(int16_t)mem_r16(car + 2348);
        t.rpm = (float)(int16_t)mem_r16(car + 78);
        t.x = (float)ex;
        t.y = (float)(ey + hud_yoff);
        t.on = dial = t.n >= 2 && t.n <= 64 && t.full > 0;
    }
    // Results boxes (0x8006F4D0: 24-byte flat quads): drawn in HD with the
    // text, so in the interior view they sit in front of the cockpit too.
    std::vector<uint32_t> boxes;
    static const bool blog = dev_env("GT_TEXTLOG") != nullptr;
    if (r == R_RESBOX && pkt1 > pkt0 && pkt1 - pkt0 <= 0x4000) {
        for (uint32_t p = pkt0, len; p < pkt1; p += len) {
            uint32_t words = mem_r32(p) >> 24;
            len = 4 * (words + 1);
            uint8_t cmd = (uint8_t)mem_r8(p + 7);
            if (words != 5 || (cmd & 0xFC) != 0x28) continue;
            int16_t x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
            for (int v = 0; v < 4; v++) {
                int16_t x = (int16_t)mem_r16(p + 8 + 4 * v), y = (int16_t)mem_r16(p + 10 + 4 * v);
                x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
            if (blog) rt_log(0, "box: %d,%d-%d,%d cmd=%02x rgb=%06x", x0, y0, x1, y1, cmd, mem_r32(p + 4) & 0xFFFFFF);
            building.boxes.push_back({x0, (int16_t)(y0 + hud_yoff), x1, (int16_t)(y1 + hud_yoff), mem_r32(p + 4) & 0xFFFFFF, (cmd & 2) != 0});
            boxes.push_back(p & 0xFFFFFF);
        }
    }
    if (glyph_pkts.empty() && !dial && boxes.empty()) return;
    unlink(ot, old_head, [&](uint32_t a) {
        for (const auto& g : glyph_pkts) if (a >= g.first && a < g.second) return true;
        if (std::find(boxes.begin(), boxes.end(), a) != boxes.end()) return true;
        uint32_t full = 0x80000000u | a;
        return dial && full >= pkt0 && full < pkt1 && tach_dial_prim(full);
    });
    glyph_pkts.clear();
}

// ---- course map -------------------------------------------------------------------
//
// The map element 0x800301BC (ot, x, y) draws a 96x80 sprite of the course
// (a pre-drawn 4 bpp image in VRAM) at (x - 16, y + 16) and every car as a
// 2x2 quad (player red, others green) in a 4x4 black one, centred on
//   (x - 16 + 48 + (X >> 16) * 163 / 4096,  y + 48 - (Z >> 16) * 163 / 4096)
// with X/Z the car's world position (car +2228 / +2236, 32-bit). Nothing is
// drawn when the byte at 0x800CB78C is set.
//
// The course geometry gives the same line exactly: every track section
// (course table, see hooks.cpp) has prev/next section pointers at +4/+8 and
// its start point at +24 (X) / +32 (Z), so following next from section 0
// walks the lap. With the HD HUD the sprite and dots are unlinked and the
// renderer strokes that path (and the dots) at output resolution.
constexpr uint32_t COURSE_TABLE = 0x800BC1D8;
constexpr float MAP_K = 163.0f / 4096.0f / 65536.0f;   // map px per world unit

struct CoursePath {
    uint32_t key[3] = {0, 0, 0};    // course table, its first section, that section's start X
    std::vector<float> pts;         // map px relative to the dot origin (closed loop when `closed`)
    bool closed = false;
} path;

bool course_path() {
    uint32_t tab = mem_r32(COURSE_TABLE);
    if (!ram_ptr(tab)) return false;
    int n = (int)(mem_r32(tab + 4) & 0xFFFF);
    if (n < 3 || n > 1024) return false;
    uint32_t s0 = mem_r32(tab + 12);
    if (!ram_ptr(s0)) return false;
    uint32_t key[3] = {tab, s0, mem_r32(s0 + 24)};
    if (std::equal(key, key + 3, path.key)) return !path.pts.empty();
    std::copy(key, key + 3, path.key);
    path.pts.clear();
    path.closed = false;
    std::vector<float> ctl;   // section start points, map px
    uint32_t s = s0;
    for (int k = 0; k < n; k++) {
        ctl.push_back((float)(int32_t)mem_r32(s + 24) * MAP_K);
        ctl.push_back(-(float)(int32_t)mem_r32(s + 32) * MAP_K);
        s = mem_r32(s + 8);
        if (s == s0) { path.closed = true; break; }
        if (!ram_ptr(s)) break;
    }
    size_t m = ctl.size() / 2;
    if (m < 3) return false;
    // Catmull-Rom through the section starts, ~2 points per map pixel
    auto C = [&](long i, int d) {
        long j = path.closed ? ((i % (long)m) + (long)m) % (long)m : std::clamp(i, 0L, (long)m - 1);
        return ctl[2 * (size_t)j + d];
    };
    long segs = path.closed ? (long)m : (long)m - 1;
    for (long i = 0; i < segs; i++) {
        float len = std::hypot(C(i + 1, 0) - C(i, 0), C(i + 1, 1) - C(i, 1));
        int sub = std::clamp((int)std::ceil(len * 2.0f), 1, 16);
        for (int k = 0; k < sub; k++) {
            float t = (float)k / sub, t2 = t * t, t3 = t2 * t;
            for (int d = 0; d < 2; d++) {
                float p0 = C(i - 1, d), p1 = C(i, d), p2 = C(i + 1, d), p3 = C(i + 2, d);
                path.pts.push_back(0.5f * (2 * p1 + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 +
                                           (-p0 + 3 * p1 - 3 * p2 + p3) * t3));
            }
        }
    }
    if (!path.closed) { path.pts.push_back(C((long)m - 1, 0)); path.pts.push_back(C((long)m - 1, 1)); }
    return true;
}

}  // namespace

void gt_hud_reset() {
    for (Frame& f : frames) f = Frame{};
    for (Frame& f : split_last) f = Frame{};
    split_at[0] = split_at[1] = ~0ull;
    split_on = false;
    shown = Frame{};
    role = R_NONE;
    glyph_pkts.clear();
    path = CoursePath{};
}

bool gt_hud_screen_packet(uint32_t pkt) {
    pkt &= 0xFFFFFF;
    // Split screen: each half's list is drawn before the next half starts
    // (0x8002B8A0 then DrawSync), so only the frames being built count; the
    // halves share packet memory, and a range of the half drawn before made
    // the renderer squeeze the other half's car packets as HUD (the other
    // player's wheels and shadow jumped sideways every other frame).
    const Frame* none = nullptr;
    for (const Frame* f : std::initializer_list<const Frame*>{split_on ? none : &shown, &frames[0], &frames[1], &frames[2]})
        if (f)
            for (const auto& r : f->elem_pkts)
                if (pkt >= r.first && pkt < r.second) return true;
    return false;
}

// Licence test target times (gold, silver, bronze; ms), as the award check at
// 0x80029F08 takes them when the test ends: race mode 0x800CB825 == 4, the test
// (class 0x800CB828, test 0x800CB829) has bronze at +4 of its 24-byte entry in
// the table *(0x8008FB1C + 4 * class); silver and gold are +40 / +12 of its
// 224-byte record block (the "G.T.GOLD" / "G.T.SILVER" entries) at 0x800C77DC + 1792 * class + 224 * test (0: the next
// lower award's time). All zero when not in a licence test.
//
// The enhanced handling makes the cars a little slower than the targets were
// set for, so every target is LIC_SLACK ms more lenient: the award check runs
// with the bronze time and the built-in "G.T." records raised by it (and put
// back straight after, so nothing saved changes), and the HUD shows the same.
// A record of the player's own in those slots is left as it is.
namespace {
constexpr uint32_t LIC_SLACK = 300;
uint32_t lic_targets[3];

// the addresses of this test's bronze, silver and gold times (0: none)
bool licence_slots(uint32_t& bronze, uint32_t& silver, uint32_t& gold) {
    if (mem_r8(0x800CB825u) != 4) return false;
    uint32_t cls = mem_r8(0x800CB828u), test = mem_r8(0x800CB829u);
    if (cls > 2 || test > 7) return false;
    uint32_t tab = mem_r32(0x8008FB1Cu + 4 * cls);
    if (!ram_ptr(tab)) return false;
    uint32_t rec = 0x800C77DCu + 1792 * cls + 224 * test;
    bronze = tab + 24 * test + 4;
    silver = read_str(rec + 28, 12).rfind("G.T.", 0) == 0 ? rec + 40 : 0;
    gold = read_str(rec, 12).rfind("G.T.", 0) == 0 ? rec + 12 : 0;
    return true;
}

// sign +1: loosen the targets for the award check; -1: put them back
void licence_slack(int sign) {
    uint32_t b, s, g;
    if (!licence_slots(b, s, g)) return;
    for (uint32_t a : {b, s, g})
        if (a && mem_r32(a)) mem_w32(a, mem_r32(a) + (uint32_t)(sign * (int)LIC_SLACK));
}

void licence_targets(uint32_t out[3]) {
    out[0] = out[1] = out[2] = 0;
    uint32_t b, s, g;
    if (!licence_slots(b, s, g)) return;
    uint32_t cls = mem_r8(0x800CB828u), test = mem_r8(0x800CB829u);
    uint32_t rec = 0x800C77DCu + 1792 * cls + 224 * test;
    auto slack = [](uint32_t a) { return a && mem_r32(a) ? LIC_SLACK : 0u; };
    uint32_t bronze = mem_r32(b) + slack(b), silver = mem_r32(rec + 40) + slack(s), gold = mem_r32(rec + 12) + slack(g);
    if (!silver) silver = bronze;
    if (!gold) gold = silver;
    if (!bronze || bronze > 3600000u || gold > bronze || silver > bronze) return;   // not a plausible set
    out[0] = gold;
    out[1] = silver;
    out[2] = bronze;
    static const bool log = dev_env("GT_TEXTLOG") != nullptr;
    static uint32_t logged = ~0u;
    if (log && logged != (cls << 8 | test)) {
        logged = cls << 8 | test;
        rt_log(0, "licence %u-%u targets: gold %u silver %u bronze %u", cls, test + 1, gold, silver, bronze);
    }
}
}  // namespace

uint64_t g_hud_vblank = 0;      // the last committed frame's vblank
uint64_t g_results_from = ~0ull; // the race results came up (HD results panel animation)
uint64_t g_results_last = 0;
uint64_t g_bar_from = ~0ull, g_bar_last = 0;   // the results' Replay / NEXT buttons came up

void gt_hud_commit(uint64_t now) {
    g_hud_vblank = now;
    bool res = false;
    for (const Glyph& gl : building.glyphs) res |= gl.role == R_RESLIST;
    if (res) {
        if (g_results_from == ~0ull || now - g_results_last > 20) g_results_from = now;
        g_results_last = now;
    }
    if (building.bar) {
        if (g_bar_from == ~0ull || now - g_bar_last > 20) g_bar_from = now;
        g_bar_last = now;
    }
    // a split-screen half ended: kept as that half's latest; the screen
    // shows both halves' latest (a half not drawn lately is left out)
    bool split = false;
    for (int h = 0; h < 2; h++) {
        Frame& f = frames[1 + h];
        if (f.any || !f.elem_pkts.empty()) {
            split_last[h] = std::move(f);
            split_at[h] = now;
        }
        f = Frame{};
        split |= split_at[h] != ~0ull && now - split_at[h] <= 8;
    }
    split_on = split;
    if (!split) {
        shown = std::move(frames[0]);
    } else {
        // the top half (player 2) first, then the lower half (player 1)
        Frame m = std::move(frames[0]);
        for (int h : {1, 0}) {
            if (split_at[h] == ~0ull || now - split_at[h] > 8) continue;
            const Frame& f = split_last[h];
            m.any |= f.any;
            m.glyphs.insert(m.glyphs.end(), f.glyphs.begin(), f.glyphs.end());
            m.boxes.insert(m.boxes.end(), f.boxes.begin(), f.boxes.end());
            // the packet ranges only of the half just ended: the other half's are
            // from the frame before, and that memory now holds this frame's car
            // and track packets (a stale range made the renderer squeeze them as
            // HUD: the other player's wheels and shadow jumped sideways)
            if (split_at[h] == now) m.elem_pkts.insert(m.elem_pkts.end(), f.elem_pkts.begin(), f.elem_pkts.end());
            if (f.tach.on) (m.tach.on ? m.tach2 : m.tach) = f.tach;
            if (f.tyres.on && !m.tyres.on) m.tyres = f.tyres;
            if (f.map && !m.map) { m.map = true; m.map_x = f.map_x; m.map_y = f.map_y; m.dots = f.dots; }
            if (f.bar && !m.bar) {
                m.bar = true;
                m.bar_opt[0] = f.bar_opt[0]; m.bar_opt[1] = f.bar_opt[1];
                m.bar_sel = f.bar_sel;
                std::copy(&f.bar_box[0][0], &f.bar_box[0][0] + 8, &m.bar_box[0][0]);
            }
        }
        shown = std::move(m);
    }
    frames[0] = Frame{};
    licence_targets(lic_targets);
}

// 0x8002B8A0 (player) draws one view of the race: 0 the whole screen, 1 / 2
// the 2 Player Battle's lower / upper half. Each half is drawn with the
// game's own 320x240 coordinates and moved into place by its drawing offset
// (set after the HUD, 0x8006F478: player 1 at y + 120), so its HUD is
// recorded 120 px lower for player 1.
void gt_hud_viewport(int player) {
    cur_frame = player == 1 || player == 2 ? player : 0;
    hud_yoff = player == 1 ? 120 : 0;
}

// ---- text capture -------------------------------------------------------------

void gt_brief_text(uint32_t ra, int x, int y, const std::string& s);   // gt_screens.cpp: the licence test briefing + results
bool gt_card_drawing();                                                 // gt_screens.cpp: the memory card dialog
void gt_card_string(uint32_t ra, int x, int y, const std::string& s);
void gt_prerace_text(uint32_t ra, int x, int y, const std::string& s);  // gt_prerace.cpp: the menus before a race

extern "C" void hook_font_size(CPU* c, RecompFunc orig) {
    font_size = (uint8_t)(c->r[4] & 3);
    orig(c);
}

extern "C" void hook_text_cursor(CPU* c, RecompFunc orig) { orig(c); }

extern "C" void hook_text_putc(CPU* c, RecompFunc orig) {
    static const bool tlog = dev_env("GT_TEXTLOG") != nullptr;
    if (tlog) rt_log(0, "putc: ra=%08x role=%d ch=%02x '%c'", c->r[31], role, c->r[4] & 0xFF, (char)(c->r[4] & 0x7F));
    if (!role) { orig(c); return; }
    uint32_t p0 = mem_r32(PKT_PTR);
    char ch = (char)(c->r[4] & 0xFF);
    orig(c);
    record(std::string(1, ch), p0, mem_r32(PKT_PTR));
}

extern "C" void hook_text_string(CPU* c, RecompFunc orig) {
    static const bool tlog = dev_env("GT_TEXTLOG") != nullptr;
    if (tlog && !role) {
        static std::string last;
        std::string t = read_str(mem_r32(c->r[29] + 16));
        char b[160];
        uint32_t ra = c->r[31] == 0x8006CA20u ? mem_r32(c->r[29] + 24) : c->r[31];
        snprintf(b, sizeof b, "text: ra=%08x x=%d y=%d '%s'", ra, (int)c->r[6], (int)c->r[7], t.c_str());
        if (last != b) rt_log(0, "%s", b);
        last = b;
    }
    {   // the licence test briefing's strings (gt_screens.cpp redraws it)
        uint32_t ra = c->r[31] == 0x8006CA20u ? mem_r32(c->r[29] + 24) : c->r[31];
        if (ra == 0x80029560u || ra == 0x800295C8u || ra == 0x800291A4u || ra == 0x800292C0u || ra == 0x800296C4u ||
            ra == 0x8002A198u || ra == 0x8002A1E4u || ra == 0x8002A21Cu) {
            gt_brief_text(ra, (int)c->r[6], (int)c->r[7], read_str(mem_r32(c->r[29] + 16)));
        }
        if (gt_card_drawing()) gt_card_string(ra, (int)c->r[6], (int)c->r[7], read_str(mem_r32(c->r[29] + 16)));
        else gt_prerace_text(ra, (int)c->r[6], (int)c->r[7], read_str(mem_r32(c->r[29] + 16)));
    }
    if (!role) { orig(c); return; }
    std::string s = read_str(mem_r32(c->r[29] + 16));
    uint32_t p0 = mem_r32(PKT_PTR);
    orig(c);
    record(s, p0, mem_r32(PKT_PTR));
}

// ---- HUD elements -------------------------------------------------------------

// Licence tests (race mode 0x800CB825 == 4) are one lap, so the total time
// (0x8002D8C0 at y 16) only repeats the lap time: it is hidden, the lap time
// (0x8002D9F8, y 38) moves up to its place and the player's record for the
// test (the best of its 8 records, 28-byte entries {name 12, ms u32} in the block
// at 0x800C77DC + 1792 * class + 224 * test, leaving out the built-in
// "G.T.GOLD" / "G.T.SILVER"; dashes when none) is printed under it with the
// lap time's own calls, so it looks the same with or without the HD HUD.
namespace {
bool in_licence() { return mem_r8(0x800CB825u) == 4; }

uint32_t licence_record() {
    uint32_t cls = mem_r8(0x800CB828u), test = mem_r8(0x800CB829u);
    if (cls > 2 || test > 7) return 0;
    uint32_t rec = 0x800C77DCu + 1792 * cls + 224 * test, best = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t ms = mem_r32(rec + 28 * i + 12);
        if (read_str(rec + 28 * i, 12).rfind("G.T.", 0) == 0) continue;   // the built-in award times
        if (ms && ms < 3600000u && (!best || ms < best)) best = ms;
    }
    return best;
}

RecompFunc lap_orig;
uint32_t lap_record;

void laptime_and_record(CPU* c) {
    uint32_t ot = c->r[4], x = c->r[5], y = c->r[6];
    lap_orig(c);
    uint32_t saved[32];
    std::copy(c->r, c->r + 32, saved);
    uint32_t sp = c->r[29] - 64;
    c->r[29] = sp;
    const char label[] = "Record";
    for (uint32_t i = 0; i < sizeof label; i++) mem_w8(sp + 16 + i, (uint8_t)label[i]);
    auto call = [&](uint32_t fn) { c->r[31] = 0x8002DADCu; rt_call(c, fn); c->r[29] = sp; };
    c->r[4] = 1;                       // font 1
    call(0x8006C770u);
    c->r[4] = 16512;                   // the lap time's colour
    call(0x8006C854u);
    c->r[4] = ot; c->r[5] = x; c->r[6] = y + 22; c->r[7] = sp + 16;
    call(0x8006C9F0u);
    if (lap_record) {
        c->r[4] = sp + 32; c->r[5] = lap_record;
        call(0x8006CA30u);             // "m:ss:mmm"
    } else {
        const char none[] = " -:--:---";   // the time's layout (it starts with a space)   // no time of the player's yet
        for (uint32_t i = 0; i < sizeof none; i++) mem_w8(sp + 32 + i, (uint8_t)none[i]);
    }
    c->r[4] = ot; c->r[5] = x; c->r[6] = y + 32; c->r[7] = sp + 32;
    call(0x8006C700u);
    std::copy(saved, saved + 32, c->r);
}
}  // namespace

// 0x80029F08 (): the licence award check as the test ends (time 0x800BF55C
// against the targets; it only reads them)
extern "C" void hook_lic_award(CPU* c, RecompFunc orig) {
    licence_slack(+1);
    static const bool log = dev_env("GT_TEXTLOG") != nullptr;
    uint32_t b, s, g;
    if (log && licence_slots(b, s, g))
        rt_log(0, "licence award check: time %u bronze %u silver %u gold %u", mem_r32(0x800BF55Cu), mem_r32(b),
               s ? mem_r32(s) : 0, g ? mem_r32(g) : 0);
    orig(c);
    licence_slack(-1);
    if (log) rt_log(0, "licence award: pass %d award %d", (int8_t)mem_r8(0x8008F8D7u), mem_r8(0x8008F8D8u));
}

// (Preservation+ runs these HUD hooks for 16:9 only: the licence HUD stays the game's own.)
extern "C" void hook_hud_total(CPU* c, RecompFunc orig) {
    if (in_licence() && !g_capture_clean && !g_cfg.preservation_plus) {
        uint32_t ot = c->r[4], head = ram_ptr(ot) ? mem_r32(ot) : 0;
        orig(c);
        if (ram_ptr(ot)) mem_w32(ot, head);   // drawn into nothing
        return;
    }
    element(c, orig, R_TOTAL);
}
extern "C" void hook_hud_laptime(CPU* c, RecompFunc orig) {
    if (!in_licence() || g_cfg.preservation_plus) { element(c, orig, R_LAPTIME); return; }
    c->r[6] -= 22;   // the total time's place
    lap_orig = orig;
    lap_record = licence_record();
    element(c, laptime_and_record, R_LAPTIME);
}
extern "C" void hook_hud_record(CPU* c, RecompFunc orig) { element(c, orig, R_RECORD); }
extern "C" void hook_hud_fastest(CPU* c, RecompFunc orig) { element(c, orig, R_FASTEST); }
extern "C" void hook_hud_lap(CPU* c, RecompFunc orig) { element(c, orig, R_LAP); }
extern "C" void hook_hud_position(CPU* c, RecompFunc orig) { element(c, orig, R_POS); }
extern "C" void hook_draw_tach(CPU* c, RecompFunc orig) {
    uint32_t ot = c->r[4], car = c->r[7];
    uint16_t speed = 0;
    uint8_t flag = 0;
    bool metric = false;
    units_tach_begin(car, speed, flag, metric);   // km/h: the speed and its label for the call
    element(c, orig, R_TACH);
    units_tach_end(car, speed, flag, metric);
    // debug: the endurance races' tyre graphic in any race, where the game puts it
    // (GT_TYREHUD=2: and a sweep of wear values, as the wear byte stays 0 outside them)
    static const char* force = dev_env("GT_TYREHUD");
    if (force && ram_ptr(ot)) {
        if (force[0] == '2') {
            static int k = 0;
            k++;
            for (int w = 0; w < 4; w++) mem_w8(0x800B6880u + 215 + 68 * w, (uint8_t)(int8_t)(((k / 2 + 64 * w) % 256) - 128));
        }
        uint32_t saved[32];
        std::copy(c->r, c->r + 32, saved);
        c->r[4] = ot; c->r[5] = 216; c->r[6] = 192; c->r[7] = 0x800B6880u;
        c->r[31] = 0x80023434u;
        rt_call(c, 0x8002C95Cu);
        std::copy(saved, saved + 32, c->r);
    }
}
extern "C" void hook_hud_title(CPU* c, RecompFunc orig) { element(c, orig, R_TITLE); }
extern "C" void hook_hud_count(CPU* c, RecompFunc orig) { element(c, orig, R_COUNT); }
extern "C" void hook_hud_lap_popup(CPU* c, RecompFunc orig) { element(c, orig, R_LAPPOP); }
extern "C" void hook_hud_split(CPU* c, RecompFunc orig) { element(c, orig, R_SPLIT); }
// Race results (finish / replay end): 0x800214C8 (ot, y, count) the order
// (position, car, gap; font 2, the player tinted cyan), 0x80030898 (ot, ?, y)
// the title with its black bars, 0x80030AAC (ot) the bottom bar, 0x800300E4
// (ot, y, tint, message) a large centred word ("Results", "Finish").
extern "C" void hook_hud_results(CPU* c, RecompFunc orig) { element(c, orig, R_RESLIST); }
extern "C" void hook_hud_result_bars(CPU* c, RecompFunc orig) { element(c, orig, R_RESBOX); }
extern "C" void hook_hud_big_word(CPU* c, RecompFunc orig) { element(c, orig, R_BIG); }
// 0x80030A04 (ot, left, right): the two buttons under the results ("Replay", "NEXT"),
// each a box from 0x8003093C (rects {x0, y0, x1, y1} at 0x80091328 / 0x80091330, text
// font 1 centred in it); the selected one (s16 0x80091324: 0 left) blinks by the timer
// at 0x80091326. All of it is linked into a0: dropped, and drawn in HD with the results.
extern "C" void hook_hud_result_choice(CPU* c, RecompFunc orig) {
    uint32_t ot = c->r[4];
    if (!ram_ptr(ot) || (!g_gt_hud_on && !g_capture_clean)) { orig(c); return; }
    Frame& f = building;
    f.bar_opt[0] = read_str(c->r[5], 16);
    f.bar_opt[1] = read_str(c->r[6], 16);
    f.bar_sel = (int16_t)mem_r16(0x80091324u) != 0 ? 1 : 0;
    for (int i = 0; i < 2; i++)
        for (int k = 0; k < 4; k++) f.bar_box[i][k] = (int16_t)mem_r16(0x80091328u + 8u * (uint32_t)i + 2u * (uint32_t)k);
    uint32_t head = mem_r32(ot);
    orig(c);
    mem_w32(ot, head);   // everything it linked sits in front of the old head
    if (g_capture_clean) return;
    f.bar = true;
    f.any = true;
}
// 0x8002FA68 (ot, y, car): centred race message from car +2004 (WRONG WAY etc.), font 2, tinted
// 0x80030470 () replay title: course name (font 3, white) and "Replay" into the HUD's entry
extern "C" void hook_hud_replay_title(CPU* c, RecompFunc orig) { element(c, orig, R_REPLAY); }
extern "C" void hook_hud_message(CPU* c, RecompFunc orig) { element(c, orig, R_MSG); }
void pause_draw_names(bool on);   // gt_restart.cpp
extern "C" void hook_pause_menu(CPU* c, RecompFunc orig) {
    if (g_cfg.preservation_plus) { element(c, orig, R_PAUSE); return; }   // no Restart item there
    pause_draw_names(true);
    element(c, orig, R_PAUSE);
    pause_draw_names(false);
}

extern "C" void hook_hud_map(CPU* c, RecompFunc orig) {
    if (g_capture_clean && ram_ptr(c->r[4])) {
        uint32_t head = mem_r32(c->r[4]);
        orig(c);
        mem_w32(c->r[4], head);
        return;
    }
    c->r[5] += (uint32_t)edge_shift((int)c->r[5]);
    uint32_t pkt0 = mem_r32(PKT_PTR), ot = c->r[4];
    float ox = (float)(int32_t)(c->r[5] - 16) + 48.0f, oy = (float)(int32_t)c->r[6] + 48.0f;
    if (!g_gt_hud_on || !ram_ptr(ot) || !course_path()) {
        // a course with no map art of its own (arcade_courses.cpp): its sprite is whatever is in
        // VRAM, so only the dots are kept
        uint32_t head = ram_ptr(ot) ? mem_r32(ot) & 0xFFFFFF : 0;
        orig(c);
        uint32_t pkt1 = mem_r32(PKT_PTR);
        building.elem_pkts.push_back({pkt0 & 0xFFFFFF, pkt1 & 0xFFFFFF});
        if (arcade_course_without_map() && ram_ptr(ot) && pkt1 > pkt0 && pkt1 - pkt0 <= 0x4000) {
            std::vector<uint32_t> drop;
            for (uint32_t p = pkt0, len; p < pkt1; p += len) {
                uint32_t words = mem_r32(p) >> 24;
                len = 4 * (words + 1);
                if (words == 4 && ((uint8_t)mem_r8(p + 7) & 0xFC) == 0x64) drop.push_back(p & 0xFFFFFF);
            }
            unlink(ot, head, [&](uint32_t a) { return std::find(drop.begin(), drop.end(), a) != drop.end(); });
        }
        return;
    }
    uint32_t old_head = mem_r32(ot) & 0xFFFFFF;
    orig(c);
    uint32_t pkt1 = mem_r32(PKT_PTR);
    building.elem_pkts.push_back({pkt0 & 0xFFFFFF, pkt1 & 0xFFFFFF});
    if (pkt1 == pkt0 || pkt1 < pkt0 || pkt1 - pkt0 > 0x4000) return;   // map hidden
    // the course sprite (20-byte 0x64-0x67) and the dot quads (24-byte 0x28-0x2B)
    std::vector<uint32_t> drop;
    bool sprite = false;
    for (uint32_t p = pkt0, len; p < pkt1; p += len) {
        uint32_t words = mem_r32(p) >> 24;
        len = 4 * (words + 1);
        uint8_t cmd = (uint8_t)mem_r8(p + 7);
        if (words == 4 && (cmd & 0xFC) == 0x64) { sprite = true; drop.push_back(p & 0xFFFFFF); continue; }
        if (words != 5 || (cmd & 0xFC) != 0x28) continue;
        drop.push_back(p & 0xFFFFFF);
        uint32_t rgb = mem_r32(p + 4) & 0xFFFFFF;
        if (!rgb) continue;   // the black outline
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (int v = 0; v < 4; v++) {
            float x = (float)(int16_t)mem_r16(p + 8 + 4 * v), y = (float)(int16_t)mem_r16(p + 10 + 4 * v);
            x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
        }
        building.dots.push_back({(x0 + x1) * 0.5f, (y0 + y1) * 0.5f + (float)hud_yoff, rgb});
    }
    if (!sprite) { building.dots.clear(); return; }
    unlink(ot, old_head, [&](uint32_t a) { return std::find(drop.begin(), drop.end(), a) != drop.end(); });
    building.map = true;
    building.any = true;
    building.map_x = ox;
    building.map_y = oy + (float)hud_yoff;
}

// ---- tyre graphic (endurance races) ------------------------------------------------
//
// 0x8002C95C (ot, x, y, car) runs for race types 19-21 (0x800CB828, the
// endurance races) at (216, 192): four 2x6 flat boxes, the tyres, at (x + 1 /
// x + 12, y + 2 / y + 17), each coloured from the signed byte at car +215 +
// 68 * wheel by 0x8002C8AC, behind them a 16x26 car sprite from VRAM. It was
// never part of the HD HUD: it stayed a 320x240 picture in the game's ordering
// table (behind the interior view's cockpit), and without the HUD's packet tag
// the renderer's widescreen squeeze took it or not frame to frame, so it
// jumped sideways. With the HD HUD its packets are unlinked and it is redrawn.
extern "C" void hook_hud_tyres(CPU* c, RecompFunc orig) {
    uint32_t ot = c->r[4], car = c->r[7];
    if (g_capture_clean && ram_ptr(ot)) {
        uint32_t head = mem_r32(ot);
        orig(c);
        mem_w32(ot, head);
        return;
    }
    c->r[5] += (uint32_t)edge_shift((int)c->r[5]);
    float x = (float)(int32_t)c->r[5], y = (float)(int32_t)c->r[6];
    uint32_t pkt0 = mem_r32(PKT_PTR);
    uint32_t old_head = ram_ptr(ot) ? mem_r32(ot) & 0xFFFFFF : 0;
    orig(c);
    uint32_t pkt1 = mem_r32(PKT_PTR);
    building.elem_pkts.push_back({pkt0 & 0xFFFFFF, pkt1 & 0xFFFFFF});
    static const bool log = dev_env("GT_TYRELOG") != nullptr;
    static int n = 0;
    if (log && ram_ptr(car) && n++ % 15 == 0)
        rt_log(0, "tyres: %d %d %d %d at %.0f,%.0f", (int8_t)mem_r8(car + 215), (int8_t)mem_r8(car + 283),
               (int8_t)mem_r8(car + 351), (int8_t)mem_r8(car + 419), x, y);
    if (!g_gt_hud_on || !ram_ptr(ot) || !ram_ptr(car) || pkt1 <= pkt0 || pkt1 - pkt0 > 0x1000) return;
    // the car sprite (0x64-0x67) and the tyre boxes (0x28-0x2B); its draw-mode packet stays
    std::vector<uint32_t> drop;
    for (uint32_t p = pkt0, len; p < pkt1; p += len) {
        uint32_t words = mem_r32(p) >> 24;
        len = 4 * (words + 1);
        uint8_t cmd = (uint8_t)mem_r8(p + 7);
        if ((words == 4 && (cmd & 0xFC) == 0x64) || (words == 5 && (cmd & 0xFC) == 0x28)) drop.push_back(p & 0xFFFFFF);
    }
    unlink(ot, old_head, [&](uint32_t a) { return std::find(drop.begin(), drop.end(), a) != drop.end(); });
    Tyres& t = building.tyres;
    t.on = true;
    t.x = x;
    t.y = y + (float)hud_yoff;
    for (int w = 0; w < 4; w++) t.v[w] = (float)(int8_t)mem_r8(car + 215 + 68 * w);
    building.any = true;
}

// ---- HD text (windowed build) ----------------------------------------------------

#ifndef GT_HEADLESS_ONLY
#include "hud_hd.h"

namespace {

uint32_t rgba(int r, int g, int b, int a = 255) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}
// The game's HUD colours: orange (248,120,0) shading to (128,64,0) on the
// lower edge, white tachometer numerals, a one-pixel black outline.
const uint32_t ORANGE_T = rgba(255, 128, 8), ORANGE_B = rgba(210, 98, 0), WHITE = rgba(255, 255, 255),
               WHITE_B = rgba(206, 206, 206), BLACK = rgba(0, 0, 0);


constexpr float TAU = 6.28318531f;
float tach_angle(float units) { return units * TAU / 4096.0f; }

// The tachometer at output resolution (geometry: see Tach). ox/oy: output
// position of native (0, 0); s: output px per native px.
void tach(std::vector<UiItem>& out, const Tach& t, float ox, float oy, float s) {
    float px = ox + (t.x + 36.0f) * s, py = oy + (t.y + 36.0f) * s;
    float feather = std::max(1.0f, 0.35f * s);
    int last = t.n - 1;
    auto ang = [&](float i) { return tach_angle(1399.0f + 2298.0f * i / (float)last); };
    auto at = [&](float a, float r, float& x, float& y) { x = px + std::cos(a) * r * s; y = py + std::sin(a) * r * s; };
    // band: black up to the redline tick, red after it
    auto band = [&](float i0, float i1, uint32_t c) {
        if (i1 <= i0) return;
        UiItem st;
        st.kind = UiItem::STROKE;
        int steps = std::max(2, (int)std::ceil((i1 - i0) * 3));
        for (int k = 0; k <= steps; k++) {
            float x, y;
            at(ang(i0 + (i1 - i0) * k / steps), 35.5f, x, y);
            st.pts.push_back(x);
            st.pts.push_back(y);
        }
        st.r = 7.0f * s - feather;
        st.outline = feather;
        st.c0 = c;
        st.c1 = c & 0x00FFFFFFu;
        out.push_back(std::move(st));
    };
    int red = std::clamp(t.red, 0, last);
    band(0, (float)red, rgba(0, 0, 0));
    band((float)red, (float)last, rgba(128, 0, 0));
    // ticks: major (every 4th) across the band, the others shorter
    for (int i = 0; i <= last; i++) {
        bool major = i % 4 == 0;
        float r0 = major ? 32.25f : (i & 1) ? 35.0f : 33.6f, x0, y0, x1, y1;
        at(ang((float)i), r0, x0, y0);
        at(ang((float)i), 38.75f, x1, y1);
        UiItem ln;
        ln.kind = UiItem::STROKE;
        ln.pts = {x0, y0, x1, y1};
        ln.r = (major ? 1.1f : 0.8f) * s - feather;
        ln.outline = feather;
        ln.c0 = major ? WHITE : rgba(192, 192, 192);
        ln.c1 = ln.c0 & 0x00FFFFFFu;
        out.push_back(std::move(ln));
    }
    // numerals (thousands), white with a black outline like the game's
    for (int i = 0; i <= last; i += 4) {
        float x, y;
        at(ang((float)i), 26.0f, x, y);
        UiItem it;
        it.kind = UiItem::TEXT;
        it.x0 = x;
        it.y0 = y;
        it.r = 5.0f * s;
        it.align = 0;
        it.c0 = WHITE;
        it.c1 = WHITE_B;
        it.outline = 0.85f * s;
        it.oc = BLACK;
        it.text = std::to_string(i / 4);
        out.push_back(std::move(it));
    }
    // needle: light red on one side, dark red on the other, as the game shades
    // it. The game turns it by rpm / full over the whole sweep, but its ticks
    // (250 rpm each) only reach full - 500 there, so it read ~6% low against
    // the numerals; here it points at the tick of its rpm.
    float a = ang(std::clamp(t.rpm / 250.0f, 0.0f, (float)last));
    float c = std::cos(a), sn = std::sin(a);
    auto P = [&](float u, float v, float& x, float& y) { x = px + (u * c - v * sn) * s; y = py + (u * sn + v * c) * s; };
    UiItem nd;
    nd.kind = UiItem::QUAD;
    nd.pts.resize(8);
    P(601 / 16.0f, 9 / 16.0f, nd.pts[0], nd.pts[1]);
    P(-156 / 16.0f, 24 / 16.0f, nd.pts[2], nd.pts[3]);
    P(-156 / 16.0f, -24 / 16.0f, nd.pts[4], nd.pts[5]);
    P(601 / 16.0f, -9 / 16.0f, nd.pts[6], nd.pts[7]);
    nd.c0 = rgba(255, 128, 128);
    nd.c1 = rgba(128, 0, 0);
    nd.outline = feather;
    out.push_back(std::move(nd));
}

// The tyre graphic's colour for a wear byte, as 0x8002C8AC makes it (v x 4):
// black below -64, blue -> green (cold, new) up to 0, green -> yellow up
// to 64, yellow -> red at 127 (worn out).
uint32_t tyre_colour(float v) {
    float q = v * 4.0f;
    if (q < -255.0f) return rgba(0, 0, 0);
    if (q < 0) return rgba(0, (int)(255 + q), (int)-q);
    if (q < 256.0f) return rgba((int)q, 255, 0);
    return rgba(255, std::max(0, (int)(511 - q)), 0);
}

// The endurance races' tyre graphic at output resolution, in the game's
// layout (16x26 native px at t.x, t.y): a black box, the chassis in grey (two
// axles and the spine between them), a 3x7 block for each tyre in its colour.
// Each tyre gets a dark grey rim so a cold one (black) still shows.
void tyre_graphic(std::vector<UiItem>& out, const Tyres& t, float ox, float oy, float s) {
    auto box = [&](float x0, float y0, float x1, float y1, float r, uint32_t c0, uint32_t c1) {
        UiItem it;
        it.kind = UiItem::RRECT;
        it.x0 = ox + (t.x + x0) * s; it.y0 = oy + (t.y + y0) * s;
        it.x1 = ox + (t.x + x1) * s; it.y1 = oy + (t.y + y1) * s;
        it.r = r * s; it.c0 = c0; it.c1 = c1;
        out.push_back(it);
    };
    box(0, 0, 16, 26, 1.6f, rgba(8, 8, 8, 235), rgba(8, 8, 8, 235));
    const uint32_t G0 = rgba(84, 84, 84), G1 = rgba(56, 56, 56);
    box(4.6f, 4.9f, 11.4f, 6.6f, 0.5f, G0, G1);     // front axle
    box(4.6f, 19.9f, 11.4f, 21.6f, 0.5f, G0, G1);   // rear axle
    box(7.1f, 5.5f, 8.9f, 21.0f, 0.5f, G0, G1);     // spine
    const float tx[4] = {1, 12, 1, 12}, ty[4] = {2, 2, 17, 17};
    for (int w = 0; w < 4; w++) {
        uint32_t c = tyre_colour(t.v[w]);
        int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255;
        box(tx[w] - 0.45f, ty[w] - 0.45f, tx[w] + 3.45f, ty[w] + 7.45f, 1.1f, rgba(46, 46, 46), rgba(34, 34, 34));
        box(tx[w], ty[w], tx[w] + 3, ty[w] + 7, 0.8f, c, rgba(r * 3 / 4, g * 3 / 4, b * 3 / 4));
    }
}

// ---- race results (HD) -----------------------------------------------------------------
//
// The finishing order the game prints after the finish and after the replay
// (0x800214C8: "6 R33GT-R   +19'087\"" a line, font 2, the player's line tinted
// cyan, under a red "Results" bar) is read back from its glyphs and drawn as
// a panel in the redrawn front end's style: a card a car, the player's light,
// position badges gold / silver / bronze, the rows sliding in one by one.
struct ResultRow { std::string pos, name, time; bool player = false; };

std::vector<ResultRow> result_rows(const Frame& f) {
    // in print order, a line at a time (quotes sit higher than the line: they join it)
    std::vector<const Glyph*> g;
    for (const Glyph& gl : f.glyphs)
        if (gl.role == R_RESLIST) g.push_back(&gl);
    std::vector<ResultRow> rows;
    for (size_t i = 0; i < g.size();) {
        size_t j = i + 1;
        while (j < g.size() && (std::abs(g[j]->y1 - g[i]->y1) <= 3 || short_mark(g[j]->ch)) && g[j]->x0 >= g[j - 1]->x0) j++;
        // words: a gap over 2 px is a space (5 px next to a quote), over 14 px a new column
        std::vector<std::string> cols(1);
        bool cyan = false;
        for (size_t k = i; k < j; k++) {
            if (k > i) {
                int gap = g[k]->x0 - g[k - 1]->x1;
                bool mark = short_mark(g[k]->ch) || short_mark(g[k - 1]->ch);
                if (gap > 14) cols.push_back("");
                else if (gap > (mark ? 5 : 2)) cols.back() += ' ';
            }
            cols.back() += g[k]->ch;
            uint32_t t = g[k]->rgb;
            cyan |= (t & 255) < 0x40 && ((t >> 16) & 255) > 0x50;
        }
        i = j;
        ResultRow r;
        r.player = cyan;
        const std::string& left = cols.front();
        size_t sp = left.find(' ');
        if (sp == std::string::npos || !std::isdigit((unsigned char)left[0])) continue;
        r.pos = left.substr(0, sp);
        r.name = left.substr(sp + 1);
        // the game's 2:02:096 / +3'270" as 2'02.096 / +3.270
        std::string t;
        if (cols.size() > 1)
            for (char ch : cols.back()) if (ch != '"') t += ch;
        if (!t.empty() && t[0] == '+') {
            for (char& ch : t) if (ch == '\'' || ch == ' ') ch = '.';
            size_t c1 = t.find(':');
            if (c1 != std::string::npos) t[c1] = '\'';
        } else {
            size_t c2 = t.rfind(':'), c1 = t.find(':');
            if (c2 != std::string::npos && c1 != c2) { t[c2] = '.'; t[c1] = '\''; }
        }
        r.time = t;
        rows.push_back(r);
    }
    return rows;
}

// The results' two buttons (Replay / NEXT) as cards like the result rows, centred on cx
// from y down, u px per 1080p px; they come up with a short slide.
void result_buttons(std::vector<UiItem>& out, const HudOverlay& ov, const Frame& f, float cx, float y, float u) {
    float t = g_bar_from == ~0ull ? 1e9f : (float)(g_hud_vblank - g_bar_from);
    float k = std::clamp(t / 10.0f, 0.0f, 1.0f);
    k = 1.0f - (1.0f - k) * (1.0f - k) * (1.0f - k);
    auto fade = [&](uint32_t c) { return (c & 0x00FFFFFFu) | ((uint32_t)((float)(c >> 24) * k) << 24); };
    auto quad = [&](float x0, float y0, float x1, float y1, float lean, uint32_t c0, uint32_t c1, float feather) {
        UiItem it;
        it.kind = UiItem::QUAD;
        it.pts = {x0 + lean, y0, x1 + lean, y0, x1, y1, x0, y1};
        it.c0 = fade(c0); it.c1 = fade(c1); it.outline = feather;
        out.push_back(std::move(it));
    };
    const uint32_t ACC = rgba(255, 112, 28), ACC_D = rgba(214, 64, 10);
    float bw = 360 * u, bh = 74 * u, gap = 34 * u, lean = bh * 0.22f;
    y += (1.0f - k) * 24 * u;
    for (int i = 0; i < 2; i++) {
        bool sel = f.bar_sel == i;
        float x0 = cx - gap * 0.5f - bw + (float)i * (bw + gap), x1 = x0 + bw;
        if (sel) {
            quad(x0 - 6 * u, y - 6 * u, x1 + 6 * u, y + bh + 6 * u, lean, rgba(255, 112, 28, 70), rgba(255, 112, 28, 34), 10 * u);
            quad(x0, y, x1, y + bh, lean, rgba(250, 251, 255, 250), rgba(212, 218, 232, 250), 1.2f * u);
            quad(x0, y + bh - 6 * u, x1, y + bh, 6 * u * 0.22f, ACC, ACC_D, 0);
        } else {
            quad(x0, y, x1, y + bh, lean, rgba(14, 16, 22, 220), rgba(6, 7, 10, 232), 1.2f * u);
        }
        std::string s;
        for (char ch : f.bar_opt[i]) s += (char)std::toupper((unsigned char)ch);
        float cap = 28 * u, w = ov.text_width(s, cap), room = bw - 60 * u;
        if (w > room && w > 0) cap *= room / w;
        UiItem it;
        it.kind = UiItem::TEXT;
        it.x0 = (x0 + x1) * 0.5f + lean * 0.5f; it.y0 = y + bh * 0.5f; it.r = cap; it.align = 0;
        it.c0 = it.c1 = fade(sel ? rgba(16, 18, 24) : rgba(255, 255, 255));
        it.outline = 0;
        it.text = s;
        out.push_back(std::move(it));
    }
}

void results_panel(std::vector<UiItem>& out, const HudOverlay& ov, const Frame& f, float vx, float vy, float vw, float vh) {
    std::vector<ResultRow> rows = result_rows(f);
    if (rows.empty()) return;
    float u = vh / 1080.0f, cxm = vx + vw * 0.5f;
    float t = g_results_from == ~0ull ? 1e9f : (float)(g_hud_vblank - g_results_from);
    auto ease = [](float x) { x = std::clamp(x, 0.0f, 1.0f); return 1.0f - (1.0f - x) * (1.0f - x) * (1.0f - x); };
    auto quad = [&](float x0, float y0, float x1, float y1, float lean, uint32_t c0, uint32_t c1, float feather) {
        UiItem it;
        it.kind = UiItem::QUAD;
        it.pts = {x0 + lean, y0, x1 + lean, y0, x1, y1, x0, y1};
        it.c0 = c0; it.c1 = c1; it.outline = feather;
        out.push_back(std::move(it));
    };
    auto text = [&](const std::string& s, float x, float y, float cap, uint32_t c0, uint32_t c1, int align, float outline) {
        UiItem it;
        it.kind = UiItem::TEXT;
        it.x0 = x; it.y0 = y; it.r = cap; it.align = align; it.c0 = c0; it.c1 = c1;
        it.outline = outline; it.oc = rgba(0, 0, 0, 200);
        it.text = s;
        out.push_back(std::move(it));
    };
    auto fade = [](uint32_t c, float k) {
        return (c & 0x00FFFFFFu) | ((uint32_t)((float)(c >> 24) * std::clamp(k, 0.0f, 1.0f)) << 24);
    };
    const uint32_t ACC = rgba(255, 112, 28), ACC_D = rgba(214, 64, 10), PAN = rgba(14, 16, 22, 220), PAN_D = rgba(6, 7, 10, 232),
                   SOFT = rgba(214, 220, 232);
    float a0 = ease(t / 14.0f);
    {   // the picture dimmed under the panel
        UiItem it;
        it.kind = UiItem::RECT;
        it.x0 = vx; it.x1 = vx + vw; it.y0 = vy; it.y1 = vy + vh;
        it.c0 = it.c1 = rgba(0, 0, 0, (int)(120 * a0));
        out.push_back(it);
    }
    int n = (int)rows.size();
    float rh = 78 * u, gap = 12 * u, w = 1160 * u;
    // laid out for the whole field (the game adds the rows one by one): the panel stays put
    int field = std::max(n, (int)std::clamp<int>(mem_r8(0x800B63C4), 1, 8));   // car count
    // (and room for the Replay / NEXT buttons under it)
    float top = vy + (vh - ((float)field * (rh + gap) + 130 * u + 110 * u)) * 0.5f;
    float x0 = cxm - w * 0.5f, x1 = cxm + w * 0.5f;
    // header: an accent tick, RESULTS, the course
    float hy = top + 40 * u, slide = (1.0f - a0) * 60 * u;
    quad(x0 - slide, hy - 44 * u, x0 + 12 * u - slide, hy + 44 * u, 16 * u, fade(ACC, a0), fade(ACC_D, a0), 0);
    text("RESULTS", x0 + 44 * u - slide, hy, 58 * u, fade(rgba(255, 255, 255), a0), fade(rgba(220, 226, 238), a0), -1, 2 * u);

    if (!g_race_course_name.empty())
        text(g_race_course_name, x1 + 30 * u, hy + 8 * u, 26 * u, fade(SOFT, a0), fade(rgba(170, 178, 194), a0), 1, 1.2f * u);
    float y = top + 120 * u;
    for (int i = 0; i < n; i++, y += rh + gap) {
        const ResultRow& r = rows[(size_t)i];
        float k = ease((t - 8.0f - 5.0f * (float)i) / 14.0f);
        if (k <= 0) continue;
        float dx = (1.0f - k) * 140 * u, lean = rh * 0.22f, push = r.player ? 22 * u : 0;
        float a = x0 + dx + push, b = x1 + dx + push, cy = y + rh * 0.5f;
        if (r.player) {
            quad(a - 6 * u, y - 6 * u, b + 6 * u, y + rh + 6 * u, lean, fade(rgba(255, 112, 28, 70), k), fade(rgba(255, 112, 28, 34), k), 10 * u);
            quad(a, y, b, y + rh, lean, fade(rgba(250, 251, 255, 250), k), fade(rgba(212, 218, 232, 250), k), 1.2f * u);
            quad(a, y + rh - 6 * u, b, y + rh, 6 * u * 0.22f, fade(ACC, k), fade(ACC_D, k), 0);
        } else {
            quad(a, y, b, y + rh, lean, fade(PAN, k), fade(PAN_D, k), 1.2f * u);
        }
        // the position on a badge: gold, silver, bronze, then grey
        int p = std::atoi(r.pos.c_str());
        uint32_t bc0 = p == 1 ? rgba(255, 204, 64) : p == 2 ? rgba(214, 222, 234) : p == 3 ? rgba(214, 140, 74) : rgba(70, 76, 92);
        uint32_t bc1 = p == 1 ? rgba(214, 150, 20) : p == 2 ? rgba(150, 160, 178) : p == 3 ? rgba(160, 92, 40) : rgba(44, 48, 60);
        float bx0 = a + 18 * u, bx1 = bx0 + 82 * u;
        quad(bx0 + 4 * u, y + 10 * u, bx1, y + rh - 10 * u, (rh - 20 * u) * 0.22f, fade(bc0, k), fade(bc1, k), 1.0f * u);
        uint32_t pc = p >= 1 && p <= 3 ? rgba(20, 20, 26) : rgba(255, 255, 255);
        text(r.pos, (bx0 + bx1) * 0.5f + 10 * u, cy, 34 * u, fade(pc, k), fade(pc, k), 0, 0);
        uint32_t tc = r.player ? rgba(16, 18, 24) : rgba(255, 255, 255), vc = r.player ? rgba(40, 44, 56) : SOFT;
        float nx = bx1 + 34 * u, cap = 30 * u, avail = b - nx - 320 * u, nw = ov.text_width(r.name, cap);
        if (nw > avail && nw > 0) cap *= avail / nw;
        text(r.name, nx, cy, cap, fade(tc, k), fade(tc, k), -1, 0);
        if (r.player) text("YOU", nx + ov.text_width(r.name, cap) + 22 * u, cy, 18 * u, fade(ACC, k), fade(ACC_D, k), -1, 0);
        uint32_t timec = i == 0 ? tc : vc;
        text(r.time, b - 60 * u, cy, 30 * u, fade(timec, k), fade(timec, k), 1, 0);
    }
    if (f.bar) result_buttons(out, ov, f, cxm, top + 120 * u + (float)field * (rh + gap) + 34 * u, u);
}

}  // namespace

bool gt_hud_build(std::vector<UiItem>& out, const HudOverlay& ov, float vx, float vy, float vw, float vh, int mode) {
    const Frame& f = shown;
    if (!f.any || (f.glyphs.empty() && !f.map && f.boxes.empty() && !f.bar && !f.tyres.on)) return false;
    float s = vh / 240.0f, content = 320.0f * s;
    // hud=1/2: the HUD keeps the 4:3 proportions about the screen centre
    // (with hud=2 the elements were already moved out to the edges in native
    // coordinates, see edge_shift); hud=0: each side keeps its distance to
    // the screen edge (as the renderer places the game's remaining HUD
    // primitives).
    float centre = vx + (vw - content) * 0.5f;
    auto origin = [&](float native_x) { return mode != 0 ? centre : native_x >= 160 ? vx + vw - content : vx; };
    // Course map: the game's look (a white line in a dark border, cars as
    // dots in a black ring, the player's drawn last), stroked from the course
    // geometry at output resolution.
    if (f.map && !path.pts.empty()) {
        float ox = origin(f.map_x);
        float feather = std::max(1.0f, 0.35f * s);
        UiItem st;
        st.kind = UiItem::STROKE;
        st.align = path.closed ? 1 : 0;
        st.pts.resize(path.pts.size());
        for (size_t i = 0; i < path.pts.size(); i += 2) {
            st.pts[i] = ox + (f.map_x + path.pts[i]) * s;
            st.pts[i + 1] = vy + (f.map_y + path.pts[i + 1]) * s;
        }
        st.r = 4.0f * s - 2 * feather;
        st.outline = feather;
        st.c0 = rgba(8, 8, 8, 235);
        st.c1 = rgba(8, 8, 8, 0);
        out.push_back(st);
        st.r = 1.9f * s - 2 * feather;
        st.c0 = WHITE;
        st.c1 = rgba(255, 255, 255, 0);
        out.push_back(std::move(st));
        auto dot = [&](const MapDot& d, float r, uint32_t c) {
            UiItem it;
            it.kind = UiItem::DOT;
            it.x0 = ox + d.x * s;
            it.y0 = vy + d.y * s;
            it.r = r * s - feather;
            it.outline = feather;
            it.c0 = c;
            it.c1 = c & 0x00FFFFFFu;
            out.push_back(it);
        };
        auto col = [](uint32_t bgr) { return rgba(bgr & 255, (bgr >> 8) & 255, (bgr >> 16) & 255); };
        for (size_t i = f.dots.size(); i-- > 1;) dot(f.dots[i], 2.1f, BLACK);
        for (size_t i = f.dots.size(); i-- > 1;) dot(f.dots[i], 1.25f, col(f.dots[i].rgb));
        if (!f.dots.empty()) {
            dot(f.dots[0], 2.1f, BLACK);
            dot(f.dots[0], 1.25f, col(f.dots[0].rgb));
        }
    }
    if (f.tach.on) tach(out, f.tach, origin(f.tach.x), vy, s);
    if (f.tach2.on) tach(out, f.tach2, origin(f.tach2.x), vy, s);
    if (f.tyres.on) tyre_graphic(out, f.tyres, origin(f.tyres.x), vy, s);
    // Licence test: the gold / silver / bronze target times in the bottom
    // left, each behind the licence screens' trophy in its metal, in the HUD's orange.
    if (lic_targets[2] && f.tach.on) {
        void gt_trophy_items(std::vector<UiItem>& out, int award, float cx, float cy, float s);   // gt_screens.cpp
        float nx = 16.0f + (float)edge_shift(16), ox = origin(nx);
        for (int i = 0; i < 3; i++) {
            float y = 196.0f + 12.0f * (float)i;
            gt_trophy_items(out, 3 - i, ox + (nx + 4.5f) * s, vy + y * s, 11.0f * s);
            uint32_t ms = lic_targets[i];
            char b[24];
            snprintf(b, sizeof b, "%u'%02u.%03u", ms / 60000, ms / 1000 % 60, ms % 1000);
            UiItem it;
            it.kind = UiItem::TEXT;
            it.x0 = ox + (nx + 13.0f) * s;
            it.y0 = vy + y * s;
            it.r = 6.8f * s;
            it.align = -1;
            it.c0 = ORANGE_T;
            it.c1 = ORANGE_B;
            it.outline = 0.85f * s;
            it.oc = BLACK;
            it.text = b;
            out.push_back(it);
        }
    }
    // race results: the HD panel instead of the game's bars, list and "Results" word
    bool results = false;
    for (const Glyph& gl : f.glyphs) results |= gl.role == R_RESLIST;
    if (results) results_panel(out, ov, f, vx, vy, vw, vh);
    else if (f.bar)   // the buttons without the HD results list: where the game's boxes were
        result_buttons(out, ov, f, vx + vw * 0.5f, vy + (float)f.bar_box[0][1] * s, vh / 1080.0f);
    // results bars: a box touching a screen edge runs to that edge of the picture
    for (const Box& b : f.boxes) {
        if (results) break;
        UiItem it;
        it.kind = UiItem::RECT;
        float ox = origin((float)b.x0);
        it.x0 = b.x0 <= 0 ? vx : ox + b.x0 * s;
        it.x1 = b.x1 >= 319 ? vx + vw : ox + b.x1 * s;
        it.y0 = vy + b.y0 * s;
        it.y1 = vy + b.y1 * s;
        it.c0 = it.c1 = rgba(b.rgb & 255, (b.rgb >> 8) & 255, (b.rgb >> 16) & 255, b.semi ? 128 : 255);
        out.push_back(it);
    }
    // Group the glyphs into lines (same element, font and sprite row) to
    // place them on a common baseline with a common cap height.
    const auto& g = f.glyphs;
    for (size_t i = 0; i < g.size();) {
        size_t j = i + 1;
        while (j < g.size() && g[j].role == g[i].role && g[j].font == g[i].font &&
               (std::abs(g[j].y1 - g[i].y1) <= 3 || short_mark(g[j].ch)) &&
               g[j].x0 >= g[j - 1].x0)
            j++;
        // baseline: sprite bottom less the outline row, from glyphs without descenders
        float base = -1e9f, cap_px = 0;
        for (size_t k = i; k < j; k++) {
            if (descends(g[k].ch) || short_mark(g[k].ch)) continue;
            base = std::max(base, (float)g[k].y1 - 1.0f);
            if (std::isupper((unsigned char)g[k].ch) || std::isdigit((unsigned char)g[k].ch))
                cap_px = std::max(cap_px, (float)(g[k].y1 - g[k].y0) - 2.0f);
        }
        if (base < -1e8f) base = (float)g[i].y1 - 3.0f;
        static const float kCap[4] = {5, 7, 13, 19};
        if (cap_px <= 0) cap_px = kCap[std::min<int>(g[i].font, 3)];
        cap_px *= g[i].font >= 2 ? 0.92f : 0.97f;
        float cy = base - cap_px * 0.5f;
        float ox = origin((float)g[i].x0);
        if (g[i].role == R_TACH && g[i].font == 0 && f.tach.on) { i = j; continue; }   // numerals: drawn with the dial
        if (results && (g[i].role == R_RESLIST || g[i].role == R_RESBOX || g[i].role == R_BIG)) { i = j; continue; }
        bool white = g[i].font == 0;   // tachometer numerals
        // Start messages, countdown and pause menu: the tint of their
        // sprites (white texture: white items, the selected one red); the
        // course name is drawn smaller than the 19 px original.
        bool tinted = g[i].role == R_TITLE || g[i].role == R_COUNT || g[i].role == R_PAUSE || g[i].role == R_REPLAY ||
                      g[i].role == R_MSG || g[i].role == R_RESLIST || g[i].role == R_RESBOX || g[i].role == R_BIG;
        // Lap and split time pop-ups: the HUD font (orange) modulated by the
        // tint the game gives them (red lap time, green / yellow split).
        bool modulated = g[i].role == R_LAPPOP || g[i].role == R_SPLIT;
        float scale = g[i].role == R_TITLE || g[i].role == R_REPLAY ? 0.6f : 1.0f;
        // Centre of each character (native px). Digits and symbols keep the
        // centre of their cell (the game's fixed-width timers); a word with
        // letters is laid out with the HD font's own widths, spread over the
        // span its original glyphs cover, so letters keep even spacing.
        std::vector<float> cx(j - i);
        for (size_t k = i; k < j; k++) cx[k - i] = (g[k].x0 + g[k].x1) * 0.5f;
        for (size_t a = i; a < j;) {
            size_t b = a + 1;
            while (b < j && g[b].x0 - g[b - 1].x1 <= 2) b++;   // a word: glyph cells nearly touching
            bool letters = false;
            for (size_t k = a; k < b; k++) letters |= std::isalpha((unsigned char)g[k].ch) != 0;
            if (letters && b - a >= 2) {
                std::vector<float> w(b - a);
                float total = 0;
                for (size_t k = a; k < b; k++) total += w[k - a] = ov.text_width(std::string(1, g[k].ch), cap_px * s) / s;
                // original ink span, less the one-pixel outline at each end
                float span = (float)(g[b - 1].x1 - g[a].x0) - 2.0f;
                float track = std::clamp((span - total) / (float)(b - a - 1), -0.5f, cap_px * 0.35f);
                float pen = (float)g[a].x0 + 1.0f + (span - (total + track * (float)(b - a - 1))) * 0.5f;
                for (size_t k = a; k < b; k++) {
                    cx[k - i] = pen + w[k - a] * 0.5f;
                    pen += w[k - a] + track;
                }
            }
            a = b;
        }
        float mid = ((float)g[i].x0 + (float)g[j - 1].x1) * 0.5f;
        if (scale != 1.0f) {
            // a smaller line: laid out afresh with the HD font's widths, a
            // word space wherever the original cells leave a gap, centred
            // where the original was
            float cap = cap_px * scale, track = cap * 0.06f, space = cap * 0.45f, pen = 0;
            std::vector<float> w(j - i);
            for (size_t k = i; k < j; k++) {
                w[k - i] = ov.text_width(std::string(1, g[k].ch), cap * s) / s;
                if (k > i) pen += g[k].x0 - g[k - 1].x1 > 3 ? space : track;
                cx[k - i] = pen + w[k - i] * 0.5f;
                pen += w[k - i];
            }
            for (size_t k = i; k < j; k++) cx[k - i] = mid + (cx[k - i] - pen * 0.5f) / scale;
        }
        for (size_t k = i; k < j; k++) {
            UiItem it;
            it.kind = UiItem::TEXT;
            it.x0 = ox + (mid + (cx[k - i] - mid) * scale) * s;
            it.y0 = vy + cy * s;
            it.r = cap_px * scale * s;
            it.align = 0;
            it.c0 = white ? WHITE : ORANGE_T;
            it.c1 = white ? WHITE_B : ORANGE_B;
            if (modulated) {
                uint32_t t = g[k].rgb;
                auto mod = [&](uint32_t c) {
                    int o[3];
                    for (int q = 0; q < 3; q++)
                        o[q] = std::min(255, (int)((c >> (8 * q)) & 255) * (int)((t >> (8 * q)) & 255) / 128);
                    return rgba(o[0], o[1], o[2]);
                };
                it.c0 = mod(it.c0);
                it.c1 = mod(it.c1);
            }
            if (tinted) {
                uint32_t t = g[k].rgb;
                auto ch = [&](int sh, float k2) { return std::min(255, (int)(((t >> sh) & 255) * 2 * k2)); };
                it.c0 = rgba(ch(0, 1.0f), ch(8, 1.0f), ch(16, 1.0f));
                it.c1 = rgba(ch(0, 0.8f), ch(8, 0.8f), ch(16, 0.8f));
            }
            it.outline = (tinted ? 1.1f : 0.85f) * scale * s;
            it.oc = BLACK;
            it.text = std::string(1, g[k].ch);
            out.push_back(it);
        }
        i = j;
    }
    return true;
}
#endif

// ---- front-end text (GTOS) --------------------------------------------------------
//
// GTOS prints every menu string with 0x8002FDA4 (font, x, y, ?, string on the
// stack): one 20-byte sprite per visible character from the bump pointer at
// 0x8007A0D4 (after a draw-mode packet). Each sprite written during the call
// is tagged with its character and the string's baseline and cap height
// (relative to the sprite), so the renderer can draw the character in the HD
// vector font in its place (render_d3d11.cpp gtos_glyph).
namespace {
struct FrontGlyph { uint32_t pkt; char ch; int8_t base, cap; uint64_t vblank; };
std::vector<FrontGlyph> g_front;
constexpr uint32_t GTOS_PKT_PTR = 0x8007A0D4;
}  // namespace

void fe_note_text(int font, int x, int y, const char* s);
void fe_note_string(const char* s, int x0, int y0, int x1, int y1, int cap, uint32_t bgr);

extern "C" void hook_front_text(CPU* c, RecompFunc orig) {
    std::string s = read_str(mem_r32(c->r[29] + 16), 64);
    {   // debug: GT_FONTDUMP=1 logs each font's glyph table once (font +0: 8 bytes per char, +24 clut)
        static const bool fd = dev_env("GT_FONTDUMP") != nullptr;
        static std::vector<uint32_t> seen;
        uint32_t f = c->r[4];
        if (fd && std::find(seen.begin(), seen.end(), f) == seen.end() && f >= 0x80010000u && f < 0x80200000u) {
            seen.push_back(f);
            uint32_t tab = mem_r32(f);
            rt_log(0, "font %08x tab %08x w12 %08x clut %04x", f, tab, mem_r32(f + 12), mem_r16(f + 24));
            for (int ch = 32; ch < 128 && tab >= 0x80010000u && tab < 0x80200000u; ch++) {
                uint32_t e0 = mem_r32(tab + 8 * (uint32_t)ch), e1 = mem_r32(tab + 8 * (uint32_t)ch + 4);
                if (e0 >> 24) rt_log(0, "font %08x ch %d uv %d,%d w %d h %d e1 %08x", f, ch, e0 & 255, (e0 >> 8) & 255, (e0 >> 16) & 255, e0 >> 24, e1);
            }
        }
    }
    fe_note_text(0, 0, 0, s.c_str());   // front_end.cpp
    uint32_t p0 = mem_r32(GTOS_PKT_PTR);
    orig(c);
    uint32_t p1 = mem_r32(GTOS_PKT_PTR);
    if (p1 <= p0 || p1 - p0 > 0x4000 || s.empty()) return;
    uint64_t now = c->cycles / CYCLES_PER_FRAME;
    if (g_front.size() > 4096)
        g_front.erase(std::remove_if(g_front.begin(), g_front.end(), [&](const FrontGlyph& g) { return now - g.vblank > 4; }),
                      g_front.end());
    struct Spr { uint32_t pkt; int16_t y, h; char ch; };
    std::vector<Spr> spr;
    size_t ci = 0;
    for (uint32_t p = p0, len; p < p1; p += len) {
        uint32_t words = mem_r32(p) >> 24;
        len = 4 * (words + 1);
        if (words != 4 || (mem_r8(p + 7) & 0xFC) != 0x64) continue;
        while (ci < s.size() && s[ci] == ' ') ci++;
        if (ci >= s.size()) break;
        spr.push_back({p & 0xFFFFFF, (int16_t)mem_r16(p + 10), (int16_t)mem_r16(p + 18), s[ci++]});
    }
    if (spr.empty()) return;
    {   // where and how the game drew it (redrawn text screens, front_end.cpp)
        int x0 = 100000, y0 = 100000, x1 = -100000, y1 = -100000;
        for (const Spr& g : spr) {
            uint32_t p = g.pkt | 0x80000000u;
            int x = (int16_t)mem_r16(p + 8), y = (int16_t)mem_r16(p + 10), w = (int16_t)mem_r16(p + 16), h = (int16_t)mem_r16(p + 18);
            x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + w); y1 = std::max(y1, y + h);
        }
        int capn = 0;
        for (const Spr& g : spr)
            if (std::isupper((unsigned char)g.ch) || std::isdigit((unsigned char)g.ch)) capn = std::max(capn, (int)g.h - 2);
        if (capn <= 0) capn = std::max(4, (int)spr[0].h * 3 / 4);
        fe_note_string(s.c_str(), x0, y0, x1, y1, capn, mem_r32((spr[0].pkt | 0x80000000u) + 4) & 0xFFFFFF);
    }
    // the string's baseline (sprite bottom less the outline row, from letters
    // without descenders) and cap height (capitals / digits less the outline)
    int base = -100000, cap = 0;
    for (const Spr& g : spr) {
        if (descends(g.ch) || short_mark(g.ch)) continue;
        base = std::max(base, g.y + g.h - 1);
        if (std::isupper((unsigned char)g.ch) || std::isdigit((unsigned char)g.ch)) cap = std::max(cap, g.h - 2);
    }
    if (base < -99999) base = spr[0].y + spr[0].h - 1;
    if (cap <= 0) cap = std::max(4, (int)spr[0].h * 3 / 4);
    for (const Spr& g : spr)
        g_front.push_back({g.pkt, g.ch, (int8_t)std::clamp(base - g.y, -100, 100), (int8_t)std::min(cap, 100), now});
}

// A GTOS glyph sprite (packet, 24-bit address) and its character, baseline and
// cap height (native px; baseline from the sprite's top).
bool gt_front_glyph(uint32_t pkt, char& ch, float& base, float& cap) {
    pkt &= 0xFFFFFF;
    uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
    for (size_t i = g_front.size(); i-- > 0;) {
        const FrontGlyph& g = g_front[i];
        if (g.pkt != pkt) continue;
        if (now - g.vblank > 8) return false;
        ch = g.ch;
        base = g.base;
        cap = g.cap;
        return true;
    }
    return false;
}
