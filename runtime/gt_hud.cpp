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
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>

bool g_gt_hud_on = false;

namespace {

enum Role : uint8_t { R_NONE, R_LAP, R_POS, R_TOTAL, R_LAPTIME, R_RECORD, R_FASTEST, R_TACH };

// One printed character and the cell (native px) of its sprite.
struct Glyph { char ch; uint8_t role, font; int16_t x0, y0, x1, y1; };
struct Frame {
    std::vector<Glyph> glyphs;
    std::vector<std::pair<uint32_t, uint32_t>> elem_pkts;   // packets (24-bit) the HUD elements wrote
    bool any = false;
};
Frame building, shown;
uint8_t role = R_NONE;
uint8_t font_size = 1;
// packet ranges (24-bit) of the glyph sprites printed by the running element
std::vector<std::pair<uint32_t, uint32_t>> glyph_pkts;
constexpr uint32_t PKT_PTR = 0x800BFE7C;   // GPU packet bump pointer

bool ram_ptr(uint32_t a) { return a >= 0x80000000u && a < 0x80200000u; }

std::string read_str(uint32_t a, int max = 40) {
    std::string s;
    if (!ram_ptr(a)) return s;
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
        building.glyphs.push_back({text[ci], role, font_size, x, y, (int16_t)(x + w), (int16_t)(y + h)});
        ci++;
    }
}

// Run a HUD element with its text captured, then unlink its glyph sprites
// from its ordering-table chain (everything it linked in front of the old
// head of the entry). Its other primitives are drawn as usual.
void element(CPU* c, RecompFunc orig, Role r) {
    uint32_t pkt0 = mem_r32(PKT_PTR);
    if (!g_gt_hud_on || role != R_NONE || !ram_ptr(c->r[4])) {
        orig(c);
        building.elem_pkts.push_back({pkt0 & 0xFFFFFF, mem_r32(PKT_PTR) & 0xFFFFFF});
        return;
    }
    uint32_t ot = c->r[4];
    uint32_t old_head = mem_r32(ot) & 0xFFFFFF;
    role = r;
    glyph_pkts.clear();
    orig(c);
    role = R_NONE;
    building.any = true;
    building.elem_pkts.push_back({pkt0 & 0xFFFFFF, mem_r32(PKT_PTR) & 0xFFFFFF});
    if (glyph_pkts.empty()) return;
    auto is_glyph = [&](uint32_t a) {
        for (const auto& g : glyph_pkts) if (a >= g.first && a < g.second) return true;
        return false;
    };
    uint32_t node = ot;
    for (int guard = 0; guard < 20000; guard++) {
        uint32_t w = mem_r32(node), next = w & 0xFFFFFF;
        if (next == old_head || next == 0xFFFFFF) break;
        uint32_t na = 0x80000000u | next;
        if (is_glyph(next)) mem_w32(node, (w & 0xFF000000u) | (mem_r32(na) & 0xFFFFFF));
        else node = na;
    }
    glyph_pkts.clear();
}

}  // namespace

void gt_hud_reset() {
    building = Frame{};
    shown = Frame{};
    role = R_NONE;
    glyph_pkts.clear();
}

bool gt_hud_screen_packet(uint32_t pkt) {
    pkt &= 0xFFFFFF;
    for (const Frame* f : {&shown, &building})
        for (const auto& r : f->elem_pkts)
            if (pkt >= r.first && pkt < r.second) return true;
    return false;
}

void gt_hud_commit(uint64_t) {
    shown = std::move(building);
    building = Frame{};
}

// ---- text capture -------------------------------------------------------------

extern "C" void hook_font_size(CPU* c, RecompFunc orig) {
    font_size = (uint8_t)(c->r[4] & 3);
    orig(c);
}

extern "C" void hook_text_cursor(CPU* c, RecompFunc orig) { orig(c); }

extern "C" void hook_text_putc(CPU* c, RecompFunc orig) {
    if (!role) { orig(c); return; }
    uint32_t p0 = mem_r32(PKT_PTR);
    char ch = (char)(c->r[4] & 0xFF);
    orig(c);
    record(std::string(1, ch), p0, mem_r32(PKT_PTR));
}

extern "C" void hook_text_string(CPU* c, RecompFunc orig) {
    if (!role) { orig(c); return; }
    std::string s = read_str(mem_r32(c->r[29] + 16));
    uint32_t p0 = mem_r32(PKT_PTR);
    orig(c);
    record(s, p0, mem_r32(PKT_PTR));
}

// ---- HUD elements -------------------------------------------------------------

extern "C" void hook_hud_total(CPU* c, RecompFunc orig) { element(c, orig, R_TOTAL); }
extern "C" void hook_hud_laptime(CPU* c, RecompFunc orig) { element(c, orig, R_LAPTIME); }
extern "C" void hook_hud_record(CPU* c, RecompFunc orig) { element(c, orig, R_RECORD); }
extern "C" void hook_hud_fastest(CPU* c, RecompFunc orig) { element(c, orig, R_FASTEST); }
extern "C" void hook_hud_lap(CPU* c, RecompFunc orig) { element(c, orig, R_LAP); }
extern "C" void hook_hud_position(CPU* c, RecompFunc orig) { element(c, orig, R_POS); }
extern "C" void hook_draw_tach(CPU* c, RecompFunc orig) { element(c, orig, R_TACH); }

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

bool descends(char ch) { return ch == 'g' || ch == 'j' || ch == 'p' || ch == 'q' || ch == 'y'; }

}  // namespace

bool gt_hud_build(std::vector<UiItem>& out, const HudOverlay& ov, float vx, float vy, float vw, float vh, int mode) {
    const Frame& f = shown;
    if (!f.any || f.glyphs.empty()) return false;
    float s = vh / 240.0f, content = 320.0f * s;
    // hud=1: the HUD keeps the 4:3 layout, centred; hud=0/2: each side keeps
    // its distance to the screen edge (as the renderer places the game's
    // remaining HUD primitives).
    float centre = vx + (vw - content) * 0.5f;
    FontMetrics fm = ov.metrics();
    (void)fm;
    // Group the glyphs into lines (same element, font and sprite row) to
    // place them on a common baseline with a common cap height.
    const auto& g = f.glyphs;
    for (size_t i = 0; i < g.size();) {
        size_t j = i + 1;
        while (j < g.size() && g[j].role == g[i].role && g[j].font == g[i].font && std::abs(g[j].y1 - g[i].y1) <= 3 &&
               g[j].x0 >= g[j - 1].x0)
            j++;
        // baseline: sprite bottom less the outline row, from glyphs without descenders
        float base = -1e9f, cap_px = 0;
        for (size_t k = i; k < j; k++) {
            if (descends(g[k].ch)) continue;
            base = std::max(base, (float)g[k].y1 - 1.0f);
            if (std::isupper((unsigned char)g[k].ch) || std::isdigit((unsigned char)g[k].ch))
                cap_px = std::max(cap_px, (float)(g[k].y1 - g[k].y0) - 2.0f);
        }
        if (base < -1e8f) base = (float)g[i].y1 - 3.0f;
        static const float kCap[4] = {5, 7, 13, 19};
        if (cap_px <= 0) cap_px = kCap[std::min<int>(g[i].font, 3)];
        cap_px *= g[i].font >= 2 ? 0.92f : 0.97f;
        float cy = base - cap_px * 0.5f;
        bool right_side = g[i].x0 >= 160;
        float ox = mode == 1 ? centre : right_side ? vx + vw - content : vx;
        bool white = g[i].font == 0;   // tachometer numerals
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
        for (size_t k = i; k < j; k++) {
            UiItem it;
            it.kind = UiItem::TEXT;
            it.x0 = ox + cx[k - i] * s;
            it.y0 = vy + cy * s;
            it.r = cap_px * s;
            it.align = 0;
            it.c0 = white ? WHITE : ORANGE_T;
            it.c1 = white ? WHITE_B : ORANGE_B;
            it.outline = 0.85f * s;
            it.oc = BLACK;
            it.text = std::string(1, g[k].ch);
            out.push_back(it);
        }
        i = j;
    }
    return true;
}
#endif
