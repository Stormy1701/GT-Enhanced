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
std::vector<P> pit_path(CPU* c) {
    std::vector<P> path;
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
    add(4, beg4, end4);
    return path;
}

uint32_t g_opened_for = 0;   // course table the walls were opened in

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
    for (uint32_t k = 0; k < n; k++) {
        if (dist(xz(k)) > 384) continue;
        int32_t y = r32(verts + 8 * k + 4);
        if (y > ground + 24) mem_w32(verts + 8 * k + 4, (uint32_t)(ground - 8));
    }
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
    static const bool log = getenv("GT_PITLOG") != nullptr;
    int opened = 0;
    for (int i = 0; i < ns; i++) {
        uint32_t sec = mem_r32(tab + 12 + 4 * (uint32_t)i);
        if (!ram(sec)) continue;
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
                for (double off : {0.0, -1.1, 1.1}) {
                    if (off != 0 && across < 0.55) continue;   // a wall along the lane stays
                    double ox = -lz / ll * off * 4096.0, oz = lx / ll * off * 4096.0;
                    if (crosses({path[j].x + ox, path[j].z + oz}, {path[j + 1].x + ox, path[j + 1].z + oz}, pa, pb)) { hit = true; leg = j; break; }
                }
            }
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
    rt_log(0, "pits: pit entry opened (%d walls)", opened);
}

// A new executable: GTMAIN loads its course again.
void gt_pits_exec() { g_opened_for = 0; }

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
// (0.40-0.60, by car) with two laps or more to go, or when its fuel will not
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
    static const bool log = getenv("GT_PITLOG") != nullptr;
    int state = mem_r8(car + 1696);
    double wear = custom_race_tyre_wear(i);
    if (state == 0) g_serviced[i] = false;
    if (state == 0 || state >= 3) g_requested[i] = state == 3 && g_requested[i];
    double per_lap = 0, fuel = custom_race_fuel(i, &per_lap);
    if (state == 0 && (wear >= 0 || fuel >= 0)) {
        // tyres: past the car's own limit (grip 60-40%), with two laps or more to go;
        // fuel: not enough left to finish, and less than one and a half laps' worth
        double limit = 0.40 + 0.05 * (double)((i * 7) % 5);
        int laps_done = (int16_t)mem_r16(car + 56), laps = custom_race_laps(), to_go = laps - laps_done;
        bool tyres = wear > limit && to_go >= 2;
        bool dry = fuel >= 0 && per_lap > 0.001 && fuel < per_lap * (to_go - 0.2) && fuel < per_lap * 1.5;
        if (tyres || dry) {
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
            rt_log(0, "pits: v%llu car %d state %d -> %d (speed %.1f m/s, e74 %d, slot %d)", (unsigned long long)(c->cycles / CYCLES_PER_FRAME), i, last[i], state,
                   (int32_t)mem_r32(car + 1724) / 4096.0, (int32_t)mem_r32(0x80093E74), (int8_t)mem_r8(car + 1695));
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

// After an opponent's driving: the tyre change. The game's own stop is a pause
// of about a second; the car is held on the brakes for BOX_TICKS (4 s, as the
// player's) from when it reaches its box.
void gt_pits_drive_after(uint32_t car) {
    int i = (int)((car - CAR_LIST - 40) / CAR_STRIDE);
    if (i <= 0 || i >= MAX_PIT_CARS) return;
    // in the pit lane on the way to its box (line 4 node at the car's grid slot):
    // brake to arrive there stopped (6 m/s^2), the game stops the car only at about walking pace
    if (g_requested[i] && mem_r8(car + 1696) == 2 && custom_race_active()) {
        uint32_t L = mem_r32(LINES), l4 = ram(L) ? mem_r32(L + 8 + 16) : 0;
        int slot = (int8_t)mem_r8(car + 1695), lap = r32(mem_r32(COURSE_TABLE));
        if (ram(l4) && slot >= 0 && slot < r32(l4) && lap > 0) {
            int32_t box = r32(l4 + 4 + 40 * (uint32_t)slot + 20), p = r32(car + 1804) % lap;
            if (p < box - lap / 2) p += lap;
            double dist = (box - p) / 65536.0, v = r32(car + 1724) / 4096.0;
            if (dist > -2 && v > 1.0 && v * v / (2 * 6.0) + 4 > dist) {
                mem_w16(car + 16, 0);
                mem_w16(car + 18, 0);
                mem_w16(car + 20, 4096);
                mem_w16(car + 22, 4096);
                mem_w16(car + 24, 4096);
            }
        }
    }
    if (g_hold[i] <= 0) return;
    if (!custom_race_active() || mem_r32(0x80093DBC) == 0) { g_hold[i] = 0; return; }
    // the crew's time runs once the car stands (the game calls it stopped from about 20 m out)
    static int s_roll[MAX_PIT_CARS];
    if (std::abs(r32(car + 1724)) < 4096 || ++s_roll[i] > 6 * 30) g_hold[i]--;
    if (g_hold[i] <= 0) s_roll[i] = 0;
    mem_w16(car + 16, 0);
    mem_w16(car + 18, 0);
    mem_w16(car + 20, 4096);
    mem_w16(car + 22, 4096);
    mem_w16(car + 24, 4096);
}

// 0x80054FAC (car): a pit request. The lap-end code makes one by itself (in
// an Arcade race: every car, for the last lap): the car then follows line 3,
// which ends in the pit entry before the finish. With the pits open that would
// take the field through the pit lane, so the game's own requests are dropped;
// only Custom Race's worn tyres send a car in (hook_car_pit).
extern "C" void hook_pit_request(CPU* c, RecompFunc orig) {
    if (!g_our_request && g_cfg.open_pits) {
        static const bool log = getenv("GT_PITLOG") != nullptr;
        if (log) rt_log(0, "pits: game's own pit request for car %08x dropped", c->r[4]);
        return;
    }
    orig(c);
}
