// Opponent driving (smart_ai): the game's AI follows one of a few authored
// lines (mostly the same one), and its only reaction to other cars within
// ~20 m is hopping to another line, so it runs into slower or stopped cars,
// the player's above all. These hooks keep its driver and change three things:
//
//  1. Line variety: each opponent drives a lateral offset from its line,
//     a per-car bias plus a slow wander over the lap, faded in corners. The
//     offset stays inside the envelope of the course's authored racing lines
//     (0, 1, 2, 6; 3 and 4 are pit lanes), measured at the steering target.
//  2. Braking: a car off its line or with a car close ahead in its path
//     brakes a little earlier (the game's model assumes its own line) and
//     takes the corner a little slower. On its own line nothing changes.
//  3. Racing other cars, the player above all, placed in track terms
//     (progress along, offset from this car's line across, the car's own
//     drift when it runs wide): a car closing on one ahead moves to pass on
//     the side with room and, while still headed into it, keeps a speed it
//     can stop from in the gap; side by side it keeps a gap; ahead of a
//     faster human it covers that side a little (straights, after the start).
//     A stopped or sideways car counts as wide as its length.
//
// Measured headless (four Arcade courses, GT_AUTOPILOT player): car-to-car
// contacts 17 -> 2, hard impacts 7 -> 1, pace within 1% of the original.
//
// GTMAIN layout (car object = list entry 0x800B6880 + i * 3380, + 40):
//   +60 / +64 x / z (about 1/4096 m), +1712 / +1716 velocity x / z (1/4096 m/s),
//   +1724 speed, +1804 track progress (16 per position unit),
//   +14 steer (+-512), +16 / +18 gas, +20 / +22 / +24 brake (0..4096),
//   +1689 mode (0 human, 2 AI), +1708 AI profile (0x80093CB4 + 24 * n),
//   +1912 line, +1913 next node, +1914 speed state (3 / 4 braking),
//   +1915 next node type (1 corner), +1920 next node target speed.
// Lines: *(0x800BF54C) = {?, count, line ptr[7]}; line = {n, node[n] x 40 B}.
// 0x8005412C (line, node hint, progress, &x, &z) is a line's point at a track
// progress; the target hook calls it for the other lines.
//
// Replays re-run the AI from the recorded player input, so everything here
// depends only on race state: the per-car state is reset whenever the race
// clock (0x80093DBC) starts again, and no host time or randomness is used.
#include "rt.h"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

extern "C" void gtmain_8005412c(CPU* c);
void events_freeze(CPU* c);
void events_thaw(CPU* c);

namespace {

constexpr uint32_t CAR_LIST = 0x800B6880u, CAR_STRIDE = 3380, CAR_OBJ = 40;
constexpr uint32_t NCARS = 0x800BC1D6u, LAP_PTR = 0x800BC1D8u, LINES = 0x800BF54Cu, RACE_CLOCK = 0x80093DBCu;
constexpr float UPM = 4096.0f;         // position units per metre
constexpr float VPM = 4096.0f;         // velocity units per m/s
constexpr float DT = 1.0f / 30.0f;     // one AI tick
constexpr int MAXCARS = 8;

// ---- tuning
constexpr float EDGE_MARGIN = 0.6f;    // m the offset may go past the outermost authored line
constexpr float MAX_OFFSET = 3.2f;     // m from the car's own line, either side
constexpr float WANDER_RATE = 1.2f;    // m/s lateral change while cruising
constexpr float MOVE_RATE = 2.4f;      // m/s while passing / making room
constexpr float CAR_W = 2.3f;          // m centre to centre that counts as overlapping
constexpr float WIDE_W = 3.4f;         // the same for a stopped or sideways car (its length across the road)
constexpr float PASS_EXTRA = 0.4f;     // passing gap beyond overlap
// The game's braking model is tuned for its own line; a car off that line or
// in traffic brakes a little earlier and takes the corner a little slower.
float BRAKE_TRAFFIC = 0.10f;           // braking distance + this with a car close ahead in the path
float BRAKE_PER_M = 0.05f;             // braking distance + this per metre off the line
float TRIM_PER_M = 0.012f;             // corner target speed - this per metre off the line
// Debug: GT_AI_TUNE=traffic,per_m,trim_per_m overrides the three above.
struct TuneInit {
    TuneInit() {
        if (const char* e = dev_env("GT_AI_TUNE")) sscanf(e, "%f,%f,%f", &BRAKE_TRAFFIC, &BRAKE_PER_M, &TRIM_PER_M);
    }
} tune_init;

struct CarAI {
    float cur = 0, want = 0;       // m from the own line along the target's right
    float lo = 0, hi = 0;          // envelope of the authored lines at the target (m)
    bool env = false;
    float follow = -1;             // m/s cap (traffic), < 0 none
    int pass_car = -1, pass_side = 0;
    int state = 0;                 // log: 0 cruise, 1 pass, 2 room, 3 defend, 4 follow
    bool traffic = false;          // a car close ahead in the path (brakes earlier)
    float latv = 0;                // m/s the car drifts across its line (running wide)
    float prev_lat = 0;
    int prev_line = -1;
    int32_t last_speed = 0;
    int impacts_wall = 0, impacts_car = 0, spins = 0;
    uint32_t spin_quiet = 0;
    unsigned states[5] = {};
    int32_t last_prog = 0;
    double dist = 0;     // m driven along the track (log)
};
CarAI ai[MAXCARS];
uint32_t last_clock = 0;
bool g_log = false, g_log_init = false;

inline uint32_t car_addr(int i) { return CAR_LIST + (uint32_t)i * CAR_STRIDE + CAR_OBJ; }
inline int car_index(uint32_t car) {
    int i = (int)((car - (CAR_LIST + CAR_OBJ)) / CAR_STRIDE);
    return (i >= 0 && i < MAXCARS && car_addr(i) == car) ? i : -1;
}
inline int32_t r32(uint32_t a) { return (int32_t)mem_r32(a); }
inline int16_t r16(uint32_t a) { return (int16_t)mem_r16(a); }
inline int ncars() { return std::clamp((int)r16(NCARS), 0, MAXCARS); }

bool log_on() {
    if (!g_log_init) { g_log_init = true; g_log = dev_env("GT_AILOG") != nullptr; }
    return g_log;
}

// Per-race state reset: the race clock restarted (new race, restart, replay).
void sync_clock() {
    uint32_t clk = mem_r32(RACE_CLOCK);
    if (clk < last_clock) {
        if (log_on())
            for (int i = 0; i < MAXCARS; i++)
                if (ai[i].impacts_wall || ai[i].impacts_car || ai[i].spins)
                    rt_log(0, "ai: race end car %d impacts wall=%d car=%d slides=%d", i, ai[i].impacts_wall, ai[i].impacts_car, ai[i].spins);
        for (auto& a : ai) a = CarAI{};
    }
    last_clock = clk;
}

// Deterministic per-car personality.
float car_bias(int i) {
    static const float b[MAXCARS] = {0.0f, -0.45f, 0.4f, -0.15f, 0.55f, -0.6f, 0.2f, -0.3f};
    return b[i & 7];
}
float wander(int i, int32_t prog) {
    int32_t lap = r32(mem_r32(LAP_PTR));
    if (lap <= 0) return car_bias(i);
    float p = (float)((double)(uint32_t)(prog % lap) / lap);
    static const float waves[MAXCARS] = {3, 2, 3, 4, 2, 5, 3, 4};
    float w = std::sin(6.2831853f * (waves[i & 7] * p + 0.137f * i));
    return std::clamp(car_bias(i) + 0.5f * w, -1.0f, 1.0f);
}

// A line's point at a track progress, through the game's own 0x8005412C.
// Runs with events frozen and costs no emulated time.
bool line_point(CPU* c, int line, int32_t prog, int32_t& x, int32_t& z) {
    uint32_t L = mem_r32(LINES);
    if (!L || line < 0 || line >= 7 || line >= r32(L + 4)) return false;
    uint32_t lp = mem_r32(L + 8 + 4 * line);
    if (!lp) return false;
    int n = r32(lp);
    if (n <= 0 || n > 128) return false;
    int32_t lap = r32(mem_r32(LAP_PTR));
    if (lap > 0) { prog %= lap; if (prog < 0) prog += lap; }
    // a line that runs on past the lap (the pit lane) carries on in the next lap's terms
    if (lap > 0 && prog < r32(lp + 4 + 20) && prog + lap <= r32(lp + 4 + 40 * (uint32_t)(n - 1) + 20)) prog += lap;
    // Past the lap's end the game's interpolation answers for another part of
    // the course: there the line is followed through its own nodes (Catmull-Rom by progress).
    if (lap > 0 && prog >= lap) {
        auto nx = [&](int k) { return (double)r32(lp + 4 + 40 * (uint32_t)std::clamp(k, 0, n - 1) + 4); };
        auto nz = [&](int k) { return (double)r32(lp + 4 + 40 * (uint32_t)std::clamp(k, 0, n - 1) + 8); };
        for (int k = 0; k + 1 < n; k++) {
            int32_t p0 = r32(lp + 4 + 40 * k + 20), p1 = r32(lp + 4 + 40 * (k + 1) + 20);
            if (prog < p0 || prog > p1 || p1 <= p0) continue;
            double t = (double)(prog - p0) / (double)(p1 - p0), t2 = t * t, t3 = t2 * t;
            auto cr = [&](double v0, double v1, double v2, double v3) {
                return 0.5 * ((2 * v1) + (-v0 + v2) * t + (2 * v0 - 5 * v1 + 4 * v2 - v3) * t2 + (-v0 + 3 * v1 - 3 * v2 + v3) * t3);
            };
            x = (int32_t)std::lround(cr(nx(k - 1), nx(k), nx(k + 1), nx(k + 2)));
            z = (int32_t)std::lround(cr(nz(k - 1), nz(k), nz(k + 1), nz(k + 2)));
            return true;
        }
        return false;
    }
    int hint = n - 1;
    for (int k = 0; k < n; k++)
        if (r32(lp + 4 + 40 * k + 20) > prog) { hint = k; break; }
    uint32_t r[32];
    std::copy(c->r, c->r + 32, r);
    uint32_t hi = c->hi, lo = c->lo;
    uint64_t cyc = c->cycles;
    events_freeze(c);
    uint32_t sp = (c->r[29] - 256) & ~7u;
    c->r[29] = sp;
    c->r[4] = (uint32_t)line;
    c->r[5] = (uint32_t)hint;
    c->r[6] = (uint32_t)prog;
    c->r[7] = sp + 64;
    mem_w32(sp + 16, sp + 68);
    mem_w32(sp + 64, 0x80000000u);
    gtmain_8005412c(c);
    x = r32(sp + 64);
    z = r32(sp + 68);
    std::copy(r, r + 32, c->r);
    c->hi = hi; c->lo = lo;
    c->cycles = cyc;
    events_thaw(c);
    return (uint32_t)x != 0x80000000u;
}

struct V2 { float x, z; };
inline V2 car_pos(uint32_t car) { return {r32(car + 60) / UPM, r32(car + 64) / UPM}; }
inline V2 car_vel(uint32_t car) { return {r32(car + 1712) / VPM, r32(car + 1716) / VPM}; }
inline float dot(V2 a, V2 b) { return a.x * b.x + a.z * b.z; }

constexpr float PROG_PER_M = 16.0f * UPM;   // track progress units per metre

int32_t wrap_delta(int32_t d) {
    int32_t lap = r32(mem_r32(LAP_PTR));
    if (lap > 0) {
        d %= lap;
        if (d > lap / 2) d -= lap;
        if (d < -lap / 2) d += lap;
    }
    return d;
}

// A car's lateral position (m, + = right of the line's direction) from a
// line at that car's track progress.
bool line_lateral(CPU* c, int line, int32_t prog, V2 pos, float& lat) {
    int32_t x0, z0, x1, z1;
    if (!line_point(c, line, prog, x0, z0) || !line_point(c, line, prog + (int32_t)(3.0f * PROG_PER_M), x1, z1))
        return false;
    V2 f = {(x1 - x0) / UPM, (z1 - z0) / UPM};
    float len = std::sqrt(dot(f, f));
    if (len < 0.5f) return false;
    f.x /= len; f.z /= len;
    V2 d = {pos.x - x0 / UPM, pos.z - z0 / UPM};
    if (std::abs(dot(d, f)) > 6.0f) return false;
    lat = d.x * -f.z + d.z * f.x;
    return std::abs(lat) < 15.0f;
}

// Plan one opponent's lateral offset and speed cap for this tick. Other
// cars are placed in track terms: along = progress difference, lateral =
// their offset from this car's line where they are.
void plan(CPU* c, int i, uint32_t car) {
    CarAI& s = ai[i];
    s.follow = -1;
    s.state = 0;
    s.traffic = false;
    V2 p = car_pos(car), v = car_vel(car);
    float speed = std::sqrt(dot(v, v));
    int32_t prog = r32(car + 1804);
    int own = mem_r8(car + 1912);

    // cruising: bias + wander, faded where the car is turning or braking
    float steer = std::abs((float)r16(car + 14));
    float fade = std::clamp(1.0f - (steer - 60.0f) / 260.0f, 0.3f, 1.0f);
    int st = mem_r8(car + 1914);
    if (st == 3 || st == 4) fade = std::min(fade, 0.45f);
    float u = wander(i, prog) * fade;
    float want = s.env ? (u > 0 ? u * (s.hi - EDGE_MARGIN) : -u * (s.lo + EDGE_MARGIN)) : 0.0f;
    bool start_hold = mem_r8(car + 1690) != 0 || mem_r32(RACE_CLOCK) < 6000;
    float rate = WANDER_RATE;
    float mylat;
    bool pit = own == 3 || own == 4;
    if (pit) want = 0;

    if (speed > 3.0f && !start_hold && !pit && line_lateral(c, own, prog, p, mylat)) {
        if (s.prev_line == own) s.latv += (std::clamp((mylat - s.prev_lat) / DT, -8.0f, 8.0f) - s.latv) * 0.3f;
        else s.latv = 0;
        s.prev_line = own;
        s.prev_lat = mylat;
        auto cap = [&](float v_cap) { s.follow = s.follow < 0 ? v_cap : std::min(s.follow, v_cap); };
        float lo = s.env ? s.lo - 0.3f : -1.5f, hi = s.env ? s.hi + 0.3f : 1.5f;
        float best_ahead = 1e9f, best_side = 1e9f;
        int defend = -1;
        float defend_lat = 0;
        for (int j = 0, n = ncars(); j < n; j++) {
            if (j == i) continue;
            uint32_t o = car_addr(j);
            float along = wrap_delta(r32(o + 1804) - prog) / PROG_PER_M;
            if (along < -40.0f || along > 50.0f) continue;
            if (std::abs((r32(o + 68) - r32(car + 68)) / UPM) > 4.0f) continue;   // other level (bridges)
            float lj;
            if (!line_lateral(c, own, r32(o + 1804), car_pos(o), lj)) continue;
            float vj = r32(o + 1724) / VPM;
            float closing = speed - vj;
            V2 vo = car_vel(o);
            float so = std::sqrt(dot(vo, vo));
            float w = (so < 8.0f || dot(vo, v) < 0.85f * so * speed) ? WIDE_W : CAR_W;
            static const bool trace = dev_env("GT_AILOG") && dev_env("GT_AILOG")[0] == '2';
            if (trace && along > -6 && along < 40)
                rt_log(0, "ai: trace clock=%u car %d line=%d sees %d along=%.1f lj=%.2f mylat=%.2f want=%.2f cur=%.2f w=%.1f "
                          "closing=%.1f env=[%.2f,%.2f] state=%d latv=%.1f follow=%.1f",
                       mem_r32(RACE_CLOCK), i, own, j, along, lj, mylat, s.want, s.cur, w, closing, lo, hi, s.state, s.latv, s.follow);
            bool human = (int8_t)mem_r8(o + 1689) == 0;
            // side by side: keep a gap
            if (along > -5.0f && along < 4.5f && std::abs(lj - mylat) < w && std::abs(along) < best_side) {
                best_side = std::abs(along);
                float side = mylat >= lj ? 1.0f : -1.0f;
                float room = lj + side * (w + 0.2f);
                if (room < lo || room > hi) {
                    side = -side;
                    float other = lj + side * (w + 0.2f);
                    if (other >= lo && other <= hi) room = other;
                    else room = std::clamp(room, lo, hi);
                }
                want = room;
                rate = MOVE_RATE;
                s.state = 2;
                if (along > 0.5f && std::abs(room - lj) < w - 0.3f) { cap(std::max(0.0f, vj - 1.0f)); s.state = 4; }
                continue;
            }
            // ahead in the path and being caught: pass, or slow down to stop short of it.
            // "In the path" uses where the car is heading (it may be running wide).
            if (along >= 4.5f && along < 70.0f && closing > 0.3f && s.state != 2) {
                float ttc = (along - 4.6f) / closing;
                if (ttc > 4.0f) continue;
                float my_at = mylat + s.latv * std::min(ttc, 1.0f);
                bool in_path = std::abs(lj - s.want) < w || std::abs(lj - my_at) < w || std::abs(lj - mylat) < w;
                if (in_path && along < 35.0f) s.traffic = true;
                int side = 0;
                if (in_path && (ttc < 3.0f || along < 12.0f) && along < best_ahead) {
                    best_ahead = along;
                    float l = lj - (w + PASS_EXTRA), r = lj + (w + PASS_EXTRA);
                    bool lok = l >= lo, rok = r <= hi;
                    if (s.pass_car == j && s.pass_side && ((s.pass_side < 0 && lok) || (s.pass_side > 0 && rok)))
                        side = s.pass_side;
                    else if (lok && rok) side = std::abs(l - my_at) <= std::abs(r - my_at) ? -1 : 1;
                    else if (lok) side = -1;
                    else if (rok) side = 1;
                    if (side) {
                        want = side < 0 ? l : r;
                        rate = MOVE_RATE;
                        s.pass_car = j;
                        s.pass_side = side;
                        s.state = 1;
                    }
                }
                // still headed into it: keep a speed it can stop from in the gap left
                if (in_path && std::min(std::abs(lj - my_at), std::abs(lj - mylat)) < w - 0.2f) {
                    float decel = side ? 8.0f : 6.0f;
                    float vo_ = std::max(0.0f, vj);
                    float v_cap = std::sqrt(vo_ * vo_ + 2.0f * decel * std::max(0.0f, along - 6.0f));
                    if (v_cap < speed) {
                        cap(v_cap);
                        if (s.state != 1) s.state = 4;
                    }
                }
                continue;
            }
            // a faster human closing from behind: cover that side (straights only)
            if (human && along < -5.0f && along > -30.0f && -closing > 1.0f && fade > 0.95f && mem_r32(RACE_CLOCK) > 24000) {
                defend = j;
                defend_lat = lj;
            }
        }
        if (s.state == 0 && best_ahead > 1e8f) s.pass_car = -1, s.pass_side = 0;
        if (s.state == 0 && defend >= 0) {
            want += std::clamp(defend_lat - want, -1.5f, 1.5f) * 0.5f;
            s.state = 3;
        }
        // Running wide (a corner taken faster than its line allows): no
        // wander or covering towards that side. Added to the drift, it put
        // cars on the outside wall at the same corner every lap (Trial Mountain).
        if (s.state == 0 || s.state == 3) {
            float drift = mylat - s.cur + 0.5f * s.latv;   // (where it is headed half a second on)
            if (drift > 1.5f && want > 0.0f) { want = 0.0f; rate = MOVE_RATE; }
            else if (drift < -1.5f && want < 0.0f) { want = 0.0f; rate = MOVE_RATE; }
        }
        want = std::clamp(want, lo, hi);
    }
    s.want = std::clamp(want, -MAX_OFFSET, MAX_OFFSET);
    float step = rate * DT;
    s.cur += std::clamp(s.want - s.cur, -step, step);
}

// Impacts for GT_AILOG: a speed drop no brake gives.
void track_impacts(CPU* c, int i, uint32_t car) {
    CarAI& s = ai[i];
    int32_t sp = r32(car + 1724);
    if (s.last_speed - sp > (int32_t)(1.5f * VPM) && mem_r32(RACE_CLOCK) > 6000) {
        V2 p = car_pos(car);
        float nearest = 1e9f;
        int nj = -1;
        for (int j = 0, n = ncars(); j < n; j++) {
            if (j == i) continue;
            V2 d = car_pos(car_addr(j));
            float dd = std::hypot(d.x - p.x, d.z - p.z);
            if (dd < nearest) nearest = dd, nj = j;
        }
        float oalong = nj >= 0 ? wrap_delta(r32(car_addr(nj) + 1804) - r32(car + 1804)) / PROG_PER_M : 0;
        float ospeed = nj >= 0 ? r32(car_addr(nj) + 1724) / VPM : 0;
        float olat = 99, mlat = 99;
        bool ok_o = nj >= 0 && line_lateral(c, mem_r8(car + 1912), r32(car_addr(nj) + 1804), car_pos(car_addr(nj)), olat);
        bool ok_m = line_lateral(c, mem_r8(car + 1912), r32(car + 1804), p, mlat);
        float dy = nj >= 0 ? (r32(car_addr(nj) + 68) - r32(car + 68)) / UPM : 0;
        bool by_car = nearest < 6.0f;
        (by_car ? s.impacts_car : s.impacts_wall)++;
        if (log_on())
            rt_log(0, "ai: impact car %d %s clock=%u prog=%d speed %.1f -> %.1f m/s line=%d off=%.2f st=%d plan=%d nearest=%.1f "
                      "other=%d along=%.1f its_speed=%.1f lat=%d:%.2f my=%d:%.2f dy=%.1f zones=%d%d%d%d%d%d%d%d",
                   i, by_car ? "car" : "wall", mem_r32(RACE_CLOCK), r32(car + 1804), s.last_speed / VPM, sp / VPM,
                   mem_r8(car + 1912), s.cur, mem_r8(car + 1914), s.state, nearest, nj, oalong, ospeed, ok_o, olat, ok_m, mlat, dy,
                   mem_r8(car + 1812), mem_r8(car + 1813), mem_r8(car + 1814), mem_r8(car + 1815), mem_r8(car + 1816),
                   mem_r8(car + 1817), mem_r8(car + 1818), mem_r8(car + 1819));
    }
    s.last_speed = sp;
    // GT_AILOG: a car moving well across its line's direction (a spin or a
    // slide into the scenery) or far outside the authored lines
    if (log_on() && mem_r32(RACE_CLOCK) > 6000 && mem_r32(RACE_CLOCK) >= s.spin_quiet) {
        int line = mem_r8(car + 1912);
        int32_t pg = r32(car + 1804), x0, z0, x1, z1;
        V2 v = car_vel(car);
        float spd = std::sqrt(dot(v, v)), lat = 0;
        if (spd > 8.0f && line_point(c, line, pg, x0, z0) && line_point(c, line, pg + (int32_t)(3.0f * PROG_PER_M), x1, z1)) {
            V2 f = {(x1 - x0) / UPM, (z1 - z0) / UPM};
            float len = std::sqrt(dot(f, f));
            bool got = line_lateral(c, line, pg, car_pos(car), lat);
            if (len > 0.5f) {
                float ang = std::acos(std::clamp(dot(v, f) / (len * spd), -1.0f, 1.0f)) * 57.29578f;
                bool wide = got && s.env && (lat < s.lo - 3.0f || lat > s.hi + 3.0f);
                if (ang > 30.0f || wide) {
                    s.spins++;
                    rt_log(0, "ai: %s car %d clock=%u prog=%d speed=%.1f angle=%.0f lat=%.2f env=[%.2f,%.2f] off=%.2f want=%.2f "
                              "line=%d st=%d plan=%d steer=%d gas=%d brake=%d",
                           ang > 30.0f ? "slide" : "wide", i, mem_r32(RACE_CLOCK), pg, spd, ang, lat, s.lo, s.hi, s.cur, s.want,
                           line, mem_r8(car + 1914), s.state, r16(car + 14), r16(car + 16), r16(car + 20));
                    s.spin_quiet = mem_r32(RACE_CLOCK) + 9000;   // one line per event (3 s)
                }
            }
        }
    }
    int32_t pr = r32(car + 1804);
    if (s.last_prog) s.dist += wrap_delta(pr - s.last_prog) / PROG_PER_M;
    s.last_prog = pr;
}

}  // namespace


// 0x80055D18 (car): the AI driver for one opponent, each sim tick.
extern "C" void hook_ai_drive(CPU* c, RecompFunc orig) {
    uint32_t car = c->r[4];
    int i = car_index(car);
    if (i < 0) { orig(c); return; }
    sync_clock();
    bool driven = (int8_t)mem_r8(car + 1689) == 2;
    if (g_cfg.smart_ai && driven) plan(c, i, car);
    orig(c);
    CarAI& s = ai[i];
    if (g_cfg.smart_ai && driven && s.follow >= 0) {
        float speed = r32(car + 1724) / VPM;
        if (speed > s.follow) {
            float over = speed - s.follow;
            int brake = std::clamp((int)(over / 4.0f * 4096.0f), 0, 3600);
            mem_w16(car + 16, 0);
            mem_w16(car + 18, 0);
            int b = std::max(brake, (int)r16(car + 20));
            mem_w16(car + 20, (uint32_t)b);
            mem_w16(car + 22, (uint32_t)b);
            mem_w16(car + 24, (uint32_t)b);
        } else if (speed > s.follow - 1.0f) {
            int g = r16(car + 16) / 2;
            mem_w16(car + 16, (uint32_t)g);
            mem_w16(car + 18, (uint32_t)g);
        }
    }
    track_impacts(c, i, car);
    if (driven) s.states[s.state]++;
    if (log_on()) {
        if (mem_r32(RACE_CLOCK) % 9000 == 0)
            rt_log(0, "ai: car %d clock=%u prog=%d p0=%d line=%d st=%d speed=%.1f off=%.2f want=%.2f env=[%.2f,%.2f] mode=%d "
                      "follow=%.1f imp=%d/%d states=%u/%u/%u/%u/%u dist=%.0f",
                   i, mem_r32(RACE_CLOCK), r32(car + 1804), r32(car_addr(0) + 1804), mem_r8(car + 1912), mem_r8(car + 1914),
                   r32(car + 1724) / VPM, s.cur, s.want, s.lo, s.hi, s.state, s.follow, s.impacts_wall, s.impacts_car,
                   s.states[0], s.states[1], s.states[2], s.states[3], s.states[4], s.dist);
    }
}

// 0x80055BD4 (car, lookahead, &dx, &dz) -> lookahead used: the steering
// target relative to the car. The offset is applied across the target
// direction, inside the envelope of the authored lines there.
extern "C" void hook_ai_target(CPU* c, RecompFunc orig) {
    uint32_t car = c->r[4], pdx = c->r[6], pdz = c->r[7];
    orig(c);
    int i = car_index(car);
    if (i < 0 || !g_cfg.smart_ai || (int8_t)mem_r8(car + 1689) != 2) return;
    int own = mem_r8(car + 1912);
    if (own == 3 || own == 4) { ai[i].env = false; return; }   // pit lanes
    int32_t dx = r32(pdx), dz = r32(pdz);
    float len = std::sqrt((float)dx * dx + (float)dz * dz);
    if (len < 1.0f) return;
    float fx = dx / len, fz = dz / len, rx = -fz, rz = fx;
    int32_t prog = r32(car + 1804) + (int32_t)c->r[2];
    int32_t tx = r32(car + 60) + dx, tz = r32(car + 64) + dz;
    float lo = 0, hi = 0;
    static const int lines[] = {0, 1, 2, 6};
    for (int L : lines) {
        if (L == own) continue;
        int32_t x, z;
        if (!line_point(c, L, prog, x, z)) continue;
        float ox = (x - tx) / UPM, oz = (z - tz) / UPM;
        if (std::abs(ox) > 15 || std::abs(oz) > 15) continue;
        float along = ox * fx + oz * fz, lat = ox * rx + oz * rz;
        if (std::abs(along) > 8.0f) continue;   // a line elsewhere on the course
        lo = std::min(lo, lat);
        hi = std::max(hi, lat);
    }
    CarAI& s = ai[i];
    s.lo = std::max(lo - EDGE_MARGIN, -MAX_OFFSET);
    s.hi = std::min(hi + EDGE_MARGIN, MAX_OFFSET);
    s.env = true;
    float off = std::clamp(s.cur, s.lo, s.hi);
    mem_w32(pdx, (uint32_t)(dx + (int32_t)std::lround(rx * off * UPM)));
    mem_w32(pdz, (uint32_t)(dz + (int32_t)std::lround(rz * off * UPM)));
}

// 0x80054A60 (car): node advance and braking onset. The braking distance
// (v^2 - vt^2) / 2a is divided by profile +0 (4.12: 1.2-1.5, so the AI counts
// on more grip than it has); it is lowered for the call, braking earlier.
extern "C" void hook_ai_brake_point(CPU* c, RecompFunc orig) {
    uint32_t car = c->r[4];
    uint32_t prof = mem_r32(car + 1708);
    if (!g_cfg.smart_ai || car_index(car) < 0 || (prof >> 24) != 0x80) { orig(c); return; }
    const CarAI& s = ai[car_index(car)];
    float margin = 1.0f + BRAKE_PER_M * std::min(std::abs(s.cur), 2.5f) + (s.traffic ? BRAKE_TRAFFIC : 0.0f);
    uint32_t m = mem_r16(prof);
    if (margin <= 1.001f) { orig(c); return; }
    mem_w16(prof, (uint32_t)std::max(2048L, std::lround(m / margin)));
    orig(c);
    mem_w16(prof, m);
}

// 0x80053CA0 (car): target speed for the next node (+1920), trimmed for a
// car driving off its line.
extern "C" void hook_ai_corner_speed(CPU* c, RecompFunc orig) {
    uint32_t car = c->r[4];
    orig(c);
    int i = car_index(car);
    if (!g_cfg.smart_ai || i < 0 || (int8_t)mem_r8(car + 1689) != 2 || mem_r8(car + 1915) != 1) return;
    float trim = 1.0f - TRIM_PER_M * std::min(std::abs(ai[i].cur), 2.5f);
    if (trim >= 0.999f) return;
    int32_t v = r32(car + 1920);
    mem_w32(car + 1920, (uint32_t)std::max<int32_t>(22760, (int32_t)(v * trim)));
}

// Debug: GT_AUTOPILOT=1 drives the player's car (headless tests: a car the
// opponents have to race, and races that finish into their replay). It
// follows line 6 a little slower than the AI. Its inputs go into the pad
// object (analogue steer / gas / brake), so the replay records them as usual.
bool gt_ai_autopilot(CPU* c, int& steer, int& gas, int& brake) {
    static const bool on = dev_env("GT_AUTOPILOT") != nullptr;
    if (!on || mem_r32(RACE_CLOCK) == 0) return false;
    uint32_t car = car_addr(0);
    V2 p = car_pos(car), v = car_vel(car);
    float speed = std::sqrt(dot(v, v));
    int32_t prog = r32(car + 1804);
    // debug: GT_AUTOPILOT_LINE=3 races one lap, then takes line 3 into the pit
    // lane and line 4 along it, then races on (GT_AUTOPILOT_LINE=n: line n throughout)
    static const int want = [] { const char* e = dev_env("GT_AUTOPILOT_LINE"); return e ? atoi(e) : 6; }();
    int line = want == 3 ? 0 : want;
    if (want == 3) {
        static int phase = 0;   // 0 racing, 1 line 3, 2 line 4, 3 done
        static uint32_t clock0 = 0;
        if (mem_r32(RACE_CLOCK) < clock0) phase = 0;
        clock0 = mem_r32(RACE_CLOCK);
        uint32_t L = mem_r32(LINES), l3 = mem_r32(L + 8 + 12), l4 = mem_r32(L + 8 + 16);
        int32_t lap = r32(mem_r32(LAP_PTR));
        if (l3 && l4 && lap > 0) {
            int n3 = r32(l3), n4 = r32(l4);
            int32_t end3 = r32(l3 + 4 + 40 * (uint32_t)(n3 - 1) + 20), end4 = r32(l4 + 4 + 40 * (uint32_t)(n4 - 1) + 20);
            int32_t p = prog % lap;
            if (phase == 0 && mem_r32(RACE_CLOCK) > 3000 * 30 && p > end3 - lap / 8 && p < end3 - lap / 16) phase = 1;
            if (phase == 1 && p >= end3 - lap / 60) phase = 2;
            if (phase == 2 && p > end4 - lap && p < lap / 4) phase = 3;
            line = phase == 1 ? 3 : phase == 2 ? 4 : 0;
            // halfway down the lane: stand still for 6 s (the player's pit stop)
            static int hold = -1;
            if (phase != 2) hold = -1;
            int32_t mid = (r32(l4 + 4 + 20) + end4) / 2, pp = p < lap / 4 ? p + lap : p;
            if (phase == 2 && hold < 0 && pp > mid) hold = 0;
            if (hold >= 0 && hold < 6 * 60) {
                hold++;
                steer = 0; gas = 0; brake = 15;
                return true;
            }
            static int last = -1;
            if (phase != last) { rt_log(0, "autopilot: pit phase %d at progress %d", phase, p); last = phase; }
        }
    }
    auto pt = [&](float m, V2& out) {
        int32_t x, z;
        if (!line_point(c, line, prog + (int32_t)(m * PROG_PER_M), x, z)) return false;
        out = {x / UPM, z / UPM};
        return true;
    };
    V2 t;
    if (!pt(std::max(20.0f, speed * 0.6f), t)) return false;
    V2 d = {t.x - p.x, t.z - p.z};
    V2 f = speed > 2.0f ? V2{v.x / speed, v.z / speed} : V2{0, 0};
    if (speed <= 2.0f) {
        V2 a, b;
        if (pt(0, a) && pt(5, b)) { f = {b.x - a.x, b.z - a.z}; float l = std::sqrt(dot(f, f)); if (l > 0) f.x /= l, f.z /= l; }
    }
    float err = std::atan2(f.x * d.z - f.z * d.x, dot(f, d));
    steer = std::clamp((int)std::lround(-err * 110.0f), -127, 127);   // pad steer: + = right
    static unsigned n;
    if (log_on() && n++ % 30 == 0)
        rt_log(0, "ai: autopilot clock=%u prog=%d p=(%.1f,%.1f) t=(%.1f,%.1f) f=(%.2f,%.2f) err=%.2f speed=%.1f",
               mem_r32(RACE_CLOCK), prog, p.x, p.z, t.x, t.z, f.x, f.z, err, speed);
    // speed: what the road ahead allows, with room to brake for it
    float allowed = 90.0f;
    V2 q[7];
    bool ok = true;
    for (int k = 0; k < 7 && ok; k++) ok = pt(8.0f + 18.0f * k, q[k]);
    if (ok) {
        for (int k = 1; k < 6; k++) {
            V2 a = {q[k].x - q[k - 1].x, q[k].z - q[k - 1].z}, b = {q[k + 1].x - q[k].x, q[k + 1].z - q[k].z};
            float la = std::sqrt(dot(a, a)), lb = std::sqrt(dot(b, b));
            if (la < 1 || lb < 1) continue;
            float ang = std::acos(std::clamp(dot(a, b) / (la * lb), -1.0f, 1.0f));
            float r = 0.5f * (la + lb) / std::max(ang, 1e-3f);
            float vlim = 0.88f * std::sqrt(7.5f * r);
            float dist = 8.0f + 18.0f * k;
            allowed = std::min(allowed, std::sqrt(vlim * vlim + 2.0f * 6.0f * dist));
        }
    }
    gas = speed < allowed - 1.0f ? 15 : speed < allowed ? 8 : 0;
    brake = speed > allowed + 1.0f ? std::clamp((int)((speed - allowed) * 3.0f), 0, 15) : 0;
    // debug: GT_AUTOPILOT_SPIN=F,STEER from vblank F on: full gas, steer STEER (-127..127), to spin the car
    static const int spin_at = [] { const char* e = dev_env("GT_AUTOPILOT_SPIN"); return e ? atoi(e) : -1; }();
    static const int spin_steer = [] { const char* e = dev_env("GT_AUTOPILOT_SPIN"); const char* k = e ? strchr(e, ',') : nullptr; return k ? atoi(k + 1) : 127; }();
    if (spin_at >= 0 && c->cycles / CYCLES_PER_FRAME >= (uint64_t)spin_at) { steer = spin_steer; gas = 15; brake = 0; }
    return true;
}
