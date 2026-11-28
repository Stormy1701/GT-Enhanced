// Photo mode for replays.
//
// GT1 has no pause in a replay: in the race loop's pause input (0x8002CF4C)
// Start sets exit code 4 when the byte at 0x800B633C is 1 (a replay) and the
// replay ends. Here Start opens the race's own pause menu instead, with the
// items Continue / Photo mode / Exit (Exit is the old Start: code 4). The
// item list and its names are handled with Restart's (gt_restart.cpp).
//
// While the menu is open the race loop runs no simulation (the update
// callback 0x8002B2F0 skips it) but still draws every frame (0x8002BA28 ->
// 0x8002B8A0 (player) draws the 3D scene from the view at *(0x800B6668)).
// The view holds the camera as the scratchpad copies 0x80079230 and
// 0x80070428 take it:
//   +12 s16 projection distance H (the race cameras 214; the replay's TV
//       cameras zoom in up to ~3700)
//   +120 / +124 / +128 s32 position (1/65536 m, y up)
//   +160 .. +177 s16 3x3 rotation (4.12), rows right / up / forward in world
//                axes (right = up x forward: the world is mirrored)
//   +180 the car the camera follows, its position at car +2228 (same units)
// Photo mode puts its own camera into the view for the scene draw only and
// puts the game's back straight after, so the replay (and its camera) carry
// on exactly as before once the menu is closed. Only the camera changes; no
// simulation state is written.
//
// Photo mode controls (the pad as the game sees it, so keyboard and remapped
// buttons work too): left stick / d-pad orbit round the focus, right stick
// moves the focus over the ground (with Triangle held: up / down), gas /
// brake (triggers) or R2 / L2 move the camera in / out, R1 / L1 zoom the
// lens in / out, Square resets, Cross saves a picture to screenshots/ at the
// internal render resolution (PNG; the renderer takes it, render_d3d11.cpp),
// Circle / Start go back to the menu. The HUD (pause menu, replay title) is
// not drawn meanwhile.
#include "rt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

void gameplay_notify(const std::string& text);
extern float g_trig_gas, g_trig_brake;   // gt_controls.cpp: gas / brake travel (input.cpp sets them)

// The picture to take (render_d3d11.cpp / host_headless.cpp ask gt_photo_take each presented frame).
std::string g_photo_path;

namespace {
constexpr uint32_t VIEW_PTR = 0x800B6668u;     // view the scene drawer is drawing
constexpr uint32_t PLAYER_VIEW = 0x800B6440u;  // player 1's view (single-player races and replays)
constexpr uint32_t REPLAY_FLAG = 0x800B633Cu;  // 1 = replay playback
constexpr uint32_t RACE_TYPE = 0x800CB825u;    // 3 = the title screen's demo
constexpr uint32_t RACE_PHASE = 0x800B6406u;
constexpr uint32_t PAUSE_OPEN = 0x800B6408u;   // the pause menu is open (simulation stopped)
constexpr uint32_t MENU_LIST_PTR = 0x8008FC38u, MENU_CURSOR = 0x8008FC35u;
constexpr uint8_t ID_CONTINUE = 1, ID_PHOTO = 9;
constexpr float M = 65536.0f;   // world units per metre

struct V3 { float x, y, z; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float len(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

bool active = false;
uint32_t car = 0;       // the focus car (view +180 when photo mode began)
V3 pan{};               // focus offset from the car (m)
float yaw = 0, pitch = 0, dist = 6;   // pitch > 0: looking down
float start_yaw = 0, start_pitch = 0, start_dist = 6;
constexpr float LENS0 = 300;   // H: a little longer than the race cameras' 214
float lens = LENS0;
bool hold_menu = false;   // photo mode left: the menu ignores the pad until its buttons are let go
uint16_t last_btn = 0xFFFF;
uint64_t last_vb = 0, scene_vb = 0;
uint64_t shot_vb = 0;   // picture requested at this vblank (0 = none)
int shot_no = 0;

uint64_t vblank(CPU* c) { return c->cycles / CYCLES_PER_FRAME; }

V3 car_pos(uint32_t cp) {
    auto s = [&](uint32_t o) { return (float)(int32_t)mem_r32(cp + o) / M; };
    return {s(2228), s(2232), s(2236)};
}
V3 focus() { return car_pos(car) + V3{0, 0.6f, 0} + pan; }

// Forward / right / up for yaw (about y, 0 = +z) and pitch (down).
void basis(V3& f, V3& r, V3& u) {
    f = {std::cos(pitch) * std::sin(yaw), -std::sin(pitch), std::cos(pitch) * std::cos(yaw)};
    r = {f.z, 0, -f.x};   // up x forward
    float rl = len(r);
    r = rl > 1e-4f ? r * (1.0f / rl) : V3{1, 0, 0};
    u = {f.y * r.z - f.z * r.y, f.z * r.x - f.x * r.z, f.x * r.y - f.y * r.x};   // forward x right
}

void begin() {
    uint32_t view = PLAYER_VIEW;
    car = mem_r32(view + 180);
    if (car < 0x80000000u || car >= 0x80200000u) { car = 0; return; }
    auto s32 = [&](uint32_t o) { return (float)(int32_t)mem_r32(view + o) / M; };
    V3 cam{s32(120), s32(124), s32(128)};
    pan = {};
    // start from the replay camera's side of the car, close enough to frame it
    V3 d = focus() - cam;
    float l = len(d);
    if (l < 0.5f) {   // in-car: look along the camera's forward row
        d = {(float)(int16_t)mem_r16(view + 172), (float)(int16_t)mem_r16(view + 174), (float)(int16_t)mem_r16(view + 176)};
        l = len(d);
    }
    yaw = std::atan2(d.x, d.z);
    pitch = std::clamp(std::asin(std::clamp(-d.y / std::max(l, 1e-3f), -1.0f, 1.0f)), 0.12f, 0.6f);
    dist = std::clamp(l, 7.0f, 12.0f);
    start_yaw = yaw, start_pitch = pitch, start_dist = dist;
    lens = LENS0;
    active = true;
    last_btn = 0xFFFF;   // the button that chose the item is still held: no edges until it is let go
    shot_vb = 0;
    gameplay_notify("Photo mode: sticks move the camera, Cross saves a picture, Circle returns");
}

std::string next_path() {
#ifdef _WIN32
    _mkdir("screenshots");
#else
    mkdir("screenshots", 0755);
#endif
    char stamp[32];
    time_t t = time(nullptr);
    strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", localtime(&t));
    for (;;) {
        char name[96];
        snprintf(name, sizeof name, "screenshots/photo_%s_%d.png", stamp, ++shot_no);
        struct stat st;
        if (stat(name, &st) != 0) return name;
    }
}

// One frame of photo-mode input (instead of the pause menu's).
void photo_input(CPU* c) {
    uint8_t p[8] = {0, 0, 0xFF, 0xFF, 128, 128, 128, 128};
    int n = 0;
    host_pad_read(0, p, 8, &n);
    uint16_t held = (n >= 4 && (p[1] & 0xF0) != 0xF0) ? (uint16_t)~(p[2] | p[3] << 8) : 0;
    uint16_t edge = held & ~last_btn;
    last_btn = held;
    auto ax = [&](int i) {   // analogue stick byte -> -1..1 with a dead zone
        if (n < 8 || i >= n) return 0.0f;
        float v = (p[i] - 128) / 127.0f;
        float a = std::fabs(v);
        return a < 0.15f ? 0.0f : std::copysign(std::min(1.0f, (a - 0.15f) / 0.85f), v);
    };
    enum : uint16_t { SELECT = 1, START = 8, UP = 16, RIGHT = 32, DOWN = 64, LEFT = 128, L2 = 256, R2 = 512,
                      L1 = 1024, R1 = 2048, TRIANGLE = 4096, CIRCLE = 8192, CROSS = 16384, SQUARE = 32768 };
    uint64_t vb = vblank(c);
    float dt = std::clamp((float)(vb - last_vb) / 60.0f, 0.0f, 0.1f);
    last_vb = vb;
    if (edge & (CIRCLE | START)) {
        active = false;
        hold_menu = true;   // Circle is also the menu's confirm, Start closes it
        shot_vb = 0;
        return;
    }
    if (edge & SQUARE) yaw = start_yaw, pitch = start_pitch, dist = start_dist, pan = {}, lens = LENS0;
    // orbit: left stick or d-pad
    float lx = ax(6), ly = ax(7);
    if (held & LEFT) lx = -1;
    if (held & RIGHT) lx = 1;
    if (held & UP) ly = -1;
    if (held & DOWN) ly = 1;
    yaw -= lx * 1.6f * dt;
    pitch = std::clamp(pitch - ly * 1.0f * dt, -0.35f, 1.45f);
    // camera in / out: gas / brake (triggers), or R2 / L2
    float in = std::clamp(g_trig_gas, 0.0f, 1.0f) - std::clamp(g_trig_brake, 0.0f, 1.0f);
    if (held & R2) in = 1;
    if (held & L2) in = -1;
    dist = std::clamp(dist * std::exp(-in * 0.8f * dt), 2.5f, 60.0f);
    // lens: R1 / L1
    if (held & R1) lens *= std::exp(0.9f * dt);
    if (held & L1) lens *= std::exp(-0.9f * dt);
    lens = std::clamp(lens, 120.0f, 2400.0f);
    // move the focus: right stick over the ground (relative to the view); with Triangle, up / down
    float rx = ax(4), ry = ax(5);
    V3 fwd{std::sin(yaw), 0, std::cos(yaw)}, right{fwd.z, 0, -fwd.x};
    float speed = std::max(3.0f, dist) * 1.2f * dt;
    if (held & TRIANGLE) pan.y -= ry * 2.0f * dt;
    else pan = pan + right * (rx * speed) + fwd * (-ry * speed);
    float pl = std::sqrt(pan.x * pan.x + pan.z * pan.z);
    if (pl > 80.0f) pan.x *= 80.0f / pl, pan.z *= 80.0f / pl;   // stay near the car
    pan.y = std::clamp(pan.y, -2.0f, 20.0f);
    if (edge & CROSS) {
        g_photo_path = next_path();
        shot_vb = vb;
    }
}

}  // namespace

// Replay playback (not the title screen's demo, race type 3, where Start
// still goes back to the title): its pause menu is Continue / Photo mode /
// Exit (gt_restart.cpp builds the list).
bool gt_photo_replay() { return mem_r32(REPLAY_FLAG) == 1 && mem_r8(RACE_TYPE) != 3; }

namespace {
// replay running (race phase 0x800B6406 == 0; 4 = finished, waiting for a button)
bool in_replay() {
    return gt_photo_replay() && (int16_t)mem_r16(RACE_PHASE) == 0;
}
}  // namespace

bool gt_photo_active() { return active; }

// The renderer asks once per presented frame: a picture is due (the frame
// drawn after the request is on screen by now); *path = where it goes.
bool gt_photo_take(std::string& path) {
    if (!active || !shot_vb) return false;
    if (g_cpu.cycles / CYCLES_PER_FRAME < shot_vb + 3) return false;
    shot_vb = 0;
    path = g_photo_path;
    return true;
}
void gt_photo_saved(const std::string& path, bool ok) {
    rt_log(0, "photo mode: %s %s", ok ? "saved" : "could not save", path.c_str());
    gameplay_notify(ok ? "Saved " + path : "Could not save " + path);
}

void gt_pause_relayout(CPU* c);   // gt_restart.cpp: lay the menu box out again

// From hook_pause_input (gt_restart.cpp), once per race frame. Returns true
// when it handled the frame (the game's own input is skipped).
bool gt_photo_pause_input(CPU* c, RecompFunc orig) {
    // a stale photo mode (the race was left some other way)
    if (active && vblank(c) - scene_vb > 30) active = hold_menu = false;
    if (active) {
        photo_input(c);
        return true;
    }
    if (hold_menu) {
        uint8_t p[8] = {0, 0, 0xFF, 0xFF};
        int n = 0;
        host_pad_read(0, p, 8, &n);
        uint16_t held = n >= 4 ? (uint16_t)~(p[2] | p[3] << 8) : 0;
        if (held & 0x6008) return true;   // Cross / Circle / Start still down
        hold_menu = false;
    }
    if (!in_replay()) return false;
    static const bool plog = getenv("GT_PHOTOLOG") != nullptr;
    // Start opens the menu instead of ending the replay; Photo mode is
    // "Continue" to the game, and a confirmed Continue starts photo mode.
    uint32_t list = mem_r32(MENU_LIST_PTR);
    int cur = (int8_t)mem_r8(MENU_CURSOR);
    int8_t open0 = (int8_t)mem_r8(PAUSE_OPEN);
    bool on_photo = open0 && cur >= 0 && cur < 16 && mem_r8(list + cur) == ID_PHOTO;
    mem_w32(REPLAY_FLAG, 0);
    if (on_photo) mem_w8(list + cur, ID_CONTINUE);
    orig(c);
    if (on_photo) mem_w8(list + cur, ID_PHOTO);
    mem_w32(REPLAY_FLAG, 1);
    int8_t open1 = (int8_t)mem_r8(PAUSE_OPEN);
    if (plog && open0 != open1) rt_log(0, "photo: menu open %d -> %d (cursor %d, list %08x)", open0, open1, cur, list);
    if (!open0 && open1) {
        mem_w8(MENU_CURSOR, 0);
        gt_pause_relayout(c);
    }
    if (on_photo && open0 && !open1) {
        mem_w8(PAUSE_OPEN, 1);   // still paused: no transition for the race loop to act on
        last_vb = vblank(c);
        begin();
    }
    return true;
}

// 0x8002B8A0 (player) draws the 3D scene from the view at *(0x800B6668).
// Debug: GT_PHOTOLOG=1 logs the view's camera twice a second.
extern "C" void hook_race_scene(CPU* c, RecompFunc orig) {
    uint32_t view = mem_r32(VIEW_PTR);
    static const bool plog = getenv("GT_PHOTOLOG") != nullptr;
    if (plog) {
        static unsigned n;
        if (n++ % 60 == 0 && view >= 0x80000000u && view < 0x80200000u) {
            uint32_t cp = mem_r32(view + 180);
            auto s16 = [&](uint32_t a) { return (int)(int16_t)mem_r16(a); };
            auto s32 = [&](uint32_t a) { return (int)(int32_t)mem_r32(a); };
            rt_log(0, "photo probe replay=%d vb=%llu open=%d v248=%d H=%d cam=%d,%d,%d car=%08x m=[%d %d %d|%d %d %d|%d %d %d] photo=%d",
                   (int)mem_r32(REPLAY_FLAG), (unsigned long long)vblank(c), (int)(int8_t)mem_r8(PAUSE_OPEN), s16(view + 248), s16(view + 12),
                   s32(view + 120), s32(view + 124), s32(view + 128), cp, s16(view + 160), s16(view + 162), s16(view + 164),
                   s16(view + 166), s16(view + 168), s16(view + 170), s16(view + 172), s16(view + 174), s16(view + 176), active);
        }
    }
    // debug: GT_PHOTO_DETLOG=1 logs the replay clock and six cars' positions each tick
    // (a replay with a photo-mode stop compares equal to one without)
    static const bool dlog = getenv("GT_PHOTO_DETLOG") != nullptr;
    if (dlog && mem_r32(REPLAY_FLAG) == 1) {
        static uint32_t last_clk = ~0u;
        uint32_t clk = mem_r32(0x80093DBCu);
        if (clk != last_clk) {
            last_clk = clk;
            char line[512];
            int n = snprintf(line, sizeof line, "photo det clock=%u", clk);
            for (int i = 0; i < 6 && n < 480; i++)
                n += snprintf(line + n, sizeof line - n, " %d,%d", (int32_t)mem_r32(0x800B6880u + 3380 * i + 40 + 60),
                              (int32_t)mem_r32(0x800B6880u + 3380 * i + 40 + 64));
            rt_log(0, "%s", line);
        }
    }
    if (!active || view != PLAYER_VIEW || !car) { orig(c); return; }
    scene_vb = vblank(c);
    uint32_t saved[15];
    uint16_t saved_h = mem_r16(view + 12);
    mem_w16(view + 12, (uint16_t)std::lround(lens));
    for (int k = 0; k < 3; k++) saved[k] = mem_r32(view + 120 + 4 * k);
    for (int k = 0; k < 5; k++) saved[3 + k] = mem_r32(view + 160 + 4 * k);
    V3 f, r, u;
    basis(f, r, u);
    V3 t = focus();
    V3 cam = t - f * dist;
    // keep the camera above the road under the focus
    float floor_y = car_pos(car).y - 0.2f;
    if (cam.y < floor_y) cam.y = floor_y;
    auto w32 = [&](uint32_t o, float v) { mem_w32(view + o, (uint32_t)(int32_t)std::lround(v * M)); };
    w32(120, cam.x), w32(124, cam.y), w32(128, cam.z);
    auto w16 = [&](uint32_t o, float v) { mem_w16(view + o, (uint16_t)(int16_t)std::clamp((int)std::lround(v * 4096.0f), -4096, 4096)); };
    w16(160, r.x), w16(162, r.y), w16(164, r.z);
    w16(166, u.x), w16(168, u.y), w16(170, u.z);
    w16(172, f.x), w16(174, f.y), w16(176, f.z);
    orig(c);
    for (int k = 0; k < 3; k++) mem_w32(view + 120 + 4 * k, saved[k]);
    for (int k = 0; k < 5; k++) mem_w32(view + 160 + 4 * k, saved[3 + k]);
    mem_w16(view + 12, saved_h);
}
