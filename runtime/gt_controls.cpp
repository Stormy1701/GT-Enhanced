// Player car controls: independent analogue gas and brake, and the car
// telemetry the controller feedback (adaptive triggers, wheel force feedback)
// is made from.
//
// GTMAIN keeps one pad object per source (0x800BC1F0 port 1, 0x800BC2B0
// port 2, 0x800BC250 replay). Each frame 0x80028EC8 decodes the raw pad into
// it through the player's controller configuration (0x80028C10):
//   +80 u16 buttons (0x01/0x02 steer left/right, 0x04 gas, 0x08 brake, ...)
//   +82 u8  analogue flags (0x01 steer, 0x02 gas, 0x04 brake)
//   +83 s8  steering, +84 / +85 gas / brake 0..15
// The neGcon (I / II buttons) and the analog pads map gas and brake to an
// analogue byte each; the DualShock layout puts both on the right stick's Y
// axis, so they cancel when pressed together.
//
// 0x80020BDC (controls out, pad, source, ?) turns the pad object into the
// car's controls (+0 flags, +2 steer, +4 brake, +6 gas, 0..4096 through the
// 16-step table at 0x8008F3F0). Source 1 = port 1 live (its pad object is
// recorded for the replay first), 0 = port 2, 2 = replay playback (the pad
// object is filled from the recording). For the live player the host's own
// gas / brake travel is folded into the pad object before the call, at the
// game's 16 steps so the replay recording stays exact. A digital gas / brake
// button the player configured still counts as full travel.
#include "rt.h"
#include "gt_controls.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

bool gt_ai_autopilot(CPU* c, int& steer, int& gas, int& brake);   // gt_ai.cpp (debug)

float g_trig_gas = 0, g_trig_brake = 0;   // host gas / brake travel 0..1 (input.cpp)
bool g_wheel_active = false;              // a racing wheel is connected (input.cpp)
float g_wheel_steer = 0;                  // its steering -1..1, + = right
bool g_pad_steer_active = false;          // an analogue pad is steering (input.cpp)
float g_pad_steer = 0;                    // its stick, dead zone + curve applied, -1..1, + = right

namespace {
constexpr uint32_t PAD_PORT1 = 0x800BC1F0u;
constexpr uint32_t PLAYER_CAR = 0x800B6880u;   // car list entry 0 (the car object is +40)
uint64_t ctrl_vblank = ~0ull;   // last vblank the player's controls were read

// ---- chassis telemetry (force feedback)
//
// Car object (list entry + 40), found from RAM dumps of a driven race:
//   +14 s16 steering as applied (+-512, + = left; speed-sensitive)
//   +60 / +64 / +68 s32 x / z / height (1/4096 m; height is up)
//   +72 / +80 / +88 orientation rows (3 x s16 4.12 each, 8 bytes apart); the
//       first row's x / z (+72 / +74) is the car's forward direction on the
//       ground: atan2(+72, +74) follows the velocity's direction on a straight
//   +1712 / +1716 s32 velocity x / z (1/4096 m/s)
// The world is mirrored (the matrix has a negative determinant): with
// f = (+72, +74) the car's right is (f.z, -f.x), and the heading angle
// atan2(f.x, f.z) grows while the car turns right.
constexpr uint32_t CAR_OBJ = PLAYER_CAR + 40;
struct Dyn {
    bool valid = false;
    uint64_t vblank = 0;
    float heading = 0, vx = 0, vz = 0, h = 0, vh = 0;
    CarTelemetry t;   // the chassis fields
} dyn;

float wrap_pi(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

void track_chassis(uint64_t vblank) {
    auto s16 = [](uint32_t a) { return (float)(int16_t)mem_r16(a); };
    auto s32 = [](uint32_t a) { return (float)(int32_t)mem_r32(a); };
    float fx = s16(CAR_OBJ + 72), fz = s16(CAR_OBJ + 74);
    float fl = std::sqrt(fx * fx + fz * fz);
    if (fl < 1000.0f) { dyn.valid = false; return; }
    fx /= fl, fz /= fl;
    float heading = std::atan2(fx, fz);
    float vx = s32(CAR_OBJ + 1712) / 4096.0f, vz = s32(CAR_OBJ + 1716) / 4096.0f;
    float h = s32(CAR_OBJ + 68) / 4096.0f;
    CarTelemetry& t = dyn.t;
    t.v_long = vx * fx + vz * fz;
    t.v_lat = vx * fz - vz * fx;
    t.steer_cmd = std::clamp(-s16(CAR_OBJ + 14) / 512.0f, -1.0f, 1.0f);   // +14 is + = left
    uint64_t gap = vblank - dyn.vblank;
    if (dyn.valid && gap > 0 && gap <= 8) {
        float dt = gap / 60.0f;
        float ax = (vx - dyn.vx) / dt, az = (vz - dyn.vz) / dt;
        t.yaw_rate = wrap_pi(heading - dyn.heading) / dt;
        t.a_long = ax * fx + az * fz;
        t.a_lat = ax * fz - az * fx;
        float vh = (h - dyn.h) / dt;
        // a landing or a kerb shows as a step in vertical speed; a respawn as a jump in height
        t.a_vert = std::fabs(h - dyn.h) > 2.0f ? 0.0f : std::clamp((vh - dyn.vh) / dt, -200.0f, 200.0f);
        dyn.vh = std::fabs(h - dyn.h) > 2.0f ? 0.0f : vh;
        // A hit: more change in velocity in one tick than grip or brakes give
        // (~1.3 g at most), and not a respawn (a reset puts the car at rest).
        float dv = std::sqrt((vx - dyn.vx) * (vx - dyn.vx) + (vz - dyn.vz) * (vz - dyn.vz));
        float limit = 14.0f * dt + 0.8f;
        if (dv > limit && dv < 60.0f) {
            t.impact_seq++;
            t.impact = dv;
            // the push is away from the side that was hit
            float side = -(t.a_lat) / std::max(1.0f, std::sqrt(t.a_lat * t.a_lat + t.a_long * t.a_long));
            t.impact_side = std::clamp(side, -1.0f, 1.0f);
        }
    } else {
        t.yaw_rate = t.a_long = t.a_lat = t.a_vert = 0;
        dyn.vh = 0;
    }
    dyn.valid = true;
    dyn.vblank = vblank;
    dyn.heading = heading;
    dyn.vx = vx, dyn.vz = vz, dyn.h = h;
}
}  // namespace

extern "C" void hook_car_controls(CPU* c, RecompFunc orig) {
    uint32_t pad = c->r[5];
    int src = (int)c->r[6];
    // Preservation+ (recomp.py KEEP_IN_PLUS): the game's own controls, only the
    // telemetry read (the cockpit view's wheel and dials, wheel force feedback)
    if (g_original_game == 2) {
        if (pad == PAD_PORT1 && src == 1) ctrl_vblank = c->cycles / CYCLES_PER_FRAME;
        orig(c);
        if (pad == PAD_PORT1 && src == 1) track_chassis(ctrl_vblank);
        return;
    }
    if (pad == PAD_PORT1 && src == 1) {
        ctrl_vblank = c->cycles / CYCLES_PER_FRAME;
        int ap_steer, ap_gas, ap_brake;
        bool forced = false;   // a debug driver set the steering itself
        if (gt_ai_autopilot(c, ap_steer, ap_gas, ap_brake)) {   // debug: GT_AUTOPILOT (gt_ai.cpp)
            mem_w8(pad + 82, (uint8_t)(mem_r8(pad + 82) | 0x07));
            mem_w8(pad + 83, (uint8_t)(int8_t)ap_steer);
            forced = true;
            mem_w8(pad + 84, (uint8_t)ap_gas);
            mem_w8(pad + 85, (uint8_t)ap_brake);
            mem_w16(pad + 80, mem_r16(pad + 80) & ~0x000Fu);
        }
        // Debug: GT_FAKE_STEER=F,S holds analogue steering S (-128..127, + = right) from vblank F on.
        static const char* fs = dev_env("GT_FAKE_STEER");
        unsigned long long f0;
        int st;
        if (fs && sscanf(fs, "%llu,%d", &f0, &st) == 2 && ctrl_vblank >= f0) {
            mem_w8(pad + 82, (uint8_t)(mem_r8(pad + 82) | 0x01));
            mem_w8(pad + 83, (uint8_t)(int8_t)std::clamp(st, -128, 127));
            forced = true;
            mem_w16(pad + 80, mem_r16(pad + 80) & ~0x0003u);
        }
        // A racing wheel steers whatever the game's controller option says. The
        // analog decoder 0x80028C10 takes steering from a stick only when the
        // player's config (its byte +2) names one; otherwise just the d-pad
        // bits steer, so a wheel sent as the left stick was ignored. Its
        // steering goes into the pad object at the game's own scale (+-64)
        // instead; a pad or d-pad turned further still wins.
        // The player steering 0x80065488 squares an analogue steer (s*s/4096,
        // control flag 0x08 clear), so a quarter turn of the rim gave 6% lock
        // and the centre felt dead. The wheel is sent as the square root, so
        // the rim's angle comes out as the same fraction of the car's lock.
        // An analogue pad's stick goes the same way: the decoder's own table
        // (0x8008F8C8: centre 128, dead 37, range 120) ignored the first 29% of
        // the stick, so the cockpit wheel turned while the car did not.
        if (g_wheel_active || g_pad_steer_active) {
            uint8_t flags = mem_r8(pad + 82);
            uint16_t btn = mem_r16(pad + 80);
            // the d-pad still steers; the decoder's dead-zoned stick value is replaced
            int cur = forced ? (int8_t)mem_r8(pad + 83) : (btn & 0x01) ? -64 : (btn & 0x02) ? 64 : 0;
            float s = std::fabs(g_wheel_steer) > std::fabs(g_pad_steer) ? g_wheel_steer : g_pad_steer;
            float ws = std::copysign(std::sqrt(std::min(1.0f, std::fabs(s))), s);
            int w = std::clamp((int)std::lround(ws * 64.0f), -64, 64);
            mem_w8(pad + 83, (uint8_t)(int8_t)(std::abs(w) >= std::abs(cur) ? w : cur));
            mem_w8(pad + 82, (uint8_t)(flags | 0x01));
            mem_w16(pad + 80, btn & ~0x0003u);
        }
        if (g_cfg.analog_triggers) {
            uint8_t flags = mem_r8(pad + 82);
            uint16_t btn = mem_r16(pad + 80);
            auto steps = [](float v) { return std::clamp((int)std::lround(v * 15.0f), 0, 15); };
            int gas = (flags & 0x02) ? (mem_r8(pad + 84) & 15) : (btn & 0x04) ? 15 : 0;
            int brake = (flags & 0x04) ? (mem_r8(pad + 85) & 15) : (btn & 0x08) ? 15 : 0;
            gas = std::max(gas, steps(g_trig_gas));
            brake = std::max(brake, steps(g_trig_brake));
            mem_w8(pad + 84, (uint8_t)gas);
            mem_w8(pad + 85, (uint8_t)brake);
            mem_w8(pad + 82, (uint8_t)(flags | 0x06));
        }
    }
    orig(c);
    if (pad == PAD_PORT1 && src == 1) track_chassis(ctrl_vblank);
    // Debug: GT_FFBLOG=1 logs the chassis telemetry every physics tick.
    static const bool flog = dev_env("GT_FFBLOG") != nullptr;
    if (flog && pad == PAD_PORT1 && src == 1) {
        const CarTelemetry& t = dyn.t;
        rt_log(0, "ffb vb=%llu vl=%.2f vt=%.2f r=%.3f al=%.2f at=%.2f av=%.1f st=%.3f imp=%u/%.1f/%.2f",
               (unsigned long long)ctrl_vblank, t.v_long, t.v_lat, t.yaw_rate, t.a_long, t.a_lat, t.a_vert,
               t.steer_cmd, t.impact_seq, t.impact, t.impact_side);
    }
    // Debug: GT_TELEMETRY=1 logs the player's car and controls twice a second.
    static const bool tlog = dev_env("GT_TELEMETRY") != nullptr;
    static unsigned tn;
    if (tlog && pad == PAD_PORT1 && src == 1 && tn++ % 15 == 0) {
        rt_log(0, "telemetry vblank=%llu speed=%d rpm=%d gear=%d redline=%d full=%d | pad flags=%02x btn=%04x st=%d gas=%d brake=%d",
               (unsigned long long)ctrl_vblank, (int16_t)mem_r16(PLAYER_CAR + 76), (int16_t)mem_r16(PLAYER_CAR + 78),
               mem_r8(PLAYER_CAR + 72), (int16_t)mem_r16(PLAYER_CAR + 2344), (int16_t)mem_r16(PLAYER_CAR + 2348),
               mem_r8(pad + 82), mem_r16(pad + 80), (int8_t)mem_r8(pad + 83), mem_r8(pad + 84), mem_r8(pad + 85));
    }
}

// The player is driving: the race has read their controls in the last few
// vblanks (not while paused, in a replay or in the menus).
bool gt_player_driving() {
    uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
    return ctrl_vblank != ~0ull && now - ctrl_vblank <= 8;
}

CarTelemetry gt_car_telemetry() {
    CarTelemetry t;
    uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
    if (ctrl_vblank == ~0ull || now - ctrl_vblank > 8) return t;
    if (dyn.valid) t = dyn.t;
    t.driving = true;
    t.speed = (float)(int16_t)mem_r16(PLAYER_CAR + 76);
    t.rpm = (float)(int16_t)mem_r16(PLAYER_CAR + 78);
    t.redline = (float)(int16_t)mem_r16(PLAYER_CAR + 2344);
    t.full = (float)(int16_t)mem_r16(PLAYER_CAR + 2348);
    t.gear = (int)mem_r8(PLAYER_CAR + 72);
    uint8_t flags = mem_r8(PAD_PORT1 + 82);
    uint16_t btn = mem_r16(PAD_PORT1 + 80);
    t.gas = (flags & 0x02) ? (mem_r8(PAD_PORT1 + 84) & 15) / 15.0f : (btn & 0x04) ? 1.0f : 0.0f;
    t.brake = (flags & 0x04) ? (mem_r8(PAD_PORT1 + 85) & 15) / 15.0f : (btn & 0x08) ? 1.0f : 0.0f;
    // the car squares an analogue steer (0x80065488): show the lock it applies
    float sv = std::clamp((int8_t)mem_r8(PAD_PORT1 + 83) / 64.0f, -1.0f, 1.0f);
    t.steer = (flags & 0x01) ? sv * std::fabs(sv) : (btn & 0x01) ? -1.0f : (btn & 0x02) ? 1.0f : 0.0f;
    return t;
}

// ---- interior view
//
// 0x8001D8A0 (view) places the race camera: the car's position (+2228) plus an
// offset from the table at 0x8008F268 (int32 x, y, z per mode, 1/65536 m,
// rotated by the car), blending from mode view+258 to view+260. R1 cycles
// the modes; mode 0 is the in-car view at the car's centre, 0.8 m up, which
// follows the car's full rotation. With interior_view the mode-0 offset is
// moved to a driver's eye point (higher and further back) for the call, and
// the renderer draws a cockpit around the picture (render_d3d11.cpp).
namespace {
constexpr uint32_t CAM_OFFSETS = 0x8008F268u;
uint64_t interior_vblank = ~0ull;
bool look_back = false;   // view +255: the camera turned round (look back)
// the bumper stop in the R1 cycle (kept from race to race, like the game's own saved view)
bool bumper = false;
int last_mode = -1;
uint64_t cam_vblank = ~0ull;
}  // namespace

extern "C" void hook_race_camera(CPU* c, RecompFunc orig) {
    uint32_t view = c->r[4];
    // debug: GT_LOOKBACK=F looks back from vblank F on
    static const long long lb = [] { const char* e = dev_env("GT_LOOKBACK"); return e ? atoll(e) : -1LL; }();
    if (lb >= 0 && (long long)(c->cycles / CYCLES_PER_FRAME) >= lb && mem_r32(view + 180) == PLAYER_CAR) mem_w8(view + 255, 1);
    // frame capture for the course previews (GT_CAPTURE, gt_hud.cpp): no rear-view mirror
    // (option byte 0x800B63F8, read only by the mirror test 0x8002B9E4), the game's own in-car camera
    extern bool g_capture_clean;
    if (g_capture_clean) { mem_w8(0x800B63F8u, 0); orig(c); return; }
    uint64_t now = c->cycles / CYCLES_PER_FRAME;
    bool player = mem_r32(view + 180) == PLAYER_CAR;
    // With the cockpit on, R1 (0x8001DD28: mode 0 -> 1 -> 2 -> 0, written to +258 and +260 at
    // once) gets one more stop: cockpit, then the game's own bumper view (mode 0 as it was),
    // then 1, 2 and back to the cockpit. The first 0 -> 1 step is turned back into mode 0
    // with `bumper` set; the next one goes on to mode 1.
    if (g_cfg.interior_view && player) {
        int m = (int16_t)mem_r16(view + 260), m0 = (int16_t)mem_r16(view + 258);
        bool fresh = cam_vblank == ~0ull || now - cam_vblank > 8;   // a new race: no step
        if (!fresh && last_mode == 0 && m == 1 && m0 == 1) {
            if (!bumper) {
                bumper = true;
                mem_w16(view + 258, 0);
                mem_w16(view + 260, 0);
                mem_w8(view + 254, 1);   // the in-car flag the cycle sets for mode 0
                m = 0;
            } else {
                bumper = false;
            }
        } else if (!fresh && last_mode == 2 && m == 0) {
            bumper = false;
        }
        last_mode = m;
        cam_vblank = now;
    }
    bool inside = g_cfg.interior_view && !bumper && (int16_t)mem_r16(view + 260) == 0 &&
                  (int16_t)mem_r16(view + 258) == 0 && player;
    if (!inside) { orig(c); return; }
    uint32_t saved[3];
    for (int k = 0; k < 3; k++) saved[k] = mem_r32(CAM_OFFSETS + 4 * k);
    // looking back the eye moves to the car's centre line, so the rear window is square on
    look_back = (int8_t)mem_r8(view + 255) != 0;
    // interior_x is the left-hand drive seat; right-hand drive cars mirror it
    float seat_x = gt_player_lhd() ? g_cfg.interior_x : -g_cfg.interior_x;
    mem_w32(CAM_OFFSETS + 0, (uint32_t)(int32_t)((look_back ? 0.0f : seat_x) * 65536.0f));
    mem_w32(CAM_OFFSETS + 4, (uint32_t)(int32_t)(g_cfg.interior_y * 65536.0f));
    mem_w32(CAM_OFFSETS + 8, (uint32_t)(int32_t)(g_cfg.interior_z * 65536.0f));
    orig(c);
    for (int k = 0; k < 3; k++) mem_w32(CAM_OFFSETS + 4 * k, saved[k]);
    interior_vblank = c->cycles / CYCLES_PER_FRAME;
}

// The interior camera is on screen (the player driving, mode 0 settled).
bool gt_interior_active(float* steer) {
    uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
    if (interior_vblank == ~0ull || now - interior_vblank > 8) return false;
    CarTelemetry t = gt_car_telemetry();
    if (!t.driving) return false;
    if (steer) *steer = t.steer;
    return true;
}

// The interior view is looking back (through the rear window).
bool gt_interior_looking_back() { return look_back; }

void gt_controls_exec() {
    ctrl_vblank = ~0ull;
    dyn = Dyn{};
    interior_vblank = ~0ull;
    cam_vblank = ~0ull;
    last_mode = -1;
}

// ---- stable braking
//
// 0x8005DC38 (car list, count) is one physics tick for every car: brake and
// drive torque (0x80059CF8: front car +22 x spec +1216, rear +24 x +1220),
// wheel slip and the ABS, then the tyre forces and the body. Per wheel
// (car + 68 * w, w 0/1 front, 2/3 rear):
//   +152 s32 suspension load, +156 s32 grip load (0x8005C088, run before
//   this tick: the load through the car's load curve, x camber, x surface),
//   +160 s32 load x +172, +180 s16 slip ratio, +182 s16 lateral cap.
// Lateral force per axle (0x8005C624 -> car +1744 / +1748) is the slip-angle
// curve (spec +448 / +492, saturating, no drop past the peak) x each wheel's
// +156, capped by +182; 0x8005CD24 adds a sideslip term (+1752 / +1756) from
// +160. Yaw rate is car +1792 (0x8005D0DC).
//
// The load curve is practically linear (no tyre load sensitivity), and the
// game brakes at ~1.9 g, so braking moves about a third of the rear axle's
// grip to the front: the front bites, the rear lets go, and with any lock on
// the car spins towards the turn (headless, 10% lock from 100 mph: yaw rate
// 0.04 -> 1.5 rad/s while coasting holds 0.18). Rear-brake bias is a small
// part of it: no rear brake at all still doubled the yaw.
//
// With stable_braking, for human-driven cars, the shift of grip load towards
// the front axle beyond the car's static split is halved before the tick
// (both wheels of an axle scaled alike, the car's total kept). Lateral
// (roll) transfer, the static balance and acceleration squat are untouched,
// and so is braking power (the total is the same). The static split is the
// split while the car stands still (the grid), else a slow average while it
// is neither braking nor accelerating hard. Everything here comes from the
// car's own state, so replays stay exact while the setting is unchanged.
namespace {
constexpr uint32_t CAR_LIST = 0x800B6880u, RACE_CLOCK = 0x80093DBCu;
constexpr int CAR_STRIDE = 3380, MAX_CARS = 8;
constexpr double FORWARD_SHIFT_KEPT = 0.5;
struct Balance {
    bool valid = false;
    double front = 0.5;   // static front share of the grip load
    int32_t speed = 0;    // car +1724 last tick (1/4096 m/s)
} balance[MAX_CARS];
uint32_t balance_clock = 0;

void soften_forward_shift(uint32_t car, Balance& b) {
    int32_t g[4], l[4];
    for (int w = 0; w < 4; w++) {
        g[w] = (int32_t)mem_r32(car + 156 + 68 * w);
        l[w] = (int32_t)mem_r32(car + 160 + 68 * w);
    }
    double f = (double)g[0] + g[1], r = (double)g[2] + g[3];
    int32_t speed = (int32_t)mem_r32(car + 1724);
    int32_t dv = speed - b.speed;   // per tick (30 Hz): 1.5 m/s^2 = 0.05 m/s = 205
    b.speed = speed;
    if (f <= 0 || r <= 0) return;   // a wheel pair off the ground
    double share = f / (f + r);
    if (std::abs(speed) < 2048) b.front = share, b.valid = true;   // standing still (< 0.5 m/s)
    else if (!b.valid) b.front = share, b.valid = true;            // rolling start: first sample
    else if (std::abs(dv) < 205) b.front += (share - b.front) * 0.02;
    if (share <= b.front) return;   // weight going back (accelerating): the game's own
    double nf = (b.front + (share - b.front) * FORWARD_SHIFT_KEPT) * (f + r);
    double kf = nf / f, kr = (f + r - nf) / r;
    for (int w = 0; w < 4; w++) {
        double k = w < 2 ? kf : kr;
        mem_w32(car + 156 + 68 * w, (uint32_t)(int32_t)std::lround(g[w] * k));
        mem_w32(car + 160 + 68 * w, (uint32_t)(int32_t)std::lround(l[w] * k));
    }
}
}  // namespace

extern "C" void hook_car_dynamics(CPU* c, RecompFunc orig) {
    if (g_cfg.stable_braking) {
        uint32_t clk = mem_r32(RACE_CLOCK);
        if (clk < balance_clock)   // new race, restart or replay
            for (auto& b : balance) b = Balance{};
        balance_clock = clk;
        uint32_t list = c->r[4];
        int n = std::clamp((int)c->r[5], 0, MAX_CARS);
        for (int i = 0; i < n; i++) {
            uint32_t car = list + CAR_STRIDE * i + 40;
            if ((int8_t)mem_r8(car + 1689) == 0) soften_forward_shift(car, balance[i]);
        }
    }
    orig(c);
}
