// Street-lamp glows on the night courses, round and steady.
//
// GTMAIN 0x800267B4 (view, objects, count) draws a section's lamp flares (the
// only courses with any are the night ones: Special Stage Route 5 / 11,
// Clubman Stage Route 5). For every lamp in view it projects the lamp and
// writes 392 bytes into the packet arena (view +952, advanced as it goes):
//   +0    draw mode packet (E1: additive)
//   +8    6 Gouraud quads, 36 bytes each {tag, 0x3B|colour, xy, colour, xy, colour, xy, colour, xy}
//   +224  6 Gouraud triangles, 28 bytes each {tag, 0x33|colour, xy, colour, xy, colour, xy}
// The quads make a diamond-shaped glow and the triangles star rays whose
// shape swings round as the view moves. Here, after the game has built a
// lamp's packets, the same twelve polygons are rewritten into one round
// radial glow, an 18-sector fan about the lamp: each quad covers two sectors
// as (rim a, centre, rim b, rim c) and each triangle one, colour fading from
// the game's brightest colour at the centre to black at the rim. It stays in
// the game's ordering table, so it sorts with the scenery as before.
// Radius: from the game's own glow quads (their furthest vertex), steadied
// per lamp; widened back by the widescreen squeeze so it is round on screen.
#include "rt.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>
#include <vector>

double pgxp_ws_scale();

namespace {

constexpr uint32_t GROUP = 392, QUADS = 8, TRIS = 224;

// packets rewritten this game frame and last (24-bit ranges), for the GPU
std::vector<std::pair<uint32_t, uint32_t>> g_building, g_shown;

struct XY { float x, y; };
XY xy_of(uint32_t w) { return {(float)(int16_t)(w & 0xFFFF), (float)(int16_t)(w >> 16)}; }
uint32_t pack_xy(float x, float y) {
    int ix = std::clamp((int)std::lround(x), -1023, 1023), iy = std::clamp((int)std::lround(y), -1023, 1023);
    return ((uint32_t)(uint16_t)(int16_t)ix) | ((uint32_t)(uint16_t)(int16_t)iy << 16);
}
int luma(uint32_t c) { return (int)(c & 0xFF) + (int)((c >> 8) & 0xFF) + (int)((c >> 16) & 0xFF); }

void rewrite(uint32_t g) {
    // the game's geometry: the brightest vertex is the lamp, the quads' furthest the glow's reach
    XY centre{0, 0};
    uint32_t ccol = 0;
    int best = -1;
    auto visit = [&](uint32_t cw, uint32_t xyw) {
        uint32_t col = cw & 0xFFFFFF;
        if (luma(col) > best) { best = luma(col); ccol = col; centre = xy_of(xyw); }
    };
    for (uint32_t q = 0; q < 6; q++) {
        uint32_t p = g + QUADS + 36 * q;
        for (uint32_t k = 0; k < 4; k++) visit(mem_r32(p + 4 + 8 * k), mem_r32(p + 8 + 8 * k));
    }
    // the glow's reach: the mean distance of the six spike tips (steadier than the furthest)
    float reach = 0;
    for (uint32_t q = 0; q < 6; q++) {
        XY v = xy_of(mem_r32(g + QUADS + 36 * q + 32));
        reach += std::hypot(v.x - centre.x, v.y - centre.y) / 6.0f;
    }
    if (best <= 0 || reach < 0.5f) return;
    float ry = reach * 0.6f;
    // a little softer than the spikes' core
    uint32_t r = ccol & 0xFF, gg = (ccol >> 8) & 0xFF, b = (ccol >> 16) & 0xFF;
    ccol = (r * 3 / 4) | ((gg * 3 / 4) << 8) | ((b * 3 / 4) << 16);
    static const bool red = [] { const char* e = dev_env("GT_LAMPS"); return e && atoi(e) == 2; }();   // debug: red glows
    if (red) ccol = 0x0000F0;
    float ws = (float)pgxp_ws_scale();
    float rx = ry * ws;   // the 3D picture is squeezed for 16:9 (the GTE): keep the glow round on screen
    uint32_t cxy = pack_xy(centre.x, centre.y);
    auto rim = [&](int s) {
        float a = (float)s * 6.2831853f / 18.0f;
        return pack_xy(centre.x + std::cos(a) * rx, centre.y + std::sin(a) * ry);
    };
    // quads: sectors 0-11 in pairs
    for (uint32_t q = 0; q < 6; q++) {
        uint32_t p = g + QUADS + 36 * q;
        int s = 2 * (int)q;
        mem_w32(p + 4, 0x3A000000u);   // Gouraud quad, semi-transparent (additive per the draw mode)
        mem_w32(p + 8, rim(s));
        mem_w32(p + 12, ccol);
        mem_w32(p + 16, cxy);
        mem_w32(p + 20, 0);
        mem_w32(p + 24, rim(s + 1));
        mem_w32(p + 28, 0);
        mem_w32(p + 32, rim(s + 2));
    }
    // triangles: sectors 12-17
    for (uint32_t t = 0; t < 6; t++) {
        uint32_t p = g + TRIS + 28 * t;
        int s = 12 + (int)t;
        mem_w32(p + 4, 0x32000000u | ccol);
        mem_w32(p + 8, cxy);
        mem_w32(p + 12, 0);
        mem_w32(p + 16, rim(s));
        mem_w32(p + 20, 0);
        mem_w32(p + 24, rim(s + 1));
    }
}

}  // namespace

// 0x800267B4 (view, objects, count): a section's lamp flares.
extern "C" void hook_lamp_flares(CPU* c, RecompFunc orig) {
    static const int mode = [] { const char* e = dev_env("GT_LAMPS"); return e ? atoi(e) : 1; }();   // 0: the game's flares
    static const bool log = dev_env("GT_LAMPLOG") != nullptr;
    uint32_t view = c->r[4];
    uint32_t from = mem_r32(view + 952);
    orig(c);
    uint32_t to = mem_r32(view + 952);
    if (to <= from || (to - from) % GROUP != 0 || (to - from) / GROUP > 64) return;
    for (uint32_t g = from; g < to; g += GROUP) {
        if (log) {
            static int n = 0;
            if (n++ < 6) {
                rt_log(0, "lamp group %08x:", g);
                for (uint32_t q = 0; q < 6; q++) {
                    uint32_t p = g + QUADS + 36 * q;
                    rt_log(0, "  quad %08x %08x %08x %08x %08x %08x %08x %08x", mem_r32(p + 4), mem_r32(p + 8), mem_r32(p + 12),
                           mem_r32(p + 16), mem_r32(p + 20), mem_r32(p + 24), mem_r32(p + 28), mem_r32(p + 32));
                }
                for (uint32_t t = 0; t < 6; t++) {
                    uint32_t p = g + TRIS + 28 * t;
                    rt_log(0, "  tri  %08x %08x %08x %08x %08x %08x", mem_r32(p + 4), mem_r32(p + 8), mem_r32(p + 12),
                           mem_r32(p + 16), mem_r32(p + 20), mem_r32(p + 24));
                }
            }
        }
        if (mode) {
            rewrite(g);
            g_building.push_back({(g + QUADS) & 0xFFFFFF, (g + GROUP) & 0xFFFFFF});
        }
    }
}

// A new game frame (hooks.cpp hook_prim_buffer).
void gt_lamps_commit() {
    g_shown = std::move(g_building);
    g_building.clear();
}

// A packet is one of the rewritten glows: -1 no, else the index of its centre vertex.
int gt_lamp_packet(uint32_t pkt) {
    pkt &= 0xFFFFFF;
    for (const auto* v : {&g_shown, &g_building})
        for (const auto& r : *v)
            if (pkt >= r.first && pkt < r.second) return pkt - r.first < TRIS - QUADS ? 1 : 0;
    return -1;
}
