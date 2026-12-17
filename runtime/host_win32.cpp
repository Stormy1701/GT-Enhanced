// Windowed host: Win32 window, D3D11 presentation, frame pacing, input.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include "gameplay.h"
#include "pad_hid.h"
#include "render.h"
#include "rt.h"
#include "ui.h"
#include "gt_controls.h"
#include "wheel.h"

void options_pages_frame();   // options_pages.cpp
void options_pages_rebuild();
bool options_pages_take_launcher_request();
void run_music_discs_launcher(const std::string& ini_path, void* owner);   // launcher.cpp
void jukebox_load_discs();    // jukebox.cpp

void headless_frame();
void headless_pad_read(int port, uint8_t* out, int maxlen, int* len);
bool headless_has_script();
std::vector<int> g_shot_frames;
void d3d11_resize(int w, int h);
void input_poll();
void input_set_focus(bool f);
void input_pad_report(int port, uint8_t* out, int maxlen, int* len);
void input_menu_state(MenuInput& m);
void input_keyboard_toggle();
void input_suppress_until_release();
void input_set_rumble(float strong, float weak, const TriggerFx& l2, const TriggerFx& r2, uint32_t rgb);
void input_shutdown();
int config_int(const char* key, int def);
bool config_set(const std::string& path, const std::string& section, const std::string& key, const std::string& value);
extern bool g_capture_next;
extern std::string g_capture_path;
int g_screenshot_frame = 0;
std::string g_screenshot_path;

namespace {
HWND hwnd;
bool quit;
bool fullscreen;
RECT windowed_rect;
LARGE_INTEGER qpf, next_frame;
uint64_t frames;
bool fast_forward;
int shot_no;

// Borderless fullscreen: a popup window covering the monitor the window is on
// (the desktop compositor presents it like exclusive fullscreen, without a
// mode switch). The choice is remembered in gtrecomp.ini.
void set_fullscreen(HWND h, bool on, bool remember) {
    if (on == fullscreen) return;
    fullscreen = on;
    if (on) {
        GetWindowRect(h, &windowed_rect);
        MONITORINFO mi{sizeof mi};
        GetMonitorInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongPtr(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongPtr(h, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(h, nullptr, windowed_rect.left, windowed_rect.top, windowed_rect.right - windowed_rect.left,
                     windowed_rect.bottom - windowed_rect.top, SWP_FRAMECHANGED | SWP_NOZORDER);
    }
    if (remember) config_set("gtrecomp.ini", "video", "fullscreen", on ? "1" : "0");
}

// "144 Hz, fullscreen 2560x1440": the monitor the window is on, for player reports.
std::string display_desc() {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof mi;
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    int hz = 0;
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) &&
        EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm))
        hz = (int)dm.dmDisplayFrequency;
    RECT cr{};
    GetClientRect(hwnd, &cr);
    char buf[96];
    snprintf(buf, sizeof buf, "%d Hz, %s %ldx%ld", hz, fullscreen ? "fullscreen" : "windowed", cr.right - cr.left,
             cr.bottom - cr.top);
    return buf;
}

// Frame timing while the player drives, written to gtrecomp.log for player
// reports: one line per stretch of driving (and each minute of it).
// work = emulation + rendering for one vblank; the pace is 16.7 ms a vblank.
struct DriveTiming {
    std::vector<float> work;
    double wall_ms = 0;
    int late = 0;   // vblanks that took over 25 ms wall time (a dropped display frame)
    void add(double work_ms, double vblank_ms) {
        work.push_back((float)work_ms);
        wall_ms += vblank_ms;
        if (vblank_ms > 25.0) late++;
    }
    void flush(const char* why) {
        if (work.size() >= 300) {
            size_t n = work.size();
            double sum = 0, mx = 0;
            int over16 = 0, over33 = 0;
            for (float w : work) {
                sum += w; mx = std::max(mx, (double)w);
                over16 += w > 16.7f;
                over33 += w > 33.3f;
            }
            std::vector<float> s = work;
            std::nth_element(s.begin(), s.begin() + n * 99 / 100, s.end());
            double p99 = s[n * 99 / 100];
            rt_log(0, "race timing (%s): %.0f s driving, %.1f fps (as the window title), work avg %.1f ms, "
                      "99%% %.1f ms, max %.1f ms, over 16.7 ms %d, over 33 ms %d, late vblanks %d | display %s",
                   why, wall_ms / 1000.0, wall_ms > 0 ? n * 1000.0 / wall_ms : 0.0, sum / n, p99, mx, over16, over33,
                   late, display_desc().c_str());
        }
        work.clear();
        wall_ms = 0;
        late = 0;
    }
};
DriveTiming drive;

LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETCURSOR:
        // no mouse pointer over the picture in fullscreen
        if (fullscreen && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_CLOSE: quit = true; return 0;
    case WM_DEVICECHANGE:   // a pad or wheel was plugged in or removed
        hidpad_devices_changed();
        wheel_devices_changed();
        break;
    case WM_SIZE: if (wp != SIZE_MINIMIZED) d3d11_resize(LOWORD(lp), HIWORD(lp)); return 0;
    case WM_ACTIVATE: input_set_focus(LOWORD(wp) != WA_INACTIVE); return 0;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN) { PostMessage(h, WM_KEYDOWN, VK_F11, 0); return 0; }
        break;
    case WM_KEYDOWN:
        if (wp == VK_F11) { set_fullscreen(h, !fullscreen, true); return 0; }
        if (wp == VK_F12) {
            CreateDirectoryA("screenshots", nullptr);
            char name[64];
            snprintf(name, sizeof name, "screenshots/gt_%03d.bmp", shot_no++);
            g_capture_path = name;
            g_capture_next = true;
            return 0;
        }
        if (wp == VK_TAB) { fast_forward = true; return 0; }
        if ((wp == VK_ESCAPE || wp == VK_F1) && !(lp & (1 << 30))) { input_keyboard_toggle(); return 0; }
        break;
    case WM_KEYUP:
        if (wp == VK_TAB) { fast_forward = false; return 0; }
        break;
    }
    return DefWindowProc(h, msg, wp, lp);
}
}  // namespace

void host_error_box(const char* msg) {
    if (!g_cfg.headless) MessageBoxA(nullptr, msg, "Gran Turismo Enhanced", MB_OK | MB_ICONERROR);
}

void host_init(int) {
    if (g_cfg.headless) return;
    atexit(input_shutdown);
    atexit([] { drive.flush("quit"); });   // a race left by closing the window
    timeBeginPeriod(1);
    QueryPerformanceFrequency(&qpf);
    QueryPerformanceCounter(&next_frame);
    HINSTANCE inst = GetModuleHandle(nullptr);
    WNDCLASSA wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hIcon = LoadIcon(inst, MAKEINTRESOURCE(1));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = "GTRecomp";
    RegisterClassA(&wc);

    // Window size: configured, else the largest 16:9 (or 4:3) client that fits.
    RECT work;
    SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
    int ww = config_int("video.window_width", 0), wh = config_int("video.window_height", 0);
    if (ww <= 0 || wh <= 0) {
        float aspect = g_cfg.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
        int maxw = (work.right - work.left) * 9 / 10, maxh = (work.bottom - work.top) * 9 / 10;
        ww = std::min(maxw, (int)(maxh * aspect));
        wh = (int)(ww / aspect);
    }
    RECT r{0, 0, ww, wh};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA("GTRecomp", "Gran Turismo Enhanced", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    RECT cr;
    GetClientRect(hwnd, &cr);
    g_renderer = make_d3d11_renderer(hwnd, cr.right - cr.left, cr.bottom - cr.top);
    // RecompLauncher's Big Picture mode (a controller on the couch): start full screen
    const char* mode = getenv("RECOMPLAUNCHER_MODE");
    bool big_picture = mode && strcmp(mode, "bigpicture") == 0;
    if (config_int("video.fullscreen", 0) || big_picture) set_fullscreen(hwnd, true, false);
    rt_log(0, "display: %s", display_desc().c_str());
    wheel_init(hwnd);
}

bool host_quit_requested() { return quit; }

// The Options screen's Display Mode.
void host_set_fullscreen(bool on) { if (hwnd) set_fullscreen(hwnd, on, true); }
bool host_is_fullscreen() { return fullscreen; }

void host_request_quit() { quit = true; }

// Options' Restart Now: a new copy of the game with the same command line
// (disc, --data ...), then this one quits as Quit Game does.
bool host_restart_game() {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return false;
    std::wstring cmd = GetCommandLineW();
    // the ini's game.original_game picks the mode of the new copy
    for (const wchar_t* flag : {L" --preservation-plus", L" --preservation", L" --original-game"}) {
        const std::wstring kOrig = flag;
        for (size_t p; (p = cmd.find(kOrig)) != std::wstring::npos;) {
            size_t e = p + kOrig.size();
            if (e < cmd.size() && cmd[e] != L' ' && cmd[e] != L'\t') break;
            cmd.erase(p, kOrig.size());
        }
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    quit = true;
    return true;
}

// A copy of the game with these arguments, hidden and at low priority, so it
// never takes time from this one (custom_race.cpp's car table reader).
void* host_spawn_hidden(const std::wstring& args) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return nullptr;
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                        nullptr, nullptr, &si, &pi))
        return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

// Still running? Once it has ended the handle is closed (don't ask again).
bool host_process_running(void* h) {
    if (WaitForSingleObject((HANDLE)h, 0) == WAIT_TIMEOUT) return true;
    CloseHandle((HANDLE)h);
    return false;
}

void gameplay_notify(const std::string& text) { ui_toast(text); }

extern float g_motor_strong, g_motor_weak;   // input.cpp
namespace {
// Rumble from the DualShock motors as the game drives them (sio_pad.cpp ->
// input_pad_motors); the DualSense light bar stays blue.
//
// DualSense adaptive triggers while a race is driven (gt_controls.cpp):
//   L2 brake: a firm wall from early in the travel that hardens with speed,
//     like a servo-assisted brake pedal under load.
//   R2 throttle: light spring resistance; it buzzes against the rev limiter
//     and goes slack in reverse.
// Racing wheels get force feedback from the same telemetry (wheel.cpp).
void controller_feedback() {
    CarTelemetry t = gt_car_telemetry();
    TriggerFx l2, r2;
    float speed = std::clamp(t.speed / 160.0f, 0.0f, 1.0f);
    if (t.driving) {
        l2.mode = TriggerFx::FEEDBACK;
        l2.start = 2;
        l2.strength = std::clamp(3 + (int)std::lround(speed * 5.0f), 1, 8);
        if (t.gear == 0) {
            r2.mode = TriggerFx::FEEDBACK;
            r2.start = 2;
            r2.strength = 1;
        } else if (t.redline > 0 && t.rpm >= t.redline && t.gas > 0.5f) {
            r2.mode = TriggerFx::VIBRATION;
            r2.start = 3;
            r2.strength = 4;
            r2.frequency = 30;
        } else {
            r2.mode = TriggerFx::FEEDBACK;
            r2.start = 1;
            r2.strength = 2;
        }
    }
    input_set_rumble(g_motor_strong, g_motor_weak, l2, r2, 0xC00000u);
    WheelFfb f;
    f.driving = t.driving;
    f.v_long = t.v_long;
    f.v_lat = t.v_lat;
    f.yaw_rate = t.yaw_rate;
    f.a_long = t.a_long;
    f.a_lat = t.a_lat;
    f.a_vert = t.a_vert;
    f.steer_cmd = t.steer_cmd;
    f.impact_seq = t.impact_seq;
    f.impact = t.impact;
    f.impact_side = t.impact_side;
    f.rumble = g_motor_strong;   // the wheel has its own strength settings
    f.buzz = g_motor_weak;
    wheel_ffb(f);
}

// Original Game's panel (ingame_menu.cpp): the game is paused under it, the
// last frame shown again with the panel on top.
void run_original_panel() {
    TriggerFx off;
    input_set_rumble(0, 0, off, off, 0x0060FF);
    wheel_ffb(WheelFfb{});
    input_suppress_until_release();   // the press that opened it
    bool first = true;
    while (original_panel_open() && !quit) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        input_poll();
        MenuInput mi{};
        input_menu_state(mi);
        if (first) mi = MenuInput{};   // its own press is not a choice
        // Debug: GT_ORIG_PANEL=F[,N] opens the panel at frame F (item N chosen), saves orig_panel.bmp and closes it.
        static const char* shot_env = dev_env("GT_ORIG_PANEL");
        static const bool shot = shot_env != nullptr;
        if (shot && first) {
            const char* comma = strchr(shot_env, ',');
            for (int n = comma ? atoi(comma + 1) : 0; n > 0; n--) { MenuInput d{}; d.down = true; original_panel_update(d); }
            g_capture_path = "orig_panel.bmp";
            g_capture_next = true;
        }
        else if (shot) mi = MenuInput{}, mi.back = true;
        first = false;
        original_panel_update(mi);
        ui_overlay_build();
        ui_redraw();
        Sleep(15);
    }
    input_suppress_until_release();   // the buttons that closed it
    ui_overlay_build();
    QueryPerformanceCounter(&next_frame);
}

// Options > Music Discs > Add or Remove Discs: the launcher, over the game's
// window (the game waits), then the discs again and the Jukebox's rows.
void run_music_discs() {
    rt_log(0, "music discs: launcher opened from Options");
    TriggerFx off;
    input_set_rumble(0, 0, off, off, 0x0060FF);
    wheel_ffb(WheelFfb{});
    bool fs = fullscreen;
    if (fs) host_set_fullscreen(false);   // the launcher is a small window: not under a borderless game
    run_music_discs_launcher("gtrecomp.ini", hwnd);
    if (fs) host_set_fullscreen(true);
    jukebox_load_discs();
    options_pages_rebuild();
    input_suppress_until_release();   // the buttons that closed it
    QueryPerformanceCounter(&next_frame);
}

// The Custom Race screen: the game runs on under it (its music too), so the
// screen takes the menu input once a frame instead of the game.
void custom_race_frame(const MenuInput& mi) {
    static bool was_open = false;
    static uint64_t opened = 0;
    bool open = custom_race_panel_open();
    if (open && !was_open) {
        opened = frames;
        input_suppress_until_release();   // the press that picked Custom Race
    }
    was_open = open;
    if (!open) return;
    // Debug: GT_CUSTOM_SHOT=1 captures each screen (custom_diff / cars / setup /
    // course .bmp), then starts the race with the saved settings.
    if (dev_env("GT_CUSTOM_SHOT")) {
        uint64_t t = frames - opened;
        MenuInput a{}; a.accept = true;
        MenuInput d{}; d.down = true;
        if (t == 240) { g_capture_path = "custom_diff.bmp"; g_capture_next = true; }
        if (t == 250) custom_race_panel_update(a);   // difficulty -> car
        if (t == 400) { g_capture_path = "custom_cars.bmp"; g_capture_next = true; }
        if (t == 410) custom_race_panel_update(a);   // car -> set-up
        MenuInput r{}; r.right = true;
        if (t == 440) custom_race_panel_update(d);   // the colour row
        if (t == 450 || t == 460) custom_race_panel_update(r);   // colour 3
        if (t == 480) { g_capture_path = "custom_setup.bmp"; g_capture_next = true; }
        if (t == 490) custom_race_panel_update(d);
        if (t == 500) custom_race_panel_update(a);   // -> course
        if (t == 560) { g_capture_path = "custom_course.bmp"; g_capture_next = true; }
        if (t == 570) custom_race_panel_update(a);   // race
        bool acted = t == 250 || t == 410 || t == 440 || t == 450 || t == 460 || t == 490 || t == 500 || t == 570;
        if (t < 580) { if (!acted) { MenuInput z{}; custom_race_panel_update(z); } return; }
    }
    custom_race_panel_update(mi);
}
}  // namespace


void host_frame(bool) {
    if (g_cfg.headless) { headless_frame(); return; }
    frames++;
    headless_frame();   // frame counter for scripted input (--press)
    MSG msg;
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    input_poll();
    {
        MenuInput mi{};
        input_menu_state(mi);
        custom_race_frame(mi);
        options_pages_frame();
        if (options_pages_take_launcher_request()) run_music_discs();
        if (const char* f = dev_env("GT_ORIG_PANEL"); f && frames == (uint64_t)atoi(f)) mi.key_toggle = true;
        if (original_panel_update(mi)) run_original_panel();
    }
    controller_feedback();
    ui_toast_tick();
    ui_overlay_build();
    custom_race_panel_build();
    if (g_screenshot_frame && frames + 1 == (uint64_t)g_screenshot_frame) {
        g_capture_path = g_screenshot_path;
        g_capture_next = true;
    }
    for (int f : g_shot_frames)
        if (frames + 1 == (uint64_t)f) {
            char name[64];
            snprintf(name, sizeof name, "shot_%05d.bmp", f);
            g_capture_path = name;
            g_capture_next = true;
        }
    // Debug: GT_HOSTLOG=1 logs host work per vblank (emulation + rendering
    // since the last pacing wait): spikes over 12 ms, and a summary each 300.
    static const bool hostlog = dev_env("GT_HOSTLOG") != nullptr;
    static LARGE_INTEGER work_start, prev_start;
    double work_ms = 0;
    if (work_start.QuadPart) {
        LARGE_INTEGER t0;
        QueryPerformanceCounter(&t0);
        work_ms = (double)(t0.QuadPart - work_start.QuadPart) * 1000.0 / (double)qpf.QuadPart;
        // the race timing line for player reports (not while fast-forwarding)
        bool driving = gt_player_driving() && !fast_forward && !g_cfg.unthrottled;
        if (driving && prev_start.QuadPart) {
            double vblank_ms = (double)(work_start.QuadPart - prev_start.QuadPart) * 1000.0 / (double)qpf.QuadPart;
            drive.add(work_ms, vblank_ms);
            if (drive.work.size() >= 3600) drive.flush("minute");
        } else if (!driving && !drive.work.empty()) {
            drive.flush("stopped");
        }
    }
    if (hostlog && work_start.QuadPart) {
        double ms = work_ms;
        static double sum, mx;
        sum += ms; mx = std::max(mx, ms);
        // this vblank's own share of each bucket (the sums run over 300)
        static double prev[12];
        double d[12];
        for (int i = 0; i < 12; i++) { d[i] = g_prof_ms[i] - prev[i]; prev[i] = g_prof_ms[i]; }
        if (ms > 12.0)
            rt_log(0, "hostlog spike frame=%llu %.2f ms: compose %.2f sections %.2f objects %.2f cars %.2f gpu %.2f (pgxp %.2f tri %.2f soft %.2f flush %.2f weld %.2f farsort %.2f listend %.2f), rest %.2f",
                   (unsigned long long)frames, ms, d[2], d[3], d[4], d[5], d[6], d[7], d[8], d[10], d[0], d[1], d[9], d[11], ms - d[2] - d[3] - d[4] - d[5] - d[6]);
        if (frames % 300 == 0) {
            rt_log(0, "hostlog frame=%llu avg %.2f ms max %.2f ms | per vblank: flush %.2f (weld %.2f) compose %.2f, sections %.2f objects %.2f cars %.2f "
                      "gpu %.2f (pgxp %.2f tri %.2f [soft %.2f] farsort %.2f), rest %.2f",
                   (unsigned long long)frames, sum / 300.0, mx, g_prof_ms[0] / 300.0, g_prof_ms[1] / 300.0, g_prof_ms[2] / 300.0,
                   g_prof_ms[3] / 300.0, g_prof_ms[4] / 300.0, g_prof_ms[5] / 300.0, g_prof_ms[6] / 300.0,
                   g_prof_ms[7] / 300.0, g_prof_ms[8] / 300.0, g_prof_ms[10] / 300.0, g_prof_ms[9] / 300.0,
                   (sum - g_prof_ms[2] - g_prof_ms[3] - g_prof_ms[4] - g_prof_ms[5] - g_prof_ms[6]) / 300.0);
            for (double& v : g_prof_ms) v = 0;
            for (double& v : prev) v = 0;
            sum = mx = 0;
        }
    }
    // Pace to the PS1's NTSC field rate (~59.83 Hz) unless fast-forwarding.
    if (!fast_forward && !g_cfg.unthrottled) {
        double period = (double)CYCLES_PER_FRAME / (double)CPU_HZ;
        next_frame.QuadPart += (LONGLONG)(period * (double)qpf.QuadPart);
        LARGE_INTEGER now_t;
        QueryPerformanceCounter(&now_t);
        LONGLONG ahead = next_frame.QuadPart - now_t.QuadPart;
        if (ahead < -(LONGLONG)(qpf.QuadPart / 10)) next_frame = now_t;   // fell far behind: resync
        while (ahead > 0) {
            LONGLONG ms = ahead * 1000 / qpf.QuadPart;
            if (ms > 2) Sleep((DWORD)(ms - 1));
            QueryPerformanceCounter(&now_t);
            ahead = next_frame.QuadPart - now_t.QuadPart;
        }
    }
    prev_start = work_start;
    QueryPerformanceCounter(&work_start);
    static LARGE_INTEGER last_title;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    static uint64_t last_frames;
    if (t.QuadPart - last_title.QuadPart > qpf.QuadPart) {
        double fps = (double)(frames - last_frames) * (double)qpf.QuadPart / (double)(t.QuadPart - last_title.QuadPart);
        char title[128];
        snprintf(title, sizeof title, "Gran Turismo Enhanced - %.1f fps%s", fps, fast_forward ? " [>>]" : "");
        SetWindowTextA(hwnd, title);
        last_title = t;
        last_frames = frames;
    }
}

void host_pad_read(int port, uint8_t* out, int maxlen, int* len) {
    if (g_cfg.headless) { headless_pad_read(port, out, maxlen, len); return; }
    if (headless_has_script()) { headless_pad_read(port, out, maxlen, len); return; }
    input_pad_report(port, out, maxlen, len);
}
