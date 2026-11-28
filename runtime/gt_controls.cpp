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
#include <cstdlib>

bool gt_ai_autopilot(CPU* c, int& steer, int& gas, int& brake);   // gt_ai.cpp (debug)

float g_trig_gas = 0, g_trig_brake = 0;   // host gas / brake travel 0..1 (input.cpp)

namespace {
constexpr uint32_t PAD_PORT1 = 0x800BC1F0u;
constexpr uint32_t PLAYER_CAR = 0x800B6880u;
uint64_t ctrl_vblank = ~0ull;   // last vblank the player's controls were read
}  // namespace

extern "C" void hook_car_controls(CPU* c, RecompFunc orig) {
    uint32_t pad = c->r[5];
    int src = (int)c->r[6];
    if (pad == PAD_PORT1 && src == 1) {
        ctrl_vblank = c->cycles / CYCLES_PER_FRAME;
        int ap_steer, ap_gas, ap_brake;
        if (gt_ai_autopilot(c, ap_steer, ap_gas, ap_brake)) {   // debug: GT_AUTOPILOT (gt_ai.cpp)
            mem_w8(pad + 82, (uint8_t)(mem_r8(pad + 82) | 0x07));
            mem_w8(pad + 83, (uint8_t)(int8_t)ap_steer);
            mem_w8(pad + 84, (uint8_t)ap_gas);
            mem_w8(pad + 85, (uint8_t)ap_brake);
            mem_w16(pad + 80, mem_r16(pad + 80) & ~0x000Fu);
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
    // Debug: GT_TELEMETRY=1 logs the player's car and controls twice a second.
    static const bool tlog = getenv("GT_TELEMETRY") != nullptr;
    static unsigned tn;
    if (tlog && pad == PAD_PORT1 && src == 1 && tn++ % 15 == 0) {
        rt_log(0, "telemetry vblank=%llu speed=%d rpm=%d gear=%d redline=%d full=%d | pad flags=%02x btn=%04x st=%d gas=%d brake=%d",
               (unsigned long long)ctrl_vblank, (int16_t)mem_r16(PLAYER_CAR + 76), (int16_t)mem_r16(PLAYER_CAR + 78),
               mem_r8(PLAYER_CAR + 72), (int16_t)mem_r16(PLAYER_CAR + 2344), (int16_t)mem_r16(PLAYER_CAR + 2348),
               mem_r8(pad + 82), mem_r16(pad + 80), (int8_t)mem_r8(pad + 83), mem_r8(pad + 84), mem_r8(pad + 85));
    }
}

CarTelemetry gt_car_telemetry() {
    CarTelemetry t;
    uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
    if (ctrl_vblank == ~0ull || now - ctrl_vblank > 8) return t;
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
    t.steer = (flags & 0x01) ? (int8_t)mem_r8(PAD_PORT1 + 83) / 64.0f : (btn & 0x01) ? -1.0f : (btn & 0x02) ? 1.0f : 0.0f;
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
}  // namespace

extern "C" void hook_race_camera(CPU* c, RecompFunc orig) {
    uint32_t view = c->r[4];
    bool inside = g_cfg.interior_view && (int16_t)mem_r16(view + 260) == 0 && (int16_t)mem_r16(view + 258) == 0 &&
                  mem_r32(view + 180) == PLAYER_CAR;
    if (!inside) { orig(c); return; }
    uint32_t saved[3];
    for (int k = 0; k < 3; k++) saved[k] = mem_r32(CAM_OFFSETS + 4 * k);
    mem_w32(CAM_OFFSETS + 0, (uint32_t)(int32_t)(g_cfg.interior_x * 65536.0f));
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

void gt_controls_exec() {
    ctrl_vblank = ~0ull;
    interior_vblank = ~0ull;
}
