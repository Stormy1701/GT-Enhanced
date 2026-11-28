// Racing wheels over DirectInput: steering, pedals, buttons and force feedback.
#pragma once
#include <cstdint>
#include <string>

struct WheelState {
    bool connected = false;
    std::string name;
    float steer = 0;                 // -1 (full left) .. 1
    float gas = 0, brake = 0, clutch = 0;   // 0 released .. 1 pressed
    uint64_t buttons = 0;            // bit n = button n
    int pov = -1;                    // hat in degrees, -1 centred
};

// Force feedback for the frame, made from the player's car (host_win32.cpp).
struct WheelFfb {
    bool driving = false;   // a race is being driven (else a light centring spring)
    float speed = 0;        // 0..1 of a fast road speed
    float load = 0;         // 0..1 how hard the car is working (grip / braking)
    float rumble = 0;       // 0..1 the game's big motor (impacts, kerbs, gravel)
    float buzz = 0;         // 0..1 the game's small motor
};

void wheel_init(void* hwnd);
void wheel_poll(WheelState& out);
void wheel_devices_changed();   // WM_DEVICECHANGE: look for a newly plugged wheel
void wheel_ffb(const WheelFfb& f);
void wheel_set_focus(bool focused);
void wheel_shutdown();
