// Racing wheels over DirectInput: steering, pedals, buttons and force feedback.
#pragma once
#include <cstdint>
#include <string>

struct WheelState {
    bool connected = false;
    bool ffb = false;                // the device takes force feedback
    std::string name;
    float steer = 0;                 // -1 (full left) .. 1, after steer_lock / invert
    float rim = 0;                   // the rim's own position -1..1 over its whole rotation
    float gas = 0, brake = 0, clutch = 0;   // 0 released .. 1 pressed
    uint64_t buttons = 0;            // bit n = button n
    int pov = -1;                    // hat in degrees, -1 centred
    float axes[8] = {};              // raw axes -1..1: x y z rx ry rz s0 s1 (for the button mapper)
};

// Axis names as the ini uses them, in WheelState::axes order.
extern const char* const kWheelAxisNames[8];

// Force feedback for one frame, made from the player's car (host_win32.cpp).
// Lateral values: + = to the right.
struct WheelFfb {
    bool driving = false;    // a race is being driven (else a light centring spring)
    float v_long = 0;        // m/s forward
    float v_lat = 0;         // m/s sideways
    float yaw_rate = 0;      // rad/s
    float a_long = 0, a_lat = 0, a_vert = 0;   // m/s^2
    float steer_cmd = 0;     // the steering the car applies, -1..1
    unsigned impact_seq = 0; // changes on every hit
    float impact = 0;        // m/s of the last hit
    float impact_side = 0;   // -1..1 where it came from
    float rumble = 0;        // 0..1 the game's big motor (impacts, kerbs, gravel)
    float buzz = 0;          // 0..1 the game's small motor
};

void wheel_init(void* hwnd);
void wheel_poll(WheelState& out);
void wheel_devices_changed();   // WM_DEVICECHANGE: look for a newly plugged wheel
void wheel_ffb(const WheelFfb& f);
void wheel_set_focus(bool focused);
void wheel_shutdown();
// Launcher: a short push to one side (-1 left, 1 right) to check direction and strength.
void wheel_test_pulse(int dir);
