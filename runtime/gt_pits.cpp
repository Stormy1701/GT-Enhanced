// Pit lanes open, pit stops, and opponents that pit for tyres.
//
// The courses keep their pit lanes in Arcade races (and in every GT mode race
// but the one-car session), but close the entry with a "PIT" block. Track
// collision is per section (course table *(0x800BC1D8): +4 count, +12 section
// pointers): section +152 -> wall list {u32 count, then 8 bytes per wall:
// u32 vertex index a | b << 16, a vector}, vertex table at section +164 (8
// bytes each, the first word x | z << 16 as int16), relative to the section's
// base (+48 x, +56 z, masked to 0xFFF00000) in units of 256. 0x800241AC tests
// each wheel's move across every wall of the current, next and previous
// section; the nearest crossing is the hit.
//
// The game's own pit path is known: line 3 (*(0x800BF54C) +8 + 4 * 3, 40-byte
// nodes {?, x, z, ?, ?, progress, ...}, 1/4096 m) is a lap line that turns into
// the pit entry at its end, line 4 is the pit lane (its progress runs on past
// the lap). Once per course, every wall that this path crosses is collapsed to
// a point (both ends on vertex a), so it no longer stops anything; the block
// itself is still drawn. Walls along the lane are parallel to it and stay.
#include "rt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

bool gt_line_point(CPU* c, int line, int32_t prog, int32_t& x, int32_t& z);   // gt_ai.cpp

namespace {

constexpr uint32_t COURSE_TABLE = 0x800BC1D8, LINES = 0x800BF54C;

bool ram(uint32_t p) { return p >= 0x80010000u && p < 0x80200000u; }
int32_t r32(uint32_t a) { return (int32_t)mem_r32(a); }

const char* module() {
    const char* m = nullptr;
    dispatch_lookup(0x80010000u, &m);
    return m ? m : "";
}

struct P { double x, z; };

// segments p-q and a-b cross (proper or touching)
bool crosses(P p, P q, P a, P b) {
    auto cr = [](P o, P u, P v) { return (u.x - o.x) * (v.z - o.z) - (u.z - o.z) * (v.x - o.x); };
    double d1 = cr(a, b, p), d2 = cr(a, b, q), d3 = cr(p, q, a), d4 = cr(p, q, b);
    return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0));
}

// The pit path, line units (1/4096 m): line 3 from just before line 4
// starts to its end, then line 4, every 2 m through the game's own line
// interpolation (a chord between nodes would cut across corner walls; past
// the lap's end, where a lane crosses the finish line, gt_line_point follows
// the line's own nodes).
size_t g_lane_from = 0;   // pit_path(): index of the first line 4 sample
std::vector<P> pit_path(CPU* c) {
    std::vector<P> path;
    g_lane_from = 0;
    uint32_t L = mem_r32(LINES);
    if (!ram(L) || r32(L + 4) < 5) return path;
    uint32_t l3 = mem_r32(L + 8 + 12), l4 = mem_r32(L + 8 + 16);
    if (!ram(l3) || !ram(l4)) return path;
    int n3 = r32(l3), n4 = r32(l4);
    if (n3 < 2 || n4 < 2 || n3 > 128 || n4 > 128) return path;
    int32_t beg4 = r32(l4 + 4 + 20);
    int32_t end3 = r32(l3 + 4 + 40 * (uint32_t)(n3 - 1) + 20), end4 = r32(l4 + 4 + 40 * (uint32_t)(n4 - 1) + 20);
    const int32_t step = 2 * 65536;   // 2 m of progress
    auto add = [&](int line, int32_t from, int32_t to) {
        for (int32_t p = from; p <= to; p += step) {
            int32_t x, z;
            if (gt_line_point(c, line, p, x, z)) path.push_back({(double)x, (double)z});
        }
    };
    add(3, beg4 - 40 * 65536, end3);   // from 40 m before the lane begins
    g_lane_from = path.size();
    add(4, beg4, end4);
    return path;
}

uint32_t g_opened_for = 0;   // course table the walls were opened in

// The pit lane's level: the median floor (section bbox y min, +68 +32, 1/65536 m,
// y up) of the sections under line 4's box nodes. Another part of the course
// can pass under the lane (Special Stage Route 5); only sections within
// LEVEL_TOL of it are the lane's, for opening walls and for the lane walls.
double g_lane_y = 0;
bool g_lane_y_ok = false;
constexpr double LEVEL_TOL = 10.0 * 65536.0;   // SSR5: lane 0 m, the track beside it to -7 m, the road under it -17 m
void find_lane_level(uint32_t tab, int ns) {
    g_lane_y_ok = false;
    uint32_t L = mem_r32(LINES), l4 = ram(L) ? mem_r32(L + 8 + 16) : 0;
    int n4 = ram(l4) ? r32(l4) : 0;
    if (n4 < 3 || n4 > 128) return;
    std::vector<double> ys;
    for (int k = 1; k + 1 < n4; k++) {
        uint32_t nd = l4 + 4 + 40 * (uint32_t)k;
        double x = r32(nd + 4) * 16.0, z = r32(nd + 8) * 16.0;   // line units (1/4096 m) -> 1/65536 m
        for (int i = 0; i < ns; i++) {
            uint32_t sec = mem_r32(tab + 12 + 4 * (uint32_t)i), b = sec + 68;
            if (!ram(sec)) continue;
            double x0 = 1e300, x1 = -1e300, z0 = 1e300, z1 = -1e300;
            for (int c = 0; c < 4; c++) {
                double cx = r32(b + 8 * c), cz = r32(b + 8 * c + 4);
                x0 = std::min(x0, cx); x1 = std::max(x1, cx); z0 = std::min(z0, cz); z1 = std::max(z1, cz);
            }
            if (x >= x0 && x <= x1 && z >= z0 && z <= z1) ys.push_back(r32(b + 32));
        }
    }
    if (ys.empty()) return;
    std::sort(ys.begin(), ys.end());
    if (dev_env("GT_PITLOG")) {
        std::string l;
        for (double y : ys) { char t[16]; snprintf(t, sizeof t, " %.1f", y / 65536.0); l += t; }
        rt_log(0, "pits: floors under the boxes:%s", l.c_str());
    }
    g_lane_y = ys[ys.size() / 2];
    g_lane_y_ok = true;
}
bool lane_level(uint32_t sec) { return !g_lane_y_ok || std::fabs(r32(sec + 68 + 32) - g_lane_y) <= LEVEL_TOL; }

// The lane's own walls. Line 4's nodes are the pit boxes, on the lane's
// garage side. The game's collision walls block from one side only: a pit
// wall stops a car coming from the track but not one from the lane (it drives
// through onto the circuit), and some courses (High Speed Ring, Deep Forest)
// have no wall at the garage fronts at all (the closed lane never needed
// them), so a car could drive into and through the garages. Along the box
// legs, in pieces of up to 10 m, two-sided walls are added for cars in the
// lane: on the garage side at the real wall within 4 m, else 2.3 m beyond
// line 4 (a car's centre stops 1.4 m past the box line, its side at the
// garage mouth); on the track side at the real wall within 25 m (the pit
// wall). n = unit normal out of the lane; units 1/4096 m.
struct VWall { P a, b, n; P la{}, lb{}; double off = 0; bool track = false; };   // la-lb: the line 4 piece, off: its distance
std::vector<VWall> g_vwalls;
constexpr double VWALL_OFF = 2.3, CAR_HALF = 0.95;

// distance (1/4096 m) from m along unit u to the nearest wall crossed within `reach`, or -1
double ray_hit(P m, P u, double reach, const std::vector<std::pair<P, P>>& walls) {
    P q{m.x + u.x * reach, m.z + u.z * reach};
    double best = -1;
    for (const auto& w : walls) {
        if (!crosses(m, q, w.first, w.second)) continue;
        // where along the ray
        double ex = w.second.x - w.first.x, ez = w.second.z - w.first.z;
        double den = u.x * ez - u.z * ex;
        if (std::fabs(den) < 1e-9) continue;
        double t = ((w.first.x - m.x) * ez - (w.first.z - m.z) * ex) / den;
        if (t >= 0 && (best < 0 || t < best)) best = t;
    }
    return best;
}

void build_vwalls(CPU* c, const std::vector<std::pair<P, P>>& walls) {
    g_vwalls.clear();
    uint32_t L = mem_r32(LINES);
    if (!ram(L) || r32(L + 4) < 5) return;
    uint32_t l4 = mem_r32(L + 8 + 16);
    if (!ram(l4)) return;
    int n = r32(l4);
    if (n < 4 || n > 128) return;
    auto node = [&](int k) { uint32_t a = l4 + 4 + 40 * (uint32_t)k; return P{(double)r32(a + 4), (double)r32(a + 8)}; };
    static const bool log = dev_env("GT_PITLOG") != nullptr;
    int garage_added = 0, track_added = 0;
    for (int k = 1; k + 2 < n; k++) {   // the box legs (not the entry and exit legs)
        P a = node(k), b = node(k + 1);
        double dx = b.x - a.x, dz = b.z - a.z, l = std::hypot(dx, dz);
        if (l < 4096) continue;
        P g{-dz / l, dx / l};   // toward the garages: away from the racing line (line 0) at this node
        int32_t rx, rz;
        int32_t prog = r32(l4 + 4 + 40 * (uint32_t)k + 20);
        if (!gt_line_point(c, 0, prog, rx, rz)) continue;
        if ((rx - a.x) * g.x + (rz - a.z) * g.z > 0) { g.x = -g.x; g.z = -g.z; }
        P t{-g.x, -g.z};
        int pieces = std::max(1, (int)std::ceil(l / (10 * 4096.0)));
        for (int s = 0; s < pieces; s++) {
            P pa{a.x + dx * s / pieces, a.z + dz * s / pieces}, pb{a.x + dx * (s + 1) / pieces, a.z + dz * (s + 1) / pieces};
            P mid{(pa.x + pb.x) * 0.5, (pa.z + pb.z) * 0.5};
            double gd = ray_hit(mid, g, 4 * 4096.0, walls);
            double go = gd >= 0 ? gd : VWALL_OFF * 4096;
            g_vwalls.push_back({{pa.x + g.x * go, pa.z + g.z * go}, {pb.x + g.x * go, pb.z + g.z * go}, g, pa, pb, go, false});
            if (gd < 0) garage_added++;
            double td = ray_hit(mid, t, 25 * 4096.0, walls);
            if (td >= 3 * 4096.0) {
                g_vwalls.push_back({{pa.x + t.x * td, pa.z + t.z * td}, {pb.x + t.x * td, pb.z + t.z * td}, t, pa, pb, td, true});
                track_added++;
            }
        }
    }
    if (log) rt_log(0, "pits: lane walls: %d garage-front pieces where the course has none, %d pit wall pieces", garage_added, track_added);
}

// The block a wall belonged to is drawn from the same vertex table (8 bytes
// per vertex: x | z << 16 in 1/256 m from the section base, then the height,
// up, same units): every vertex within 1.5 m of the wall that stands above
// the ground there is lowered to just under the road, so the block folds flat
// out of sight while the road around it keeps its shape.
void flatten(uint32_t sec, uint32_t verts, uint32_t a, uint32_t b) {
    auto xz = [&](uint32_t k) { uint32_t w = mem_r32(verts + 8 * k); return P{(double)(int16_t)(w & 0xFFFF), (double)(int16_t)(w >> 16)}; };
    P pa = xz(a), pb = xz(b);
    int32_t ground = std::min(r32(verts + 8 * a + 4), r32(verts + 8 * b + 4));
    // the table's size: up to the next record the section points at
    uint32_t end = verts + 8 * 4096;
    for (uint32_t off = 140; off <= 176; off += 4) {
        uint32_t q = mem_r32(sec + off);
        if (q > verts && q < end) end = q;
    }
    uint32_t n = (end - verts) / 8;
    auto dist = [&](P p) {   // to segment a-b, 1/256 m
        double dx = pb.x - pa.x, dz = pb.z - pa.z, l2 = dx * dx + dz * dz;
        double t = l2 > 0 ? std::clamp(((p.x - pa.x) * dx + (p.z - pa.z) * dz) / l2, 0.0, 1.0) : 0.0;
        return std::hypot(p.x - (pa.x + t * dx), p.z - (pa.z + t * dz));
    };
    // Only what stands on the ground (another vertex at the same spot is at road
    // level): an overhead sign near the block (High Speed Ring's pit exit) keeps
    // its shape instead of a corner being pulled down into a shard.
    std::vector<uint32_t> lower;
    for (uint32_t k = 0; k < n; k++) {
        P p = xz(k);
        if (dist(p) > 384 || r32(verts + 8 * k + 4) <= ground + 24) continue;
        bool footed = false;
        for (uint32_t j = 0; j < n && !footed; j++) {
            if (j == k || r32(verts + 8 * j + 4) > ground + 24) continue;
            P q = xz(j);
            footed = std::fabs(q.x - p.x) <= 13 && std::fabs(q.z - p.z) <= 13;
        }
        if (footed) lower.push_back(k);
    }
    for (uint32_t k : lower) mem_w32(verts + 8 * k + 4, (uint32_t)(ground - 8));
}

}  // namespace

// Each frame the track is drawn (hooks.cpp): open the pit entry of a newly loaded course.
void gt_pits_frame(CPU* c) {
    if (!g_cfg.open_pits || strcmp(module(), "gtmain") != 0) return;
    uint32_t tab = mem_r32(COURSE_TABLE);
    if (!ram(tab)) return;
    int ns = (int)(mem_r32(tab + 4) & 0xFFFF);
    if (ns < 3 || ns > 1024) return;
    uint32_t s0 = mem_r32(tab + 12);
    if (!ram(s0)) return;
    // a course is identified by its table and its first section's start
    uint32_t key = tab ^ mem_r32(s0 + 24) * 2654435761u;
    if (key == g_opened_for) return;
    std::vector<P> path = pit_path(c);
    if (path.size() < 3) return;   // lines not built yet (or no pit lane)
    g_opened_for = key;
    static const bool log = dev_env("GT_PITLOG") != nullptr;
    // debug: GT_PITDUMP=<file>: every wall (W x0 z0 x1 z1 opened section) and the pit path (P x z), 1/4096 m
    static FILE* dump = [] { const char* e = dev_env("GT_PITDUMP"); return e ? fopen(e, "w") : nullptr; }();
    if (dump) {
        for (const P& p : path) fprintf(dump, "P %.0f %.0f\n", p.x, p.z);
        for (int line = 3; line <= 4; line++) {   // raw nodes: N<line> x z progress w0 w3 w4 w6..w9
            uint32_t ln = mem_r32(mem_r32(LINES) + 8 + 4 * (uint32_t)line);
            for (int k = 0; ram(ln) && k < r32(ln) && k < 128; k++) {
                uint32_t nd = ln + 4 + 40 * (uint32_t)k;
                fprintf(dump, "N%d %d %d %d | %08x %08x %08x %08x %08x %08x %08x\n", line, r32(nd + 4), r32(nd + 8), r32(nd + 20),
                        mem_r32(nd), mem_r32(nd + 12), mem_r32(nd + 16), mem_r32(nd + 24), mem_r32(nd + 28), mem_r32(nd + 32),
                        mem_r32(nd + 36));
            }
        }
        for (int line = 0; line < 7; line++)
            for (int32_t pr = 0;; pr += 4 * 65536) {
                int32_t x, z;
                if (pr > 400 * 65536 * 16 || !gt_line_point(c, line, pr, x, z)) break;
                fprintf(dump, "L%d %d %d\n", line, x, z);
                uint32_t L = mem_r32(LINES), ln = mem_r32(L + 8 + 4 * (uint32_t)line);
                if (!ram(ln)) break;
                int nn = r32(ln);
                if (nn < 2 || pr > r32(ln + 4 + 40 * (uint32_t)(nn - 1) + 20)) break;
            }
    }
    find_lane_level(tab, ns);
    if (log) rt_log(0, "pits: lane level %.1f m (%s)", g_lane_y / 65536.0, g_lane_y_ok ? "from the box nodes" : "unknown");
    int opened = 0;
    std::vector<std::pair<P, P>> standing;   // the walls left standing, for build_vwalls
    std::vector<std::pair<P, P>> opened_walls;
    // line 4's entry and exit legs (its first and last node pairs): a lane fenced off along
    // the track (Deep Forest) is opened along them, not just where the line crosses the fence
    std::vector<std::pair<P, P>> funnels;
    {
        uint32_t L4 = mem_r32(LINES), l4 = ram(L4) ? mem_r32(L4 + 8 + 16) : 0;
        int n4 = ram(l4) ? r32(l4) : 0;
        auto nd = [&](int k) { uint32_t q = l4 + 4 + 40 * (uint32_t)k; return P{(double)r32(q + 4), (double)r32(q + 8)}; };
        auto add_leg = [&](P a, P b) {   // a straight leg only (a long one follows the road's bends)
            if (std::hypot(b.x - a.x, b.z - a.z) <= 150 * 4096.0) funnels.push_back({a, b});
        };
        if (n4 >= 4 && n4 <= 128) {
            add_leg(nd(0), nd(1));
            add_leg(nd(n4 - 2), nd(n4 - 1));
        }
    }
    auto near_funnel = [&](P p) {
        for (const auto& f : funnels) {
            double dx = f.second.x - f.first.x, dz = f.second.z - f.first.z, l2 = dx * dx + dz * dz;
            double t = l2 > 0 ? std::clamp(((p.x - f.first.x) * dx + (p.z - f.first.z) * dz) / l2, 0.0, 1.0) : 0.0;
            if (t > 0.02 && t < 0.98 && std::hypot(p.x - f.first.x - t * dx, p.z - f.first.z - t * dz) < 8 * 4096.0) return true;   // 8 m: Trial Mountain's entry box
        }
        return false;
    };
    for (int i = 0; i < ns; i++) {
        uint32_t sec = mem_r32(tab + 12 + 4 * (uint32_t)i);
        if (!ram(sec)) continue;
        if (!lane_level(sec)) continue;   // another level of the course (a road passing under the lane)
        uint32_t walls = mem_r32(sec + 152), verts = mem_r32(sec + 164);
        if (!ram(walls) || !ram(verts)) continue;
        int nw = r32(walls);
        if (nw <= 0 || nw > 4096) continue;
        double bx = (double)(int32_t)(mem_r32(sec + 48) & 0xFFF00000u), bz = (double)(int32_t)(mem_r32(sec + 56) & 0xFFF00000u);
        auto vtx = [&](uint32_t k) {
            uint32_t w = mem_r32(verts + 8 * k);
            return P{(bx + (double)(int16_t)(w & 0xFFFF) * 256.0) / 16.0, (bz + (double)(int16_t)(w >> 16) * 256.0) / 16.0};
        };
        for (int k = 0; k < nw; k++) {
            uint32_t e = walls + 4 + 8 * (uint32_t)k, ab = mem_r32(e);
            uint32_t a = ab & 0xFFFF, b = ab >> 16;
            if (a == b) continue;
            P pa = vtx(a), pb = vtx(b);
            bool hit = false;
            size_t leg = 0;
            for (size_t j = 0; j + 1 < path.size() && !hit; j++) {
                // samples are 2 m apart: a longer leg is a jump in the line (lap wrap), not road
                double lx = path[j + 1].x - path[j].x, lz = path[j + 1].z - path[j].z, ll = std::hypot(lx, lz);
                if (ll > 6 * 4096.0 || ll < 1) continue;
                // the path itself, and a car's width either side of it (for walls that cut across the path)
                double wx = pb.x - pa.x, wz = pb.z - pa.z, wl = std::hypot(wx, wz);
                double across = wl > 0 ? std::fabs(lx * wz - lz * wx) / (ll * wl) : 0;   // sin of the angle between them
                // in the lane (line 4) the whole lane's width: a barrier closing it can
                // leave a gap only where line 4 runs (High Speed Ring's exit)
                static const double kOff[] = {0.0, -1.1, 1.1, -2.5, 2.5, -4, 4, -5.5, 5.5, -7, 7, -8.5, 8.5, -10, 10};
                int noff = j >= g_lane_from ? 15 : 3;
                for (int oi = 0; oi < noff; oi++) {
                    double off = kOff[oi];
                    if (off != 0 && std::fabs(off) < 2 && across < 0.55) continue;   // a wall along the lane stays
                    // across the lane's width: a barrier slanting over it (from ~17 deg), not a
                    // short cap like the pit wall's nose
                    if (std::fabs(off) >= 2 && (across < 0.3 || wl < 5 * 4096.0)) continue;
                    double ox = -lz / ll * off * 4096.0, oz = lx / ll * off * 4096.0;
                    if (crosses({path[j].x + ox, path[j].z + oz}, {path[j + 1].x + ox, path[j + 1].z + oz}, pa, pb)) { hit = true; leg = j; break; }
                }
            }
            if (!hit && near_funnel(pa) && near_funnel(pb)) hit = true, leg = 0;
            if (dump) fprintf(dump, "W %.0f %.0f %.0f %.0f %d %d %d %d\n", pa.x, pa.z, pb.x, pb.z, hit ? 1 : 0, i, r32(verts + 8 * a + 4),
                              r32(sec + 68 + 32));
            if (!hit) standing.push_back({pa, pb});
            else opened_walls.push_back({pa, pb});
            if (hit) {
                size_t j = leg;
                mem_w32(e, a | (a << 16));   // collapsed: no longer crossable
                opened++;
                flatten(sec, verts, a, b);
                if (log)
                    rt_log(0, "pits: opened wall %d of section %d (%.0f,%.0f)-(%.0f,%.0f) on path leg %zu", k, i, pa.x, pa.z,
                           pb.x, pb.z, j);
            }
        }
    }
    build_vwalls(c, standing);
    if (dump) {   // raised vertices near the opened walls, every section: X sec x z y (world, 1/4096 m; y 1/256 m)
        for (int i = 0; i < ns; i++) {
            uint32_t sec = mem_r32(tab + 12 + 4 * (uint32_t)i);
            if (!ram(sec)) continue;
            uint32_t verts = mem_r32(sec + 164);
            if (!ram(verts)) continue;
            uint32_t end = verts + 8 * 4096;
            for (uint32_t off = 140; off <= 176; off += 4) {
                uint32_t q = mem_r32(sec + off);
                if (q > verts && q < end) end = q;
            }
            double bx = (double)(int32_t)(mem_r32(sec + 48) & 0xFFF00000u), bz = (double)(int32_t)(mem_r32(sec + 56) & 0xFFF00000u);
            for (uint32_t k = 0; k < (end - verts) / 8; k++) {
                uint32_t w = mem_r32(verts + 8 * k);
                double x = (bx + (double)(int16_t)(w & 0xFFFF) * 256.0) / 16.0, z = (bz + (double)(int16_t)(w >> 16) * 256.0) / 16.0;
                for (const auto& o : opened_walls) {
                    double dx = o.second.x - o.first.x, dz = o.second.z - o.first.z, l2 = dx * dx + dz * dz;
                    double t = l2 > 0 ? std::clamp(((x - o.first.x) * dx + (z - o.first.z) * dz) / l2, 0.0, 1.0) : 0.0;
                    if (std::hypot(x - o.first.x - t * dx, z - o.first.z - t * dz) < 5 * 4096) {
                        fprintf(dump, "X %d %u %.0f %.0f %d\n", i, k, x, z, r32(verts + 8 * k + 4));
                        break;
                    }
                }
            }
        }
        for (const VWall& v : g_vwalls) fprintf(dump, "V %.0f %.0f %.0f %.0f\n", v.a.x, v.a.z, v.b.x, v.b.z);
        fflush(dump);
    }
    rt_log(0, "pits: pit entry opened (%d walls, %d garage walls added)", opened, (int)g_vwalls.size());
}

// A new executable: GTMAIN loads its course again.
void gt_pits_exec() { g_opened_for = 0; g_vwalls.clear(); }

// After each physics tick (gt_controls.cpp hook_car_dynamics): the lane's
// walls (build_vwalls). A car coming from the lane side whose side would pass
// one is put back against it, its velocity into the wall taken away and a
// little speed lost to the scrape.
void gt_pits_after_tick(uint32_t list, int n) {
    {   // debug: GT_CARPOS=1 logs every car's position and speed every 2 s of race
        static const bool cp = dev_env("GT_CARPOS") != nullptr;
        uint32_t clk = mem_r32(0x80093DBC);
        if (cp && clk % 6000 < 100 && strcmp(module(), "gtmain") == 0) {
            char b[512];
            int k = snprintf(b, sizeof b, "carpos clock %u:", clk);
            for (int i = 0; i < std::clamp(n, 0, 8) && k < 480; i++) {
                uint32_t car = list + 3380 * (uint32_t)i + 40;
                k += snprintf(b + k, sizeof b - k, " %d(%.0f,%.0f %.0f)", i, r32(car + 60) / 4096.0, r32(car + 64) / 4096.0, r32(car + 1724) / 4096.0);
            }
            rt_log(0, "%s", b);
        }
    }
    if (g_vwalls.empty() || !g_cfg.open_pits || strcmp(module(), "gtmain") != 0) return;
    n = std::clamp(n, 0, 8);
    static P prev[8];
    for (int i = 0; i < n; i++) {
        uint32_t car = list + 3380 * (uint32_t)i + 40;
        P p{(double)r32(car + 60), (double)r32(car + 64)}, was = prev[i];
        // a car on another level (the road under Special Stage Route 5's lane) is not in the lane
        if (g_lane_y_ok && std::fabs(r32(car + 2232) - g_lane_y) > LEVEL_TOL) { prev[i] = p; continue; }
        if (std::hypot(p.x - was.x, p.z - was.z) > 10 * 4096.0) was = p;   // a jump (restart, replay): no history
        for (const VWall& w : g_vwalls) {
            double dx = w.b.x - w.a.x, dz = w.b.z - w.a.z, l2 = dx * dx + dz * dz;
            double t = ((p.x - w.a.x) * dx + (p.z - w.a.z) * dz) / l2;
            if (t < 0 || t > 1) continue;
            double d = ((p.x - w.a.x) * w.n.x + (p.z - w.a.z) * w.n.z) / 4096.0;   // m beyond the wall line
            double d0 = ((was.x - w.a.x) * w.n.x + (was.z - w.a.z) * w.n.z) / 4096.0;
            if (d < -CAR_HALF || d > 8.0 || d0 > 0.5) continue;   // clear of it, or not coming from the lane
            double push = (d + CAR_HALF) * 4096.0;
            int32_t nx = (int32_t)std::lround(p.x - w.n.x * push), nz = (int32_t)std::lround(p.z - w.n.z * push);
            mem_w32(car + 60, (uint32_t)nx);
            mem_w32(car + 64, (uint32_t)nz);
            mem_w32(car + 2228, (uint32_t)(nx * 16));
            mem_w32(car + 2236, (uint32_t)(nz * 16));
            double vx = r32(car + 1712), vz = r32(car + 1716), vn = vx * w.n.x + vz * w.n.z;
            if (vn > 0) {
                // an impact (not a car sliding along it) costs some speed
                double k = vn > 0.5 * 4096 ? 0.97 : 1.0;
                mem_w32(car + 1712, (uint32_t)(int32_t)std::lround((vx - vn * w.n.x) * k));
                mem_w32(car + 1716, (uint32_t)(int32_t)std::lround((vz - vn * w.n.z) * k));
                if (k < 1) mem_w32(car + 1724, (uint32_t)(int32_t)std::lround(r32(car + 1724) * k));
            }
            p = {(double)nx, (double)nz};
        }
        prev[i] = p;
    }
}

// ---- opponents' pit stops (Custom Race with tyre wear) ----------------------------
//
// The game drives its own pit stops for a car whose pit state (car +1696, set
// by 0x80054DE8 (car, state)) leaves 0: 1 heads for the pit on line 3, 2 runs
// the pit line, 3 stands in the box (counted by wheels on the pit surface), 4
// leaves. 0x80055030 (car, ...) runs that per car; it only lets a car stop
// while the pit flag 0x800B6340 is set (the one-car session's), and with the
// flag the player's car entering the pits ends the race into the GT mode pit
// menu (0x800210A0). So the flag is set only around this call for an
// opponent. An opponent is sent in when its tyres pass its own wear threshold
// (0.30-0.46, by car; worn out = 0.50) with two laps or more to go, or when its fuel will not
// last to the finish; its tyres are new and its tank full once it stands in
// the box. Deterministic: replays repeat the stops.

extern "C" void gtmain_80054fac(CPU* c);
void events_freeze(CPU* c);
void events_thaw(CPU* c);
bool custom_race_active();
double custom_race_tyre_wear(int i);
void custom_race_new_tyres(int i);
int custom_race_laps();
double custom_race_fuel(int i, double* per_lap);
int custom_race_service_ticks(int i);

namespace {
constexpr uint32_t PIT_FLAG = 0x800B6340, PIT_WEAR = 0x80093E74, CAR_LIST = 0x800B6880, CAR_STRIDE = 3380;
// 0x80093E74: the game's own tyre-wear rate (endurance races only, else 0); its
// pit stops need it non-zero (the AI slows for its box, the stop happens).
constexpr uint32_t PIT_WEAR_ON = 1;
constexpr int MAX_PIT_CARS = 8;
bool g_serviced[MAX_PIT_CARS], g_requested[MAX_PIT_CARS];
bool g_our_request = false;   // request_pit is calling 0x80054FAC
int g_hold[MAX_PIT_CARS];      // physics ticks an opponent still stands in its box
bool g_leaving[MAX_PIT_CARS];  // its crew is done: pulling out of the box
bool g_gave_up[MAX_PIT_CARS];  // got stuck outside the lane's mouth: no more stops this race
int g_leave_wait[MAX_PIT_CARS];
constexpr int BOX_TICKS = 4 * 30;

// The game's own pit request (0x80054FAC (car)), as the lap-end code makes
// it: +1960 = 1, flag +58 0x08, state 1 (without them the handler cancels it).
void request_pit(CPU* c, uint32_t car) {
    uint32_t r[32];
    std::copy(c->r, c->r + 32, r);
    uint32_t hi = c->hi, lo = c->lo;
    uint64_t cyc = c->cycles;
    events_freeze(c);
    c->r[29] = (r[29] - 256) & ~7u;
    c->r[4] = car;
    g_our_request = true;
    gtmain_80054fac(c);
    g_our_request = false;
    std::copy(r, r + 32, c->r);
    c->hi = hi; c->lo = lo;
    c->cycles = cyc;
    events_thaw(c);
}
}  // namespace

// 0x80055030 (car, progress, last progress): a car's pit stop handling.
extern "C" void hook_car_pit(CPU* c, RecompFunc orig) {
    uint32_t car = c->r[4];
    int i = (int)((car - CAR_LIST - 40) / CAR_STRIDE);
    bool ours = g_cfg.open_pits && custom_race_active() && i > 0 && i < MAX_PIT_CARS &&
                (car - CAR_LIST - 40) % CAR_STRIDE == 0 && (int8_t)mem_r8(car + 1689) == 2;
    if (!ours) { orig(c); return; }
    static const bool log = dev_env("GT_PITLOG") != nullptr;
    int state = mem_r8(car + 1696);
    double wear = custom_race_tyre_wear(i);
    if (state == 0) g_serviced[i] = false;
    if (mem_r32(0x80093DBC) < 300) g_gave_up[i] = false;   // a new race
    if (state == 0 || state >= 3) g_requested[i] = state == 3 && g_requested[i];
    double per_lap = 0, fuel = custom_race_fuel(i, &per_lap);
    if (state == 0 && (wear >= 0 || fuel >= 0)) {
        // tyres: past the car's own limit (grip 70-54%), with two laps or more to go;
        // fuel: not enough left to finish, and less than one and a half laps' worth
        double limit = 0.30 + 0.04 * (double)((i * 7) % 5);
        int laps_done = (int16_t)mem_r16(car + 56), laps = custom_race_laps(), to_go = laps - laps_done;
        bool tyres = wear > limit && to_go >= 2;
        // debug: GT_PITFORCE=<lap> sends every opponent in on that lap (testing the stops at full grip)
        static const int force = dev_env("GT_PITFORCE") ? atoi(dev_env("GT_PITFORCE")) : 0;
        static bool forced[MAX_PIT_CARS];
        if (force && laps_done + 1 == force && !forced[i]) tyres = forced[i] = true;
        bool dry = fuel >= 0 && per_lap > 0.001 && fuel < per_lap * (to_go - 0.2) && fuel < per_lap * 1.5;
        if ((tyres || dry) && !g_gave_up[i]) {
            request_pit(c, car);
            g_requested[i] = true;
            if (log) rt_log(0, "pits: car %d in for %s (wear %.2f, fuel %.2f / %.3f a lap, lap %d of %d)", i, tyres ? "tyres" : "fuel",
                            wear, fuel, per_lap, laps_done + 1, laps);
        }
    }
    if (log && state == 1) {
        uint32_t L = mem_r32(LINES), l4 = mem_r32(L + 8 + 16);
        int32_t beg4 = r32(l4 + 4 + 20), lap = r32(mem_r32(COURSE_TABLE));
        int32_t p1 = (int32_t)c->r[5], p0 = (int32_t)c->r[6];
        if (lap > 0 && (p1 % lap) >= beg4 - 2000000 && (p1 % lap) <= beg4 + 2000000)
            rt_log(0, "pits: car %d st1 p %d->%d beg4 %d f58 %02x laps %d/%d racelaps %d 1689=%d", i, p0, p1, beg4, mem_r8(car + 58),
                   (int16_t)mem_r16(car + 56), (int)mem_r16(0x800B637C), custom_race_laps(), (int8_t)mem_r8(car + 1689));
    }
    // on the way in: keep the request standing (the car's flag byte is reset on the way round)
    if (g_requested[i] && mem_r8(car + 1696) >= 1 && mem_r8(car + 1696) <= 2) {
        mem_w8(car + 58, mem_r8(car + 58) | 0x08);
        mem_w8(car + 1960, 1);
    }
    uint8_t keep = (uint8_t)mem_r8(PIT_FLAG);
    uint32_t keep_w = mem_r32(PIT_WEAR);
    mem_w8(PIT_FLAG, 1);
    if (!keep_w) mem_w32(PIT_WEAR, PIT_WEAR_ON);
    orig(c);
    mem_w8(PIT_FLAG, keep);
    mem_w32(PIT_WEAR, keep_w);
    state = mem_r8(car + 1696);
    if (state == 3 && !g_serviced[i]) {
        g_serviced[i] = true;
        g_hold[i] = std::max(BOX_TICKS / 2, custom_race_service_ticks(i));   // as long as the player's crew takes
        custom_race_new_tyres(i);
        mem_w8(car + 1960, 0);   // served: the way out returns to racing (else it asks again)
        if (log) rt_log(0, "pits: car %d fitted new tyres", i);
    }
    if (log) {
        static int last[MAX_PIT_CARS];
        if (state != last[i])
            rt_log(0, "pits: v%llu car %d state %d -> %d (speed %.1f m/s, e74 %d, slot %d, at %.1f,%.1f m)", (unsigned long long)(c->cycles / CYCLES_PER_FRAME), i, last[i], state,
                   (int32_t)mem_r32(car + 1724) / 4096.0, (int32_t)mem_r32(0x80093E74), (int8_t)mem_r8(car + 1695),
                   r32(car + 60) / 4096.0, r32(car + 64) / 4096.0);
        last[i] = state;
    }
}

// Around an opponent's driving (gt_ai.cpp hook_ai_drive) while it is on a pit
// run: the game's pit-lane driving (slow for the box) also needs the wear rate.
uint32_t gt_pits_drive_enter(uint32_t car) {
    uint32_t keep = mem_r32(PIT_WEAR);
    if (!g_cfg.open_pits || !custom_race_active() || keep) return keep;
    int st = mem_r8(car + 1696);
    if (st >= 1 && st <= 4) mem_w32(PIT_WEAR, PIT_WEAR_ON);
    return keep;
}
void gt_pits_drive_leave(uint32_t keep) { mem_w32(PIT_WEAR, keep); }

// The game's own pit-lane driving runs the lane at ~100 km/h and calls a car
// stopped from about 20 m out at up to 28 m/s, so opponents overshot their
// box and stood mid-lane. Now, for an opponent sent in (or standing for its
// crew), the speed is set right before each physics tick (anything written
// after its AI driver was overridden before the tick): the pit speed limit in
// the lane, a braking curve (4 m/s^2) that ends at its box, the hold while the
// crew works (counted once it stands), the limit again on the way out. Its
// steering target is its box (gt_pits_box_aim, gt_ai.cpp hook_ai_target).
void gt_pits_drive_after(uint32_t) {}

namespace {
constexpr double AI_PIT_SPEED = 60.0 / 3.6, AI_PIT_DECEL = 4.0;
// box progress distance (m, + = still ahead) and the box node of an opponent; false if none
double g_to_lane = 0;   // box_of: metres to the lane's start (line 4's first node), + = still ahead
bool box_of(uint32_t car, double& dist, int32_t& bx, int32_t& bz, int32_t& nx, int32_t& nz, bool& in_lane) {
    uint32_t L = mem_r32(LINES), l4 = ram(L) ? mem_r32(L + 8 + 16) : 0;
    int slot = (int8_t)mem_r8(car + 1695), lap = r32(mem_r32(COURSE_TABLE));
    if (!ram(l4) || lap <= 0) return false;
    int n = r32(l4);
    if (slot < 0 || slot >= n || n < 2 || n > 128) return false;
    uint32_t nd = l4 + 4 + 40 * (uint32_t)slot, nn = l4 + 4 + 40 * (uint32_t)std::min(slot + 1, n - 1);
    int32_t box = r32(nd + 20), beg = r32(l4 + 4 + 20), end = r32(l4 + 4 + 40 * (uint32_t)(n - 1) + 20);
    int64_t p = r32(car + 1804) % lap;
    if (p < 0) p += lap;
    if (p < beg - lap / 2) p += lap;   // the lane runs on past the lap's end
    dist = (double)(box - p) / 65536.0;
    in_lane = p >= beg && p <= end;
    g_to_lane = (double)(beg - p) / 65536.0;
    bx = r32(nd + 4); bz = r32(nd + 8);
    nx = r32(nn + 4); nz = r32(nn + 8);
    return true;
}
}  // namespace

// The point an opponent on its way into its box steers for (1/4096 m), from
// 20 m out (past the box before it, where a car may stand): the box, then (the last few metres) on along the lane so the car
// arrives straight.
// Elsewhere along the boxes (on the way in, and out again) it steers for the
// lane's middle: line 4 15 m ahead, 5 m over toward the track (the game's own
// pit-lane steering hugs the pit wall on some courses).
bool gt_pits_box_aim(CPU* c, uint32_t car, int32_t& x, int32_t& z) {
    int i = (int)((car - CAR_LIST - 40) / CAR_STRIDE);
    if (!g_cfg.open_pits || !custom_race_active() || i <= 0 || i >= MAX_PIT_CARS || (car - CAR_LIST - 40) % CAR_STRIDE) return false;
    int st = mem_r8(car + 1696);
    bool going_in = (g_requested[i] && st == 2) || g_hold[i] > 0;
    if (!going_in && st != 4) return false;
    double dist;
    int32_t bx, bz, nx, nz;
    bool lane;
    if (!box_of(car, dist, bx, bz, nx, nz, lane) || !lane) return false;
    if (!going_in || dist > 20 || dist < -4) {
        uint32_t l4 = mem_r32(mem_r32(LINES) + 8 + 16);
        int n = r32(l4), lap = r32(mem_r32(COURSE_TABLE));
        if (n < 4 || lap <= 0) return false;
        int32_t p0 = r32(l4 + 4 + 40 * 1 + 20), p1 = r32(l4 + 4 + 40 * (uint32_t)(n - 2) + 20);
        int64_t p = r32(car + 1804) % lap;
        if (p < 0) p += lap;
        if (p < r32(l4 + 4 + 20) - lap / 2) p += lap;
        if (p < p0 || p > p1) {
            // the entry and exit legs: along line 4's own chord (the game's steering stays out
            // on the track too long, into a fence that only opens along the line)
            int k = p < p0 ? 0 : n - 2;
            uint32_t a = l4 + 4 + 40 * (uint32_t)k, b = a + 40;
            int32_t pa = r32(a + 20), pb = r32(b + 20);
            if (pb <= pa || p > pb) return false;
            if (std::hypot((double)(r32(b + 4) - r32(a + 4)), (double)(r32(b + 8) - r32(a + 8))) > 150 * 4096.0) return false;
            double f = std::clamp((double)(p + 15 * 65536 - pa) / (double)(pb - pa), 0.0, 1.0);
            if (k == 0 && f >= 1.0) f = 1.0;
            x = (int32_t)std::lround(r32(a + 4) + (r32(b + 4) - r32(a + 4)) * f);
            z = (int32_t)std::lround(r32(a + 8) + (r32(b + 8) - r32(a + 8)) * f);
            return true;
        }
        int32_t ax, az, fx, fz, rx, rz;
        int32_t q = (int32_t)std::min<int64_t>(p + 15 * 65536, p1);
        // line 4 from its own nodes (piecewise straight between boxes): the game's
        // interpolation of it jumps to another place on some courses (Deep Forest)
        {
            int k = 0;
            while (k + 2 < n && r32(l4 + 4 + 40 * (uint32_t)(k + 1) + 20) <= q) k++;
            uint32_t a = l4 + 4 + 40 * (uint32_t)k, b = a + 40;
            int32_t pa = r32(a + 20), pb = r32(b + 20);
            if (pb <= pa) return false;
            double f = std::clamp((double)(q - pa) / (double)(pb - pa), 0.0, 1.0);
            ax = (int32_t)std::lround(r32(a + 4) + (r32(b + 4) - r32(a + 4)) * f);
            az = (int32_t)std::lround(r32(a + 8) + (r32(b + 8) - r32(a + 8)) * f);
            fx = ax + (r32(b + 4) - r32(a + 4));
            fz = az + (r32(b + 8) - r32(a + 8));
        }
        if (!gt_line_point(c, 0, q, rx, rz)) return false;
        double dx = fx - ax, dz = fz - az, l = std::hypot(dx, dz);
        if (l < 1) return false;
        double ox = -dz / l, oz = dx / l;
        if ((rx - ax) * ox + (rz - az) * oz < 0) { ox = -ox; oz = -oz; }   // toward the track
        // the offset eases in after the entry leg and out before the exit leg (a jump in the target spins a car)
        double ramp = std::clamp((double)(p - p0) / (30.0 * 65536), 0.0, 1.0) * std::clamp((double)(p1 - p) / (30.0 * 65536), 0.0, 1.0);
        // the lane's middle: half way to its track-side wall there (SSR5's is only ~8 m off the boxes), at most 5 m
        double mid = 5.0;
        for (const VWall& w : g_vwalls) {
            if (!w.track) continue;
            double lx = w.lb.x - w.la.x, lz = w.lb.z - w.la.z, l2 = lx * lx + lz * lz;
            double t = l2 > 0 ? ((ax - w.la.x) * lx + (az - w.la.z) * lz) / l2 : -1;
            if (t >= 0 && t <= 1) mid = std::min(mid, w.off / 4096.0 * 0.5);
        }
        x = ax + (int32_t)std::lround(ox * mid * 4096 * ramp);
        z = az + (int32_t)std::lround(oz * mid * 4096 * ramp);
        static const bool log = dev_env("GT_PITLOG") != nullptr;
        if (log && mem_r32(0x80093DBC) % 900 < 10)
            rt_log(0, "pits: car %d lane aim %.1f,%.1f (line 4 %.1f,%.1f) from %.1f,%.1f", i, x / 4096.0, z / 4096.0, ax / 4096.0, az / 4096.0,
                   r32(car + 60) / 4096.0, r32(car + 64) / 4096.0);
        return true;
    }
    double dx = nx - bx, dz = nz - bz, l = std::hypot(dx, dz);
    double ahead = std::max(0.0, 8.0 - std::max(0.0, dist)) * 4096.0;   // the last 8 m: a point past the box
    x = bx + (int32_t)(l > 1 ? dx / l * ahead : 0);
    z = bz + (int32_t)(l > 1 ? dz / l * ahead : 0);
    return true;
}

// Before each physics tick (gt_controls.cpp hook_car_dynamics).
void gt_pits_before_tick(CPU*, uint32_t list, int n) {
    if (!g_cfg.open_pits || !custom_race_active()) return;
    uint32_t clk = mem_r32(0x80093DBC);
    if (clk == 0) { for (int& h : g_hold) h = 0; return; }
    n = std::clamp(n, 0, MAX_PIT_CARS);
    static const bool log = dev_env("GT_PITLOG") != nullptr;
    for (int i = 1; i < n; i++) {
        uint32_t car = list + CAR_STRIDE * (uint32_t)i + 40;
        if ((int8_t)mem_r8(car + 1689) != 2) continue;
        int st = mem_r8(car + 1696);
        double dist;
        int32_t bx, bz, nx, nz;
        bool lane;
        if (!box_of(car, dist, bx, bz, nx, nz, lane)) continue;
        double v = r32(car + 1724) / 4096.0, cap = 1e9;
        // worn tyres: a little slower in the lane (55% grip: ~50 km/h), where Deep Forest's lane bends
        double custom_race_grip(int);
        double g = custom_race_grip(i), pit_speed = AI_PIT_SPEED * std::min(1.0, std::sqrt(std::max(0.3, g) / 0.8));
        bool going_in = (g_requested[i] && st == 2) || g_hold[i] > 0;
        if (lane && st >= 2 && st <= 4) cap = pit_speed;   // on the pit line (state 1 is still out on the track)
        // on the way in: down to the pit speed by the lane's start (6 m/s^2), so it can turn in
        if (g_requested[i] && (st == 1 || st == 2) && g_to_lane > 0 && g_to_lane < 120)
            cap = std::min(cap, std::sqrt(pit_speed * pit_speed + 2 * 6.0 * g_to_lane));
        if (going_in && dist > -4) {
            cap = std::min(cap, std::sqrt(2 * AI_PIT_DECEL * std::max(0.0, dist - 0.6)));
            if (g_hold[i] > 0 && v < 1.0 && dist < 10) {   // standing at (or beside) the box: the crew at work
                if (--g_hold[i] == 0) {
                    g_leaving[i] = true;
                    g_leave_wait[i] = 0;
                    if (log) rt_log(0, "pits: car %d leaves its box", i);
                }
                cap = g_hold[i] > 0 ? 0 : AI_PIT_SPEED;
            }
            // at the box but the game never called it stopped (state 3): give up after 3 s
            static int s_wait[MAX_PIT_CARS];
            if (g_hold[i] <= 0 && v < 1.0 && dist < 2) {
                if (++s_wait[i] > 90) { g_requested[i] = false; s_wait[i] = 0; cap = AI_PIT_SPEED; }
            } else {
                s_wait[i] = 0;
            }
        } else if (g_hold[i] > 0) {   // past its box somehow: serve it where it stands
            cap = 0;
            if (v < 1.0) g_hold[i]--;
        }
        static const int trace = dev_env("GT_PITTRACE") ? atoi(dev_env("GT_PITTRACE")) : -1;   // debug: one car per tick
        if (i == trace && lane)
            rt_log(0, "pits: trace car %d st %d box %.1f v %.1f cap %.1f at %.1f,%.1f fwd %d,%d steer %d gas %d brake %d", i, st, dist, v,
                   cap, r32(car + 60) / 4096.0, r32(car + 64) / 4096.0, (int16_t)mem_r16(car + 72), (int16_t)mem_r16(car + 74),
                   (int16_t)mem_r16(car + 14), mem_r16(car + 16), mem_r16(car + 20));
        // stuck on the way in (it missed the lane's mouth and stands against a wall): it
        // gives the stop up and races on
        static int s_stuck[MAX_PIT_CARS];
        bool alone = true;   // not queuing behind another car
        for (int k = 0; k < n && alone; k++) {
            uint32_t o = list + CAR_STRIDE * (uint32_t)k + 40;
            alone = k == i || std::hypot((r32(o + 60) - r32(car + 60)) / 4096.0, (r32(o + 64) - r32(car + 64)) / 4096.0) > 12;
        }
        if (g_requested[i] && st == 2 && g_hold[i] <= 0 && v < 0.8 && dist > 30 && alone) {
            // wedged against one of the lane's walls (inside the lane): eased 1.2 m off it, still
            if (s_stuck[i] + 1 > 3 * 30) {
                bool eased = false;
                for (const VWall& w : g_vwalls) {
                    P p{(double)r32(car + 60), (double)r32(car + 64)};
                    double dx = w.b.x - w.a.x, dz = w.b.z - w.a.z, l2 = dx * dx + dz * dz;
                    double t = l2 > 0 ? ((p.x - w.a.x) * dx + (p.z - w.a.z) * dz) / l2 : -1;
                    double d = ((p.x - w.a.x) * w.n.x + (p.z - w.a.z) * w.n.z) / 4096.0;
                    if (t < 0 || t > 1 || d < -2.5 || d > 0.5) continue;
                    int32_t nx = (int32_t)std::lround(p.x - w.n.x * 1.2 * 4096), nz = (int32_t)std::lround(p.z - w.n.z * 1.2 * 4096);
                    mem_w32(car + 60, (uint32_t)nx); mem_w32(car + 64, (uint32_t)nz);
                    mem_w32(car + 2228, (uint32_t)(nx * 16)); mem_w32(car + 2236, (uint32_t)(nz * 16));
                    mem_w32(car + 1712, 0); mem_w32(car + 1716, 0); mem_w32(car + 1724, 0);
                    eased = true;
                    break;
                }
                if (eased) {
                    s_stuck[i] = 0;
                    if (log) rt_log(0, "pits: car %d eased off a lane wall", i);
                    continue;
                }
            }
            if (++s_stuck[i] > 6 * 30) {
                g_gave_up[i] = true;
                g_requested[i] = false;
                mem_w8(car + 1696, 0);
                mem_w8(car + 1960, 0);
                mem_w8(car + 58, mem_r8(car + 58) & ~0x08);
                s_stuck[i] = 0;
                if (log) rt_log(0, "pits: car %d stuck on its way in, stop given up", i);
                continue;
            }
        } else {
            s_stuck[i] = 0;
        }
        if (log && clk % 1500 < 100 && going_in)
            rt_log(0, "pits: car %d box %.1f m, %.1f m/s (cap %.1f), at %.1f,%.1f, hold %d", i, dist, v, cap, r32(car + 60) / 4096.0,
                   r32(car + 64) / 4096.0, g_hold[i]);
        // the lane needs only gentle steering: the game's steering winds up to full lock as a
        // car on worn tyres answers slowly, and it spins (Deep Forest); turning into the box is slow
        if (lane && st >= 2 && st <= 4) {
            int lim = v > 8.0 ? 160 : 400, st14 = (int16_t)mem_r16(car + 14);
            if (std::abs(st14) > lim) mem_w16(car + 14, (uint32_t)(int16_t)std::clamp(st14, -lim, lim));
            // and a gentler throttle while it turns: power on worn rear tyres turns the car round
            if (std::abs(st14) > 80)
                for (uint32_t o : {16u, 18u})
                    if (mem_r16(car + o) > 2660) mem_w16(car + o, 2660);
        }
        // pulling out of its box: wait while a car comes down the lane behind it (within 40 m,
        // moving), up to 8 s; contact in the lane spun cars on worn tyres
        if (g_leaving[i]) {
            if (st == 0 || dist < -10 || !lane) g_leaving[i] = false;
            else if (v < 4.0 && g_leave_wait[i] < 8 * 30) {
                int lap = r32(mem_r32(COURSE_TABLE));
                bool traffic = false;
                for (int k = 0; k < n && !traffic; k++) {
                    if (k == i) continue;
                    uint32_t o = list + CAR_STRIDE * (uint32_t)k + 40;
                    int64_t d = (int64_t)r32(car + 1804) - r32(o + 1804);
                    if (lap > 0) { d %= lap; if (d > lap / 2) d -= lap; if (d < -lap / 2) d += lap; }
                    double behind = d / 65536.0, ov = r32(o + 1724) / 4096.0;
                    double ox = (r32(o + 60) - r32(car + 60)) / 4096.0, oz = (r32(o + 64) - r32(car + 64)) / 4096.0;
                    traffic = behind > 0 && behind < 40 && ov > 2.0 && std::hypot(ox, oz) < 45;
                }
                if (traffic) { cap = 0; g_leave_wait[i]++; }
            }
        }
        if (v > cap + 0.3) {
            int b = std::clamp((int)((v - cap) * 1500.0), 900, 4096);
            if (cap <= 0.01) b = 4096;
            mem_w16(car + 16, 0);
            mem_w16(car + 18, 0);
            mem_w16(car + 20, (uint32_t)b);
            mem_w16(car + 22, (uint32_t)b);
            mem_w16(car + 24, (uint32_t)b);
        } else if (cap <= 0.01) {
            mem_w16(car + 16, 0);
            mem_w16(car + 18, 0);
            mem_w16(car + 20, 4096);
            mem_w16(car + 22, 4096);
            mem_w16(car + 24, 4096);
        } else if (v > cap - 1.0) {
            mem_w16(car + 16, mem_r16(car + 16) / 3);
            mem_w16(car + 18, mem_r16(car + 18) / 3);
        }
    }
}

// 0x80054FAC (car): a pit request. The lap-end code makes one by itself (in
// an Arcade race: every car, for the last lap): the car then follows line 3,
// which ends in the pit entry before the finish. With the pits open that would
// take the field through the pit lane, so the game's own requests are dropped;
// only Custom Race's worn tyres send a car in (hook_car_pit).
extern "C" void hook_pit_request(CPU* c, RecompFunc orig) {
    if (!g_our_request && g_cfg.open_pits) {
        static const bool log = dev_env("GT_PITLOG") != nullptr;
        if (log) rt_log(0, "pits: game's own pit request for car %08x dropped", c->r[4]);
        return;
    }
    orig(c);
}
