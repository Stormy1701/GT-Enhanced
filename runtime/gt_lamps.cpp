// Street-lamp glows on the night courses, round and steady.
//
// GTMAIN 0x800267B4 (view, objects, count) draws a section's lamp flares (the
// only courses with any are the night ones: Special Stage Route 5 / 11,
// Clubman Stage Route 5), and 0x8002EB6C the same for course objects' lights.
// For every lamp in view it projects the lamp and writes 392 bytes into the
// packet arena (view +952, objects +928, advanced as it goes):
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
#include "pgxp.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>
#include <vector>

namespace {

constexpr uint32_t GROUP = 392, QUADS = 8, TRIS = 224;

// A rewritten glow: its packets (24-bit range) and the lamp's projection,
// taken when the game wrote it (by the GPU the pixel may hold other points).
struct Glow { uint32_t lo, hi; float cx, cy, rx, ry; PgxpVert c; bool has; };
// rewritten this game frame and last, for the GPU
std::vector<Glow> g_building, g_shown;

struct XY { float x, y; };
XY xy_of(uint32_t w) { return {(float)(int16_t)(w & 0xFFFF), (float)(int16_t)(w >> 16)}; }
uint32_t pack_xy(float x, float y) {
    int ix = std::clamp((int)std::lround(x), -1023, 1023), iy = std::clamp((int)std::lround(y), -1023, 1023);
    return ((uint32_t)(uint16_t)(int16_t)ix) | ((uint32_t)(uint16_t)(int16_t)iy << 16);
}
int luma(uint32_t c) { return (int)(c & 0xFF) + (int)((c >> 8) & 0xFF) + (int)((c >> 16) & 0xFF); }

// The lamp's projection: the packet word the game stored it into, else the
// latest point projected onto its pixel (the game has just projected it).
bool lamp_projection(uint32_t g, uint32_t cxy, PgxpVert* out) {
    for (uint32_t q = 0; q < 6; q++)
        for (uint32_t k = 0; k < 4; k++) {
            uint32_t a = g + QUADS + 36 * q + 8 + 8 * k;
            if (mem_r32(a) == cxy && pgxp_addr_lookup(a, cxy, out) && out->valid) return true;
        }
    PgxpVert v = pgxp_lookup_value(cxy);
    float x = (float)(int16_t)(cxy & 0xFFFF), y = (float)(int16_t)(cxy >> 16);
    if (v.gte && v.valid && std::fabs(v.x - x) < v.tol && std::fabs(v.y - y) < v.tol) { *out = v; return true; }
    return false;
}

bool rewrite(uint32_t g, Glow& out) {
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
    if (best <= 0) return false;
    // A distant lamp's tips round onto its own pixel: it was left as the
    // game's star, which drew as a white triangle in HD. Every lamp becomes a
    // glow, at least a pixel across.
    reach = std::max(reach, 0.75f);
    uint32_t cxy = pack_xy(centre.x, centre.y);
    out.has = lamp_projection(g, cxy, &out.c);
    float ry = reach * 0.6f;
    // a little softer than the spikes' core
    uint32_t r = ccol & 0xFF, gg = (ccol >> 8) & 0xFF, b = (ccol >> 16) & 0xFF;
    ccol = (r * 3 / 4) | ((gg * 3 / 4) << 8) | ((b * 3 / 4) << 16);
    static const bool red = [] { const char* e = dev_env("GT_LAMPS"); return e && atoi(e) == 2; }();   // debug: red glows
    if (red) ccol = 0x0000F0;
    float ws = (float)pgxp_ws_scale();
    float rx = ry * ws;   // the 3D picture is squeezed for 16:9 (the GTE): keep the glow round on screen
    out.cx = centre.x; out.cy = centre.y; out.rx = rx; out.ry = ry;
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
    return true;
}

}  // namespace

// A flare drawer's packets, at the view's arena pointer `arena`.
static void flares(CPU* c, RecompFunc orig, uint32_t arena) {
    static const int mode = [] { const char* e = dev_env("GT_LAMPS"); return e ? atoi(e) : 1; }();   // 0: the game's flares
    static const bool log = dev_env("GT_LAMPLOG") != nullptr;
    uint32_t view = c->r[4];
    uint32_t from = mem_r32(view + arena);
    orig(c);
    uint32_t to = mem_r32(view + arena);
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
        Glow gl{(g + QUADS) & 0xFFFFFF, (g + GROUP) & 0xFFFFFF, 0, 0, 0, 0, {}, false};
        if (mode && rewrite(g, gl)) g_building.push_back(gl);
    }
}

// 0x800267B4 (view, objects, count): a section's lamp flares.
extern "C" void hook_lamp_flares(CPU* c, RecompFunc orig) { flares(c, orig, 952); }

// 0x8002EB6C (view, objects, count): the lights on course objects (gantries,
// sign lamps), from 0x8002F254. The same 392-byte flares, into view +928;
// left as the game's stars they showed as white triangles in the distance.
extern "C" void hook_object_flares(CPU* c, RecompFunc orig) { flares(c, orig, 928); }

// A new game frame (hooks.cpp hook_prim_buffer).
void gt_lamps_commit() {
    g_shown = std::move(g_building);
    g_building.clear();
}

// A packet is one of the rewritten glows: false no, else its corners'
// positions (fx, fy: screen, plus off) and depth, laid out from the lamp
// exactly. The packets hold them rounded to whole pixels, which made the
// small distant glows ragged stars.
bool gt_lamp_vertices(uint32_t pkt, int verts, float offx, float offy, float* fx, float* fy, float* w, bool* precise) {
    pkt &= 0xFFFFFF;
    for (const auto* v : {&g_building, &g_shown})
        for (const auto& r : *v) {
            if (pkt < r.lo || pkt >= r.hi) continue;
            uint32_t off = pkt - r.lo;
            int sec[4];   // the corners' rim sectors, -1 the centre
            if (off < TRIS - QUADS) {
                if (verts != 4) return false;
                int s0 = 2 * (int)(off / 36);
                sec[0] = s0; sec[1] = -1; sec[2] = s0 + 1; sec[3] = s0 + 2;
            } else {
                if (verts != 3) return false;
                int s0 = 12 + (int)((off - (TRIS - QUADS)) / 28);
                sec[0] = -1; sec[1] = s0; sec[2] = s0 + 1;
            }
            float cx = r.has ? r.c.x : r.cx, cy = r.has ? r.c.y : r.cy;
            for (int i = 0; i < verts; i++) {
                float a = (float)sec[i] * 6.2831853f / 18.0f;
                fx[i] = cx + offx + (sec[i] < 0 ? 0.0f : std::cos(a) * r.rx);
                fy[i] = cy + offy + (sec[i] < 0 ? 0.0f : std::sin(a) * r.ry);
                w[i] = r.has ? r.c.w : 1.0f;
                precise[i] = true;   // without the lamp's depth: flat, as the game's own 2D corners
            }
            return true;
        }
    return false;
}
