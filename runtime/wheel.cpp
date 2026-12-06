// Racing wheels over DirectInput 8: steering, pedals, buttons and force
// feedback (Logitech, Thrustmaster, Fanatec and other wheels with a Windows
// driver).
//
// The first device DirectInput reports as a driving controller is used (or
// the first whose name contains [wheel] device=). Steering, pedals and
// buttons feed the same virtual pad as the gamepads (input.cpp); buttons are
// bound per action like any other source (wheel.b<n>, wheel.hat_up ...),
// the steering is passed on without the gamepad dead zone and the pedals
// reach the game as independent analogue gas and brake (gt_controls.cpp).
//
// Force feedback is made from the car's own motion (gt_controls.cpp reads
// the chassis every physics tick) and replaces the wheel's auto-centre:
//
//   - self-aligning torque: the front tyres pull the rim toward the way they
//     are travelling. The front slip angle comes from the steering the car
//     applies, its body slip and yaw rate; the pull builds with speed and
//     cornering force and fades past the tyres' peak, so understeer goes
//     light and a sliding rear swings the rim into the counter-steer;
//   - weight from load: braking loads the front (heavier), lift-off and
//     wheelspin unload it;
//   - hits: a jolt toward the side that was hit, sized by the change in
//     speed; wall scrapes, kerbs and gravel come through as vibration with
//     the game's own DualShock motors;
//   - a soft lock at the car's steering lock when the wheel turns further
//     (steer_lock), friction and damping for weight at parking speed, and a
//     light centring spring in menus.
//
// Every part has its own strength in [wheel] and on the launcher's Wheel
// page; min_force lifts small forces past a geared wheel's dead zone.
#define WIN32_LEAN_AND_MEAN
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include "rt.h"
#include "wheel.h"

int config_int(const char* key, int def);
std::string config_str(const char* key, const char* def);

const char* const kWheelAxisNames[8] = {"x", "y", "z", "rx", "ry", "rz", "s0", "s1"};

namespace {

IDirectInput8W* di;
IDirectInputDevice8W* dev;
HWND wnd;
bool focused = true;
bool has_ffb;
IDirectInputEffect *fx_constant, *fx_spring, *fx_damper, *fx_friction, *fx_periodic;
std::string dev_name;
uint64_t next_scan;       // GetTickCount64 of the next device scan
int pedal_mode[3];        // per pedal: 0 auto, 1 inverted (released = max), 2 normal
bool pedal_known[3];      // auto: rest position seen
bool pedal_inv[3];
float rim_pos;            // last rim position -1..1 (soft lock)
float rim_vel;            // rim speed, full rotations per second (damping of the soft lock)

// force feedback state
struct Ffb {
    float a_lat = 0;          // smoothed lateral acceleration
    float align = 0;          // smoothed aligning force
    float jolt = 0;           // current hit jolt (signed)
    float scrape = 0;         // vibration from small hits
    unsigned seq = 0;
    bool seq_init = false;
    uint64_t pulse_until = 0; // launcher test
    int pulse_dir = 0;
    LONG last_const = INT32_MIN, last_mag = -1, last_period = 0;
    float last_spring = -1, last_damper = -1, last_friction = -1;
} ffb;

std::string narrow(const wchar_t* w) {
    char b[MAX_PATH * 2];
    WideCharToMultiByte(CP_UTF8, 0, w, -1, b, sizeof b, nullptr, nullptr);
    return b;
}

std::string lower(std::string s) {
    for (char& ch : s) ch = (char)tolower((unsigned char)ch);
    return s;
}

float pct(const char* key, int def, int max = 200) { return std::clamp(config_int(key, def), 0, max) / 100.0f; }

struct Pick { GUID guid; bool found; std::string name; };

BOOL CALLBACK enum_dev(const DIDEVICEINSTANCEW* d, void* ctx) {
    Pick& p = *(Pick*)ctx;
    std::string want = lower(config_str("wheel.device", ""));
    std::string name = narrow(d->tszProductName);
    bool driving = GET_DIDEVICE_TYPE(d->dwDevType) == DI8DEVTYPE_DRIVING;
    bool match = !want.empty() ? lower(name).find(want) != std::string::npos : driving;
    if (!match) return DIENUM_CONTINUE;
    p.guid = d->guidInstance;
    p.found = true;
    p.name = name;
    return DIENUM_STOP;
}

void release_effects() {
    for (IDirectInputEffect** e : {&fx_constant, &fx_spring, &fx_damper, &fx_friction, &fx_periodic})
        if (*e) { (*e)->Stop(); (*e)->Release(); *e = nullptr; }
    ffb = Ffb{};
}

void close_device() {
    release_effects();
    if (dev) { dev->Unacquire(); dev->Release(); dev = nullptr; }
    has_ffb = false;
    dev_name.clear();
}

void set_range(DWORD obj) {
    DIPROPRANGE r{};
    r.diph.dwSize = sizeof r;
    r.diph.dwHeaderSize = sizeof r.diph;
    r.diph.dwHow = DIPH_BYOFFSET;
    r.diph.dwObj = obj;
    r.lMin = -10000;
    r.lMax = 10000;
    dev->SetProperty(DIPROP_RANGE, &r.diph);
    DIPROPDWORD dz{};
    dz.diph.dwSize = sizeof dz;
    dz.diph.dwHeaderSize = sizeof dz.diph;
    dz.diph.dwHow = DIPH_BYOFFSET;
    dz.diph.dwObj = obj;
    dz.dwData = 0;
    dev->SetProperty(DIPROP_DEADZONE, &dz.diph);
}

// One-axis effect on the steering axis.
IDirectInputEffect* make_effect(const GUID& g, void* params, DWORD size) {
    DWORD axes[1] = {DIJOFS_X};
    LONG dir[1] = {1};
    DIEFFECT e{};
    e.dwSize = sizeof e;
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.dwDuration = INFINITE;
    e.dwGain = DI_FFNOMINALMAX;
    e.dwTriggerButton = DIEB_NOTRIGGER;
    e.dwSamplePeriod = 0;
    e.cAxes = 1;
    e.rgdwAxes = axes;
    e.rglDirection = dir;
    e.cbTypeSpecificParams = size;
    e.lpvTypeSpecificParams = params;
    IDirectInputEffect* fx = nullptr;
    if (FAILED(dev->CreateEffect(g, &e, &fx, nullptr))) return nullptr;
    return fx;
}

void make_effects() {
    DICONDITION cond{};
    fx_spring = make_effect(GUID_Spring, &cond, sizeof cond);
    fx_damper = make_effect(GUID_Damper, &cond, sizeof cond);
    fx_friction = make_effect(GUID_Friction, &cond, sizeof cond);
    DICONSTANTFORCE cf{0};
    fx_constant = make_effect(GUID_ConstantForce, &cf, sizeof cf);
    DIPERIODIC per{};
    per.dwPeriod = 40000;
    fx_periodic = make_effect(GUID_Sine, &per, sizeof per);
    rt_log(0, "wheel: effects%s%s%s%s%s", fx_constant ? " constant" : "", fx_spring ? " spring" : "",
           fx_damper ? " damper" : "", fx_friction ? " friction" : "", fx_periodic ? " periodic" : "");
}

bool acquire() {
    if (!dev) return false;
    HRESULT h = dev->Acquire();
    if (FAILED(h) && h != DI_NOEFFECT) return false;
    if (has_ffb && !fx_spring && !fx_constant) {
        // the wheel's own auto-centre off: the forces below replace it
        DIPROPDWORD ac{};
        ac.diph.dwSize = sizeof ac;
        ac.diph.dwHeaderSize = sizeof ac.diph;
        ac.diph.dwHow = DIPH_DEVICE;
        ac.dwData = DIPROPAUTOCENTER_OFF;
        dev->Unacquire();
        dev->SetProperty(DIPROP_AUTOCENTER, &ac.diph);
        dev->Acquire();
        make_effects();
    }
    // (re)start the effects: losing the foreground stops them
    for (IDirectInputEffect* e : {fx_constant, fx_spring, fx_damper, fx_friction, fx_periodic})
        if (e) e->Start(1, 0);
    ffb.last_const = INT32_MIN, ffb.last_mag = -1;
    ffb.last_spring = ffb.last_damper = ffb.last_friction = -1;
    return true;
}

void open_device() {
    if (!di || config_int("wheel.enabled", 1) == 0) return;
    Pick p{};
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, enum_dev, &p, DIEDFL_ATTACHEDONLY);
    if (!p.found) return;
    if (FAILED(di->CreateDevice(p.guid, &dev, nullptr))) { dev = nullptr; return; }
    dev->SetDataFormat(&c_dfDIJoystick2);
    DIDEVCAPS caps{};
    caps.dwSize = sizeof caps;
    dev->GetCapabilities(&caps);
    has_ffb = (caps.dwFlags & DIDC_FORCEFEEDBACK) && config_int("wheel.ffb", 100) > 0;
    DWORD level = has_ffb ? (DISCL_EXCLUSIVE | DISCL_FOREGROUND) : (DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
    if (FAILED(dev->SetCooperativeLevel(wnd, level))) {
        has_ffb = false;
        dev->SetCooperativeLevel(wnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
    }
    for (DWORD o : {(DWORD)DIJOFS_X, (DWORD)DIJOFS_Y, (DWORD)DIJOFS_Z, (DWORD)DIJOFS_RX, (DWORD)DIJOFS_RY, (DWORD)DIJOFS_RZ, (DWORD)DIJOFS_SLIDER(0),
                    (DWORD)DIJOFS_SLIDER(1)})
        set_range(o);
    dev_name = p.name;
    const char* keys[3] = {"wheel.gas_pedal", "wheel.brake_pedal", "wheel.clutch_pedal"};
    for (int i = 0; i < 3; i++) {
        std::string m = config_str(keys[i], config_str("wheel.pedals", "auto").c_str());
        pedal_mode[i] = m == "inverted" ? 1 : m == "normal" ? 2 : 0;
        pedal_known[i] = pedal_mode[i] != 0;
        pedal_inv[i] = pedal_mode[i] == 1;
    }
    rt_log(0, "wheel: %s%s", dev_name.c_str(), has_ffb ? " (force feedback)" : "");
    acquire();
}

LONG raw_axis(const DIJOYSTATE2& s, int i) {
    switch (i) {
    case 0: return s.lX;
    case 1: return s.lY;
    case 2: return s.lZ;
    case 3: return s.lRx;
    case 4: return s.lRy;
    case 5: return s.lRz;
    case 6: return s.rglSlider[0];
    default: return s.rglSlider[1];
    }
}

// Axis by name: x y z rx ry rz s0 s1, value -1..1.
float axis_value(const DIJOYSTATE2& s, const std::string& n) {
    for (int i = 0; i < 8; i++)
        if (n == kWheelAxisNames[i]) return std::clamp(raw_axis(s, i) / 10000.0f, -1.0f, 1.0f);
    return -2.0f;   // none
}

float pedal(const DIJOYSTATE2& s, const char* key, const char* def, int i) {
    float v = axis_value(s, config_str(key, def));
    if (v < -1.5f) return 0.0f;
    if (!pedal_known[i]) {
        // auto: a pedal at rest sits at one end of its travel
        if (std::fabs(v) < 0.9f) return 0.0f;
        pedal_inv[i] = v > 0;
        pedal_known[i] = true;
    }
    float p = pedal_inv[i] ? (1.0f - v) * 0.5f : (v + 1.0f) * 0.5f;
    return std::clamp(p, 0.0f, 1.0f);
}

void set_condition(IDirectInputEffect* e, float k, float& last) {
    if (!e || std::fabs(k - last) < 0.004f) return;
    last = k;
    DICONDITION c{};
    LONG coef = (LONG)std::clamp(k * 10000.0f, 0.0f, 10000.0f);
    c.lPositiveCoefficient = c.lNegativeCoefficient = coef;
    c.dwPositiveSaturation = c.dwNegativeSaturation = 10000;
    DIEFFECT e2{};
    e2.dwSize = sizeof e2;
    e2.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e2.cbTypeSpecificParams = sizeof c;
    e2.lpvTypeSpecificParams = &c;
    e->SetParameters(&e2, DIEP_TYPESPECIFICPARAMS);
}

// + = push the rim to the right. DirectInput gives the direction a force
// comes from, so a positive magnitude on +X pushes left.
void set_constant(float f) {
    if (!fx_constant) return;
    if (config_int("wheel.ffb_invert", 0)) f = -f;
    if (config_int("wheel.invert_steering", 0)) f = -f;   // forces are worked out in the game's left / right
    LONG m = (LONG)std::lround(std::clamp(-f, -1.0f, 1.0f) * 10000.0f);
    if (std::abs(m - ffb.last_const) < 30 && !(m == 0 && ffb.last_const != 0)) return;
    ffb.last_const = m;
    DICONSTANTFORCE cf{m};
    DIEFFECT e{};
    e.dwSize = sizeof e;
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.cbTypeSpecificParams = sizeof cf;
    e.lpvTypeSpecificParams = &cf;
    fx_constant->SetParameters(&e, DIEP_TYPESPECIFICPARAMS);
}

void set_periodic(float mag, DWORD period_us) {
    if (!fx_periodic) return;
    LONG m = (LONG)std::lround(std::clamp(mag, 0.0f, 1.0f) * 10000.0f);
    bool to_zero = m == 0 && ffb.last_mag != 0;
    if (std::abs(m - ffb.last_mag) < 60 && (LONG)period_us == ffb.last_period && !to_zero) return;
    ffb.last_mag = m;
    ffb.last_period = (LONG)period_us;
    DIPERIODIC p{};
    p.dwMagnitude = (DWORD)m;
    p.dwPeriod = period_us;
    DIEFFECT e{};
    e.dwSize = sizeof e;
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.cbTypeSpecificParams = sizeof p;
    e.lpvTypeSpecificParams = &p;
    fx_periodic->SetParameters(&e, DIEP_TYPESPECIFICPARAMS);
}

// Tyre aligning moment against slip angle: linear at first, peaks at the
// tyre's limit and falls away beyond it (the pneumatic trail collapses).
float aligning_curve(float alpha) {
    constexpr float PEAK = 0.11f;   // rad
    float x = alpha / PEAK;
    return x * std::exp(0.5f * (1.0f - x * x));   // 1 at the peak
}

}  // namespace

void wheel_init(void* hwnd) {
    wnd = (HWND)hwnd;
    next_scan = 0;
    focused = true;
    if (config_int("wheel.enabled", 1) == 0) return;
    if (FAILED(DirectInput8Create(GetModuleHandle(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, (void**)&di, nullptr)))
        di = nullptr;
}

void wheel_set_focus(bool f) {
    focused = f;
    if (dev && f) acquire();
}

void wheel_devices_changed() { next_scan = GetTickCount64() + 500; }   // let the device settle

void wheel_poll(WheelState& out) {
    out = WheelState{};
    if (!di) return;
    uint64_t now = GetTickCount64();
    // Enumerating DirectInput devices blocks for ~100 ms, so it runs at start
    // and after Windows reports a device change (wheel_devices_changed), never
    // on a timer: a scan every few seconds stuttered the game.
    if (!dev && now >= next_scan) {
        next_scan = UINT64_MAX;
        open_device();
    }
    if (!dev) return;
    if (FAILED(dev->Poll())) {
        if (!acquire()) {
            out.connected = true;   // still attached, just not ours while unfocused
            out.ffb = has_ffb;
            out.name = dev_name;
            return;
        }
        dev->Poll();
    }
    DIJOYSTATE2 s{};
    HRESULT h = dev->GetDeviceState(sizeof s, &s);
    if (h == DIERR_UNPLUGGED || h == DIERR_NOTINITIALIZED) { close_device(); return; }
    if (FAILED(h)) { acquire(); return; }
    out.connected = true;
    out.ffb = has_ffb;
    out.name = dev_name;
    for (int i = 0; i < 8; i++) out.axes[i] = std::clamp(raw_axis(s, i) / 10000.0f, -1.0f, 1.0f);
    float st = axis_value(s, config_str("wheel.steer_axis", "x"));
    if (st < -1.5f) st = 0;
    if (config_int("wheel.invert_steering", 0)) st = -st;
    static uint64_t last_t;
    if (last_t && now > last_t) rim_vel = 0.7f * rim_vel + 0.3f * (st - rim_pos) * 1000.0f / (float)(now - last_t) * 0.5f;
    last_t = now;
    rim_pos = st;
    out.rim = st;
    // optional: a narrower lock than the wheel's (degrees of rim travel for full lock)
    int range = config_int("wheel.rotation", 900), lock = config_int("wheel.steer_lock", 0);
    if (lock > 0 && range > 0) st = std::clamp(st * (float)range / (float)lock, -1.0f, 1.0f);
    out.steer = st;
    out.gas = pedal(s, "wheel.gas_axis", "y", 0);
    out.brake = pedal(s, "wheel.brake_axis", "rz", 1);
    out.clutch = pedal(s, "wheel.clutch_axis", "s0", 2);
    for (int i = 0; i < 64; i++)
        if (s.rgbButtons[i] & 0x80) out.buttons |= 1ull << i;
    DWORD pov = s.rgdwPOV[0];
    out.pov = (LOWORD(pov) == 0xFFFF) ? -1 : (int)(pov / 100);
}

void wheel_test_pulse(int dir) {
    ffb.pulse_dir = dir;
    ffb.pulse_until = GetTickCount64() + 350;
}

void wheel_ffb(const WheelFfb& f) {
    if (!dev || !has_ffb) return;
    float gain = pct("wheel.ffb", 100);
    if (!focused) gain = 0;
    const float self_align = pct("wheel.self_align", 100), spring_k = pct("wheel.spring", 100),
                damper_k = pct("wheel.damper", 100), friction_k = pct("wheel.friction", 100),
                road_k = pct("wheel.road_feel", 100), hit_k = pct("wheel.collisions", 100);
    float speed = std::fabs(f.v_long);
    float s01 = std::clamp(speed / 45.0f, 0.0f, 1.0f);   // 0..1 of a fast road speed (~160 km/h)
    float force = 0, spring = 0.10f, damper = 0.12f, friction = 0, shake = 0;
    DWORD period = 40000;

    if (f.driving) {
        // --- self-aligning torque from the front tyres
        float fwd = std::max(speed, 0.5f);
        float beta = speed > 1.5f ? std::atan2(f.v_lat, fwd) : 0.0f;   // body slip
        constexpr float LOCK = 0.70f;        // rad of road-wheel angle at full steering (fitted to the game's turning)
        constexpr float FRONT = 1.25f;       // m from the centre of mass to the front axle
        float front_dir = beta + (speed > 1.5f ? FRONT * f.yaw_rate / fwd : 0.0f);   // way the front axle travels
        float alpha = f.steer_cmd * LOCK - front_dir;                                  // front slip angle
        if (f.v_long < -0.5f) alpha = -alpha * 0.4f;   // reversing: the castor works backwards, and weakly
        // builds with speed; little at a crawl, where the friction below gives the weight
        float build = std::sqrt(std::clamp(speed / 14.0f, 0.0f, 1.0f)) * std::clamp(speed / 3.0f, 0.0f, 1.0f);
        // weight transfer: braking loads the front, accelerating unloads it
        float load = std::clamp(1.0f - 0.035f * f.a_long, 0.65f, 1.45f);
        ffb.a_lat += (f.a_lat - ffb.a_lat) * 0.25f;
        // past the peak the tyre lets go: understeer goes light
        float grip = 1.0f - std::clamp((std::fabs(alpha) - 0.11f) / 0.25f, 0.0f, 0.65f);
        float sat = -0.62f * aligning_curve(alpha) * build * load;
        float lateral = -0.38f * std::tanh(ffb.a_lat / 11.0f) * grip;   // cornering force through the castor
        float align = (sat + lateral) * self_align;
        ffb.align += (align - ffb.align) * 0.45f;
        force += ffb.align;

        // --- hits: a jolt toward the side that was hit; scrapes shake
        if (!ffb.seq_init) ffb.seq = f.impact_seq, ffb.seq_init = true;
        if (f.impact_seq != ffb.seq) {
            ffb.seq = f.impact_seq;
            if (f.impact >= 3.0f) {
                float side = std::fabs(f.impact_side) > 0.25f ? (f.impact_side > 0 ? 1.0f : -1.0f)
                                                              : (ffb.jolt > 0 ? -1.0f : 1.0f);   // head-on: a shake
                ffb.jolt = side * std::clamp((f.impact - 2.0f) / 10.0f, 0.3f, 1.0f) * hit_k;
            } else {
                ffb.scrape = std::max(ffb.scrape, std::clamp(f.impact / 3.0f, 0.15f, 0.6f));
            }
        }
        force += ffb.jolt;
        ffb.jolt *= 0.80f;
        if (std::fabs(ffb.jolt) < 0.01f) ffb.jolt = 0;

        // --- conditions: a little castor spring at speed, weight at parking speed
        spring = (0.04f + 0.14f * s01) * spring_k;
        damper = (0.10f + 0.12f * (1.0f - s01)) * damper_k;
        friction = 0.30f * std::max(0.0f, 1.0f - speed / 6.0f) * friction_k + 0.04f * friction_k;

        // --- vibration: the game's motors, scrapes, bumps
        float bump = std::clamp((std::fabs(f.a_vert) - 6.0f) / 40.0f, 0.0f, 0.5f);
        float game = std::clamp(f.rumble * 0.7f + f.buzz * 0.2f, 0.0f, 1.0f);
        shake = std::max({game, ffb.scrape, bump}) * road_k * 0.6f;
        period = ffb.scrape > game ? 33000 : f.rumble > f.buzz ? 50000 : 25000;   // 30 Hz scrape, 20 Hz thump, 40 Hz buzz
        ffb.scrape *= 0.85f;
        if (ffb.scrape < 0.02f) ffb.scrape = 0;
    } else {
        ffb.a_lat = ffb.align = ffb.jolt = ffb.scrape = 0;
        spring *= spring_k;
        damper *= damper_k;
    }

    // --- soft lock: a wall where the car's steering runs out
    int range = config_int("wheel.rotation", 900), lock = config_int("wheel.steer_lock", 0);
    if (config_int("wheel.soft_lock", 1) && lock > 0 && range > lock) {
        float edge = (float)lock / (float)range;
        float over = std::fabs(rim_pos) - edge;
        if (over > 0) {
            // a stiff spring past the edge, firmer while the rim is still moving outward
            float out_speed = std::max(0.0f, rim_vel * (rim_pos > 0 ? 1.0f : -1.0f));
            float push = std::clamp(over / 0.02f + out_speed * 0.5f, 0.0f, 1.0f) * 0.9f;
            force -= (rim_pos > 0 ? 1.0f : -1.0f) * push / std::max(gain, 0.05f);   // full strength whatever the gain
        }
    }

    // --- launcher test pulse
    if (ffb.pulse_until && GetTickCount64() < ffb.pulse_until) force = 0.6f * (float)ffb.pulse_dir, gain = std::max(gain, 0.5f);
    else ffb.pulse_until = 0;

    force *= gain;
    // lift small forces past a geared wheel's dead zone
    float minf = pct("wheel.min_force", 0, 50);
    if (minf > 0 && std::fabs(force) > 0.003f) force = (force > 0 ? 1 : -1) * (minf + (1.0f - minf) * std::fabs(force));
    set_constant(force);
    set_condition(fx_spring, spring * gain, ffb.last_spring);
    set_condition(fx_damper, damper * gain, ffb.last_damper);
    set_condition(fx_friction, friction * gain, ffb.last_friction);
    set_periodic(shake * gain, period);
    static const bool log = dev_env("GT_FFBLOG") != nullptr;
    static unsigned n;
    if (log && f.driving && n++ % 6 == 0)
        rt_log(0, "wheel ffb: force=%.3f align=%.3f jolt=%.2f spring=%.2f damper=%.2f friction=%.2f shake=%.2f", force,
               ffb.align, ffb.jolt, spring, damper, friction, shake);
}

void wheel_shutdown() {
    close_device();
    if (di) { di->Release(); di = nullptr; }
}
