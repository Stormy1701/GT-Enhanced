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
    // Chassis, in the car's frame (right / forward), from the last physics tick:
    float v_long = 0, v_lat = 0;   // m/s (lateral: + = sliding to the right)
    float yaw_rate = 0;            // rad/s, + = turning right
    float a_long = 0, a_lat = 0;   // m/s^2 (lateral: + = pushed to the right, a right-hand turn)
    float a_vert = 0;              // m/s^2, vertical (bumps, kerbs, landings)
    float steer_cmd = 0;           // the steering the car applies (-1..1, + = right; the game's speed-sensitive lock)
    unsigned impact_seq = 0;       // counts hits (a jump in velocity no tyre can make)
    float impact = 0;              // m/s of the last hit
    float impact_side = 0;         // -1..1: where it came from (+ = the right side), 0 = head-on / from behind
};

CarTelemetry gt_car_telemetry();
// Interior view on screen; *steer = steering -1..1.
bool gt_interior_active(float* steer);
bool gt_interior_looking_back();   // the interior view is looking back (rear window)
// The player's car is a race car (custom_race.cpp; the interior view draws a racing wheel).
bool gt_player_race_car();
// The player's car is left-hand drive (an American maker: Chevrolet, Dodge); the
// others (Japanese, British) are right-hand drive, the interior view on the right.
bool gt_player_lhd();
bool gt_player_driving();   // the race read the player's controls in the last few vblanks
