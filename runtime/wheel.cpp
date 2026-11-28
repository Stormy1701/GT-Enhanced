// Racing wheels over DirectInput 8: steering, pedals, buttons and force
// feedback (Logitech, Thrustmaster, Fanatec and other wheels with a Windows
// driver).
//
// The first device DirectInput reports as a driving controller is used (or
// the first whose name contains [wheel] device=). Steering, pedals and
// buttons feed the same virtual pad as the gamepads (input.cpp), so every
// binding in gtrecomp.ini keeps working; the steering is passed on without
// the gamepad dead zone and the pedals reach the game as independent
// analogue gas and brake (gt_controls.cpp).
//
// Force feedback replaces the wheel's own auto-centre with:
//   - a centring spring that firms up with speed (the tyres' self-aligning
//     pull) and goes light when the car is not driving,
//   - a damper for weight at low speed,
//   - a periodic effect carrying the game's DualShock motors: impacts,
//     kerbs and gravel come through the rim like they do through the pad.
#define WIN32_LEAN_AND_MEAN
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include "rt.h"
#include "wheel.h"

int config_int(const char* key, int def);
std::string config_str(const char* key, const char* def);

namespace {

IDirectInput8W* di;
IDirectInputDevice8W* dev;
HWND wnd;
bool focused = true;
bool has_ffb;
IDirectInputEffect *fx_spring, *fx_damper, *fx_periodic;
std::string dev_name;
uint64_t next_scan;       // GetTickCount64 of the next device scan
int pedal_mode[3];        // per pedal: 0 auto, 1 inverted (released = max), 2 normal
bool pedal_known[3];      // auto: rest position seen
bool pedal_inv[3];

std::string narrow(const wchar_t* w) {
    char b[MAX_PATH * 2];
    WideCharToMultiByte(CP_UTF8, 0, w, -1, b, sizeof b, nullptr, nullptr);
    return b;
}

std::string lower(std::string s) {
    for (char& ch : s) ch = (char)tolower((unsigned char)ch);
    return s;
}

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
    for (IDirectInputEffect** e : {&fx_spring, &fx_damper, &fx_periodic})
        if (*e) { (*e)->Stop(); (*e)->Release(); *e = nullptr; }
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

IDirectInputEffect* make_condition(const GUID& g) {
    DWORD axes[1] = {DIJOFS_X};
    LONG dir[1] = {0};
    DICONDITION cond{};
    DIEFFECT e{};
    e.dwSize = sizeof e;
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.dwDuration = INFINITE;
    e.dwGain = DI_FFNOMINALMAX;
    e.dwTriggerButton = DIEB_NOTRIGGER;
    e.cAxes = 1;
    e.rgdwAxes = axes;
    e.rglDirection = dir;
    e.cbTypeSpecificParams = sizeof cond;
    e.lpvTypeSpecificParams = &cond;
    IDirectInputEffect* fx = nullptr;
    if (FAILED(dev->CreateEffect(g, &e, &fx, nullptr))) return nullptr;
    return fx;
}

IDirectInputEffect* make_periodic() {
    DWORD axes[1] = {DIJOFS_X};
    LONG dir[1] = {0};
    DIPERIODIC per{};
    per.dwPeriod = 40000;   // 25 Hz
    DIEFFECT e{};
    e.dwSize = sizeof e;
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.dwDuration = INFINITE;
    e.dwGain = DI_FFNOMINALMAX;
    e.dwTriggerButton = DIEB_NOTRIGGER;
    e.cAxes = 1;
    e.rgdwAxes = axes;
    e.rglDirection = dir;
    e.cbTypeSpecificParams = sizeof per;
    e.lpvTypeSpecificParams = &per;
    IDirectInputEffect* fx = nullptr;
    if (FAILED(dev->CreateEffect(GUID_Sine, &e, &fx, nullptr))) return nullptr;
    return fx;
}

bool acquire() {
    if (!dev) return false;
    HRESULT h = dev->Acquire();
    if (FAILED(h) && h != DI_NOEFFECT) return false;
    if (has_ffb && !fx_spring) {
        // the wheel's own auto-centre off: the spring below replaces it
        DIPROPDWORD ac{};
        ac.diph.dwSize = sizeof ac;
        ac.diph.dwHeaderSize = sizeof ac.diph;
        ac.diph.dwHow = DIPH_DEVICE;
        ac.dwData = DIPROPAUTOCENTER_OFF;
        dev->Unacquire();
        dev->SetProperty(DIPROP_AUTOCENTER, &ac.diph);
        dev->Acquire();
        fx_spring = make_condition(GUID_Spring);
        fx_damper = make_condition(GUID_Damper);
        fx_periodic = make_periodic();
    }
    // (re)start the effects: losing the foreground stops them
    for (IDirectInputEffect* e : {fx_spring, fx_damper, fx_periodic})
        if (e) e->Start(1, 0);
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

// Axis by name: x y z rx ry rz s0 s1, value -1..1.
float axis_value(const DIJOYSTATE2& s, const std::string& n) {
    LONG v = 0;
    if (n == "x") v = s.lX;
    else if (n == "y") v = s.lY;
    else if (n == "z") v = s.lZ;
    else if (n == "rx") v = s.lRx;
    else if (n == "ry") v = s.lRy;
    else if (n == "rz") v = s.lRz;
    else if (n == "s0") v = s.rglSlider[0];
    else if (n == "s1") v = s.rglSlider[1];
    else return -2.0f;   // none
    return std::clamp(v / 10000.0f, -1.0f, 1.0f);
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

}  // namespace

void wheel_init(void* hwnd) {
    wnd = (HWND)hwnd;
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
    out.name = dev_name;
    float st = axis_value(s, config_str("wheel.steer_axis", "x"));
    if (st < -1.5f) st = 0;
    // optional: a narrower lock than the wheel's (degrees of rim travel for full lock)
    int range = config_int("wheel.rotation", 900), lock = config_int("wheel.steer_lock", 0);
    if (lock > 0 && range > 0) st = std::clamp(st * (float)range / (float)lock, -1.0f, 1.0f);
    if (config_int("wheel.invert_steering", 0)) st = -st;
    out.steer = st;
    out.gas = pedal(s, "wheel.gas_axis", "y", 0);
    out.brake = pedal(s, "wheel.brake_axis", "rz", 1);
    out.clutch = pedal(s, "wheel.clutch_axis", "s0", 2);
    for (int i = 0; i < 64 && i < 128; i++)
        if (s.rgbButtons[i] & 0x80) out.buttons |= 1ull << i;
    DWORD pov = s.rgdwPOV[0];
    out.pov = (LOWORD(pov) == 0xFFFF) ? -1 : (int)(pov / 100);
}

void wheel_ffb(const WheelFfb& f) {
    if (!dev || !has_ffb || !fx_spring) return;
    float gain = std::clamp(config_int("wheel.ffb", 100) / 100.0f, 0.0f, 2.0f);
    if (!focused) gain = 0;
    // centring: light in menus and at a standstill, firm at speed and under load
    float spring = f.driving ? 0.12f + 0.55f * std::sqrt(std::clamp(f.speed, 0.0f, 1.0f)) : 0.10f;
    if (f.driving) spring *= 1.0f - 0.35f * std::clamp(1.0f - f.load, 0.0f, 1.0f) * f.speed;   // lighter when the car slides
    spring *= config_int("wheel.spring", 100) / 100.0f;
    float damper = f.driving ? 0.25f * (1.0f - 0.6f * std::clamp(f.speed, 0.0f, 1.0f)) : 0.15f;
    damper *= config_int("wheel.damper", 100) / 100.0f;
    float shake = std::clamp(f.rumble * 0.8f + f.buzz * 0.25f, 0.0f, 1.0f) * config_int("wheel.road_feel", 100) / 100.0f;
    auto set_cond = [&](IDirectInputEffect* e, float k) {
        if (!e) return;
        static_assert(sizeof(LONG) == 4);
        DICONDITION c{};
        LONG coef = (LONG)std::clamp(k * gain * 10000.0f, 0.0f, 10000.0f);
        c.lPositiveCoefficient = c.lNegativeCoefficient = coef;
        c.dwPositiveSaturation = c.dwNegativeSaturation = (DWORD)std::clamp(coef * 2, (LONG)0, (LONG)10000);
        DIEFFECT e2{};
        e2.dwSize = sizeof e2;
        e2.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
        e2.cbTypeSpecificParams = sizeof c;
        e2.lpvTypeSpecificParams = &c;
        e->SetParameters(&e2, DIEP_TYPESPECIFICPARAMS);
    };
    static float last_spring = -1, last_damper = -1, last_shake = -1;
    if (std::fabs(spring - last_spring) > 0.005f || gain == 0) { set_cond(fx_spring, spring); last_spring = spring; }
    if (std::fabs(damper - last_damper) > 0.005f || gain == 0) { set_cond(fx_damper, damper); last_damper = damper; }
    if (fx_periodic && (std::fabs(shake - last_shake) > 0.01f || gain == 0)) {
        DIPERIODIC p{};
        p.dwMagnitude = (DWORD)std::clamp(shake * gain * 6000.0f, 0.0f, 10000.0f);
        p.dwPeriod = f.rumble > f.buzz ? 50000 : 25000;   // 20 Hz thumps, 40 Hz buzz
        DIEFFECT e{};
        e.dwSize = sizeof e;
        e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
        e.cbTypeSpecificParams = sizeof p;
        e.lpvTypeSpecificParams = &p;
        fx_periodic->SetParameters(&e, DIEP_TYPESPECIFICPARAMS);
        last_shake = shake;
    }
}

void wheel_shutdown() {
    close_device();
    if (di) { di->Release(); di = nullptr; }
}
