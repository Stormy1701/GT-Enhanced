// Player car controls and telemetry (gt_controls.cpp).
#pragma once

// Player car state for controller feedback. Valid while a race is being
// driven (the player's controls were read in the last few vblanks).
struct CarTelemetry {
    bool driving = false;
    float speed = 0;       // the game's speed value (car +76, mph as the HUD shows it)
    float rpm = 0, redline = 0, full = 0;
    int gear = 0;          // 0 = reverse
    float gas = 0, brake = 0, steer = 0;   // controls as the car got them (0..1, steer -1..1)
};

CarTelemetry gt_car_telemetry();
// Interior view on screen; *steer = steering -1..1.
bool gt_interior_active(float* steer);
