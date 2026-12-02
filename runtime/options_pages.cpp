// The game's Options screen, extended: the settings that used to be in the
// launcher are more pages of it, after the game's own five, laid out and
// driven the way the game's pages are.
//
// GTOS Options (screen 0x8004E82C) is a row of pages: menu 0x8004E81C {+0 5
// pages, +1 the page chosen, +12 0x20 while a page is being edited, +13 the
// page shown}, labels Configuration 1, 2, 3, Analog Setting 1P, 2P. Left /
// Right flip pages (wrapping), Cross edits the page, Triangle leaves. Ours sit
// between the last page and the first: Right on Analog Setting 2P or Left on
// Configuration 1 brings one up, and while it is up the game sees an idle pad
// (it stays on its page underneath); leaving to the other side of the ring
// presses Left / Right for the game. Like the game's pages, Cross edits a
// page (Up / Down rows, Left / Right values) and Triangle / Circle goes back.
//
// Drawing: the game's pages are laid out from what they print (front_end.cpp
// text_panel, native 320 x 240); ours are written in the same native layout
// (title y 49, section heads x 19 cap 10, rows x 30 cap 13 every 16 px,
// values x 200 cap 10, 16-segment bars) and go through the same layout.
//
// Settings take effect at once (resolution at the next start) and are written
// to gtrecomp.ini as they change.
#include "rt.h"
#include "front_end.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#ifdef GT_HEADLESS_ONLY
bool options_pages_active() { return false; }
void options_pages_draw(FeCanvas&) {}
bool options_pages_pad(uint8_t&, uint8_t&) { return false; }
void options_pages_frame() {}
#else

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <xinput.h>
#include "pad_hid.h"
#include "wheel.h"

std::string config_str(const char* key, const char* def);
int config_int(const char* key, int def);
bool config_set(const std::string& path, const std::string& section, const std::string& key, const std::string& value);
std::string config_default(const std::string& key);
void config_set_mem(const std::string& key, const std::string& value);
std::string input_key_name(int vk);
const HidPadState& input_hid_state();
const WheelState& input_wheel_state();
void pgxp_set_ws_scale(double s);
void render_settings_changed();
void host_set_fullscreen(bool on);
bool host_is_fullscreen();
void fe_play_se(int id);   // custom_race.cpp: one of the game's menu sounds (0 cursor, 4 select, 2 back)
extern bool g_pause_restart;

namespace {

constexpr uint32_t OS_CTX_PTR = 0x80078638, SCR_OPTIONS = 0x8004E82C;
constexpr uint32_t OPT_MENU = 0x8004E81C;
constexpr int GAME_PAGES = 5;
const char* const kIni = "gtrecomp.ini";

// the game's pad bits (pressed = 1 here; the pad bytes are active low)
enum : uint16_t {
    B_START = 0x0008, B_UP = 0x0010, B_RIGHT = 0x0020, B_DOWN = 0x0040, B_LEFT = 0x0080,
    B_TRI = 0x1000, B_CIRCLE = 0x2000, B_CROSS = 0x4000, B_SQUARE = 0x8000,
};

// native colours the game uses on its pages (0xBBGGRR)
constexpr uint32_t C_TEXT = 0x7F7F7F, C_DIMMED = 0x3F3F3F, C_OFF = 0x101010, C_HEAD_Y = 0x00497F, C_HEAD_R = 0x00007F,
                   C_HEAD_B = 0x6D2513, C_MARK = 0x004FD1, C_SEL = 0xFF0000, C_LIT = 0xFFFFFF, C_UNLIT = 0x404040;
constexpr int LINES = 10;          // rows a page shows (y 79 .. 239)
constexpr int LINE0 = 79, LINE_H = 16;
constexpr int BIND_X[3] = {110, 180, 250};

uint64_t vblank() { return g_cpu.cycles / CYCLES_PER_FRAME; }
const char* module() {
    const char* m = nullptr;
    dispatch_lookup(0x80010000u, &m);
    return m ? m : "";
}
bool ram_ptr(uint32_t p) { return p >= 0x80010000u && p < 0x80200000u; }

bool on_options() {
    if (strcmp(module(), "gtos") != 0) return false;
    uint32_t ctx = mem_r32(OS_CTX_PTR);
    if (!ram_ptr(ctx)) return false;
    int depth = (int8_t)mem_r8(ctx + 256);
    if (depth < 0 || depth > 15) return false;
    return mem_r32(ctx + 192 + 4 * (uint32_t)depth) == SCR_OPTIONS;
}
// choosing a page (not editing one), no page change under way
bool choosing() { return mem_r8(OPT_MENU) == GAME_PAGES && mem_r8(OPT_MENU + 12) == 0 && mem_r8(OPT_MENU + 1) == mem_r8(OPT_MENU + 13); }

void put(const char* sec, const char* key, const std::string& v) { config_set(kIni, sec, key, v); }
std::string b01(bool v) { return v ? "1" : "0"; }

// ---- the button mapping model (as the launcher had it) ----------------------
//
// Each action keeps its [input] binding ("pad.a|key.Z|wheel.b0"); the page
// shows the alternatives in three columns by source, and a capture replaces
// one column's. The analogue actions' wheel column is the [wheel] axis.
enum ActKind { ACT_BUTTON, ACT_STEER, ACT_GAS, ACT_BRAKE };
struct Act { const char* key; const char* label; ActKind kind; };
const Act kActs[] = {
    {"steer", "Steering", ACT_STEER},   {"gas", "Gas", ACT_GAS},           {"brake", "Brake", ACT_BRAKE},
    {"d_cross", "Cross", ACT_BUTTON},   {"d_square", "Square", ACT_BUTTON}, {"d_circle", "Circle", ACT_BUTTON},
    {"d_triangle", "Triangle", ACT_BUTTON}, {"d_l1", "L1", ACT_BUTTON},   {"d_r1", "R1", ACT_BUTTON},
    {"d_l2", "L2", ACT_BUTTON},         {"d_r2", "R2", ACT_BUTTON},        {"d_l3", "L3", ACT_BUTTON},
    {"d_r3", "R3", ACT_BUTTON},         {"d_up", "Up", ACT_BUTTON},        {"d_down", "Down", ACT_BUTTON},
    {"d_left", "Left", ACT_BUTTON},     {"d_right", "Right", ACT_BUTTON},  {"d_start", "Start", ACT_BUTTON},
    {"d_select", "Select", ACT_BUTTON},
};
constexpr int NACT = (int)(sizeof kActs / sizeof kActs[0]);
const char* const kAxisKey[4] = {nullptr, "wheel.steer_axis", "wheel.gas_axis", "wheel.brake_axis"};
const char* const kColName[3] = {"Controller", "Keyboard", "Wheel"};

std::vector<std::string> split_alts(const std::string& s) {
    std::vector<std::string> o;
    size_t p = 0;
    while (p <= s.size()) {
        size_t e = s.find('|', p);
        std::string a = s.substr(p, e == std::string::npos ? std::string::npos : e - p);
        size_t l = a.find_first_not_of(" \t"), r = a.find_last_not_of(" \t");
        if (l != std::string::npos) o.push_back(a.substr(l, r - l + 1));
        if (e == std::string::npos) break;
        p = e + 1;
    }
    return o;
}
std::string join_alts(const std::vector<std::string>& v) {
    std::string s;
    for (auto& a : v) s += (s.empty() ? "" : "|") + a;
    return s;
}
int alt_column(const std::string& a) {
    return a.rfind("pad.", 0) == 0 ? 0 : a.rfind("key.", 0) == 0 ? 1 : a.rfind("wheel.", 0) == 0 ? 2 : -1;
}
std::string bind_spec(int act) { return config_str((std::string("input.") + kActs[act].key).c_str(), ""); }
std::string wheel_axis(ActKind k) {
    static const char* def[4] = {"", "x", "y", "rz"};
    return config_str(kAxisKey[k], def[k]);
}

// A source as the page shows it: short, in the UI font's ASCII.
std::string source_label(const std::string& a) {
    static const struct { const char* n; const char* l; } pad[] = {
        {"a", "A"}, {"b", "B"}, {"x", "X"}, {"y", "Y"}, {"lb", "LB"}, {"rb", "RB"}, {"lt", "LT"}, {"rt", "RT"},
        {"back", "View"}, {"start", "Menu"}, {"ls", "LS Click"}, {"rs", "RS Click"},
        {"dpup", "D-pad Up"}, {"dpdown", "D-pad Down"}, {"dpleft", "D-pad Left"}, {"dpright", "D-pad Right"},
        {"lx", "L Stick"}, {"ly", "L Stick Y"}, {"rx", "R Stick"}, {"ry", "R Stick Y"},
        {"lx-", "LS Left"}, {"lx+", "LS Right"}, {"ly+", "LS Up"}, {"ly-", "LS Down"},
        {"rx-", "RS Left"}, {"rx+", "RS Right"}, {"ry+", "RS Up"}, {"ry-", "RS Down"}};
    if (a.rfind("pad.", 0) == 0) {
        for (auto& p : pad)
            if (a.compare(4, std::string::npos, p.n) == 0) return p.l;
        return a.substr(4);
    }
    if (a.rfind("key.", 0) == 0) {
        std::string k = a.substr(4);
        if (k.rfind("NUM", 0) == 0 && k.size() > 3) return "Num " + k.substr(3);
        for (size_t i = 1; i < k.size(); i++) k[i] = (char)tolower((unsigned char)k[i]);
        return k;
    }
    if (a.rfind("wheel.", 0) == 0) {
        std::string n = a.substr(6);
        if (n.size() > 1 && n[0] == 'b' && isdigit((unsigned char)n[1])) return "Button " + std::to_string(atoi(n.c_str() + 1) + 1);
        if (n.rfind("hat_", 0) == 0) {
            std::string d = n.substr(4);
            d[0] = (char)toupper((unsigned char)d[0]);
            return "Hat " + d;
        }
        char sign = 0;
        if (!n.empty() && (n.back() == '+' || n.back() == '-')) sign = n.back(), n.pop_back();
        std::string s;
        if (n == "s0" || n == "s1") s = std::string("Slider ") + (char)(n[1] + 1);
        else { for (auto& ch : n) ch = (char)toupper((unsigned char)ch); s = n + " Axis"; }
        if (sign) s += std::string(" ") + sign;
        return s;
    }
    return a;
}

bool bind_cell_used(int act, int col) { return !(col == 1 && kActs[act].kind == ACT_STEER); }

std::string bind_text(int act, int col) {
    if (col == 2 && kActs[act].kind != ACT_BUTTON) {
        std::string ax = wheel_axis(kActs[act].kind);
        return ax.empty() || ax == "none" ? "" : source_label("wheel." + ax);
    }
    std::string first;
    int n = 0;
    for (const std::string& a : split_alts(bind_spec(act)))
        if (alt_column(a) == col) { if (!n++) first = source_label(a); }
    if (n > 1) first += " +";
    return first;
}

void set_spec(int act, const std::string& s) { put("input", kActs[act].key, s); }

void clear_bind(int act, int col) {
    if (col == 2 && kActs[act].kind != ACT_BUTTON) { put("wheel", kAxisKey[kActs[act].kind] + 6, "none"); return; }
    auto alts = split_alts(bind_spec(act));
    alts.erase(std::remove_if(alts.begin(), alts.end(), [&](const std::string& a) { return alt_column(a) == col; }), alts.end());
    set_spec(act, join_alts(alts));
}

// A new source for one cell. Buttons move: the source leaves any other button
// action that had it; the action it left comes back ("" none).
std::string set_bind(int act, int col, const std::string& src) {
    std::string moved;
    if (col == 2 && kActs[act].kind != ACT_BUTTON) {
        put("wheel", kAxisKey[kActs[act].kind] + 6, src.substr(6));
        if (kActs[act].kind != ACT_STEER)   // the pedal's rest end is found again
            config_set_mem(kActs[act].kind == ACT_GAS ? "wheel.gas_pedal" : "wheel.brake_pedal", "");
        return moved;
    }
    auto alts = split_alts(bind_spec(act));
    alts.erase(std::remove_if(alts.begin(), alts.end(), [&](const std::string& a) { return alt_column(a) == col; }), alts.end());
    alts.push_back(src);
    set_spec(act, join_alts(alts));
    if (kActs[act].kind == ACT_BUTTON)
        for (int i = 0; i < NACT; i++) {
            if (i == act || kActs[i].kind != ACT_BUTTON) continue;
            auto o = split_alts(bind_spec(i));
            auto it = std::find(o.begin(), o.end(), src);
            if (it == o.end()) continue;
            o.erase(it);
            set_spec(i, join_alts(o));
            moved = kActs[i].label;
        }
    return moved;
}

void reset_binds() {
    for (int i = 0; i < NACT; i++) set_spec(i, config_default(std::string("input.") + kActs[i].key));
    for (int k = 1; k < 4; k++) put("wheel", kAxisKey[k] + 6, config_default(kAxisKey[k]));
    for (int n = 0; n < 64; n++)   // older files' wheel button table
        if (!config_str(("wheel.button_" + std::to_string(n)).c_str(), "").empty())
            put("wheel", ("button_" + std::to_string(n)).c_str(), "");
}

// ---- capture: the next new input becomes a cell's binding -----------------
constexpr DWORD CAPTURE_MS = 6000;
struct Capture {
    int act = -1, col = 0;
    DWORD t0 = 0;
    WORD xprev[4] = {};
    BYTE ltprev[4] = {}, rtprev[4] = {};
    uint32_t hprev = 0;
    float hlt = 0, hrt = 0;
    uint64_t wprev = 0;
    int povprev = -1;
    float wbase[8] = {};
    bool keys[256] = {};
} cap;
std::string g_note;          // a line for the help strip after a capture ("Cross: A")
uint64_t g_note_until = 0;

void start_capture(int act, int col) {
    cap = Capture{};
    cap.act = act;
    cap.col = col;
    cap.t0 = GetTickCount();
    for (DWORD i = 0; i < 4; i++) {
        XINPUT_STATE s{};
        if (XInputGetState(i, &s) == ERROR_SUCCESS) {
            cap.xprev[i] = s.Gamepad.wButtons;
            cap.ltprev[i] = s.Gamepad.bLeftTrigger;
            cap.rtprev[i] = s.Gamepad.bRightTrigger;
        }
    }
    const HidPadState& h = input_hid_state();
    cap.hprev = h.buttons, cap.hlt = h.lt, cap.hrt = h.rt;
    const WheelState& w = input_wheel_state();
    cap.wprev = w.buttons;
    cap.povprev = w.pov;
    for (int i = 0; i < 8; i++) cap.wbase[i] = w.axes[i];
    for (int vk = 1; vk < 256; vk++) cap.keys[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;
    g_note.clear();
}

std::string hat_name(int deg) {
    if (deg >= 315 || deg < 45) return "wheel.hat_up";
    if (deg < 135) return "wheel.hat_right";
    if (deg < 225) return "wheel.hat_down";
    return "wheel.hat_left";
}

std::string capture_pad() {
    ActKind k = kActs[cap.act].kind;
    static const struct { WORD bit; const char* n; } xb[] = {
        {XINPUT_GAMEPAD_A, "a"}, {XINPUT_GAMEPAD_B, "b"}, {XINPUT_GAMEPAD_X, "x"}, {XINPUT_GAMEPAD_Y, "y"},
        {XINPUT_GAMEPAD_LEFT_SHOULDER, "lb"}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, "rb"}, {XINPUT_GAMEPAD_BACK, "back"},
        {XINPUT_GAMEPAD_START, "start"}, {XINPUT_GAMEPAD_LEFT_THUMB, "ls"}, {XINPUT_GAMEPAD_RIGHT_THUMB, "rs"},
        {XINPUT_GAMEPAD_DPAD_UP, "dpup"}, {XINPUT_GAMEPAD_DPAD_DOWN, "dpdown"}, {XINPUT_GAMEPAD_DPAD_LEFT, "dpleft"},
        {XINPUT_GAMEPAD_DPAD_RIGHT, "dpright"}};
    static const struct { uint32_t bit; const char* n; } hb[] = {
        {HidPadState::CROSS, "a"}, {HidPadState::CIRCLE, "b"}, {HidPadState::SQUARE, "x"}, {HidPadState::TRIANGLE, "y"},
        {HidPadState::L1, "lb"}, {HidPadState::R1, "rb"}, {HidPadState::SHARE, "back"}, {HidPadState::TOUCHPAD, "back"},
        {HidPadState::OPTIONS, "start"}, {HidPadState::L3, "ls"}, {HidPadState::R3, "rs"}, {HidPadState::UP, "dpup"},
        {HidPadState::DOWN, "dpdown"}, {HidPadState::LEFT, "dpleft"}, {HidPadState::RIGHT, "dpright"}};
    // sticks: a full axis for steering, a half axis for anything else
    auto stick = [&](const char* n, float v) -> std::string {
        if (std::fabs(v) < 0.75f) return "";
        if (k == ACT_STEER) return std::string("pad.") + n;
        return std::string("pad.") + n + (v > 0 ? "+" : "-");
    };
    std::string got;
    for (DWORD i = 0; i < 4 && got.empty(); i++) {
        XINPUT_STATE s{};
        if (XInputGetState(i, &s) != ERROR_SUCCESS) continue;
        const XINPUT_GAMEPAD& g = s.Gamepad;
        WORD down = g.wButtons & ~cap.xprev[i];
        if (k != ACT_STEER)
            for (auto& b : xb)
                if (down & b.bit) { got = std::string("pad.") + b.n; break; }
        if (got.empty() && k != ACT_STEER) {
            if (g.bLeftTrigger > 180 && cap.ltprev[i] < 120) got = "pad.lt";
            else if (g.bRightTrigger > 180 && cap.rtprev[i] < 120) got = "pad.rt";
        }
        const char* names[4] = {"lx", "ly", "rx", "ry"};
        SHORT v[4] = {g.sThumbLX, g.sThumbLY, g.sThumbRX, g.sThumbRY};
        for (int a = 0; a < 4 && got.empty(); a++) {
            if (k == ACT_STEER && (a == 1 || a == 3)) continue;
            got = stick(names[a], v[a] / 32767.0f);
        }
        cap.xprev[i] = g.wButtons, cap.ltprev[i] = g.bLeftTrigger, cap.rtprev[i] = g.bRightTrigger;
    }
    const HidPadState& h = input_hid_state();
    if (got.empty() && h.connected) {
        uint32_t down = h.buttons & ~cap.hprev;
        if (k != ACT_STEER)
            for (auto& b : hb)
                if (down & b.bit) { got = std::string("pad.") + b.n; break; }
        if (got.empty() && k != ACT_STEER) {
            if (h.lt > 0.7f && cap.hlt < 0.45f) got = "pad.lt";
            else if (h.rt > 0.7f && cap.hrt < 0.45f) got = "pad.rt";
        }
        const char* names[4] = {"lx", "ly", "rx", "ry"};
        float v[4] = {h.lx, h.ly, h.rx, h.ry};
        for (int a = 0; a < 4 && got.empty(); a++) {
            if (k == ACT_STEER && (a == 1 || a == 3)) continue;
            got = stick(names[a], v[a]);
        }
    }
    cap.hprev = h.buttons, cap.hlt = h.lt, cap.hrt = h.rt;
    return got;
}

std::string capture_key() {
    for (int vk = 1; vk < 256; vk++) {
        bool d = (GetAsyncKeyState(vk) & 0x8000) != 0;
        bool fresh = d && !cap.keys[vk];
        cap.keys[vk] = d;
        if (!fresh || vk == VK_ESCAPE) continue;
        std::string n = input_key_name(vk);
        if (!n.empty()) return "key." + n;
    }
    return "";
}

std::string capture_wheel() {
    const WheelState& w = input_wheel_state();
    if (!w.connected) return "";
    ActKind k = kActs[cap.act].kind;
    int best = -1;
    float bd = 0;
    for (int i = 0; i < 8; i++) {
        float d = w.axes[i] - cap.wbase[i];
        if (std::fabs(d) > std::fabs(bd)) bd = d, best = i;
    }
    if (k != ACT_BUTTON) {
        if (best >= 0 && std::fabs(bd) > (k == ACT_STEER ? 0.25f : 0.5f)) return std::string("wheel.") + kWheelAxisNames[best];
        return "";
    }
    uint64_t down = w.buttons & ~cap.wprev;
    cap.wprev = w.buttons;
    for (int i = 0; i < 64; i++)
        if (down >> i & 1) return "wheel.b" + std::to_string(i);
    if (w.pov >= 0 && cap.povprev < 0) return hat_name(w.pov);
    cap.povprev = w.pov;
    if (best >= 0 && std::fabs(bd) > 0.6f) {   // a pedal or lever: the half of the axis it moved into
        float v = w.axes[best];
        return std::string("wheel.") + kWheelAxisNames[best] + (v > cap.wbase[best] ? "+" : "-");
    }
    return "";
}

void poll_capture() {
    if (cap.act < 0) return;
    bool esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) && !cap.keys[VK_ESCAPE];
    if (esc || GetTickCount() - cap.t0 > CAPTURE_MS) {
        g_note = esc ? "Unchanged." : "Nothing was pressed: unchanged.";
        g_note_until = vblank() + 180;
        cap.act = -1;
        fe_play_se(2);
        return;
    }
    std::string got = cap.col == 0 ? capture_pad() : cap.col == 1 ? capture_key() : capture_wheel();
    if (got.empty()) return;
    int act = cap.act;
    std::string moved = set_bind(act, cap.col, got);
    cap.act = -1;
    g_note = std::string(kActs[act].label) + ": " + source_label(got);
    if (!moved.empty()) g_note += "  (no longer on " + moved + ")";
    g_note_until = vblank() + 240;
    fe_play_se(4);
}

// ---- the pages -----------------------------------------------------------
enum Kind { HEAD, COLS, CHOICE, METER, ACTION, INFO, BIND };
struct Row {
    Kind kind;
    std::string label, help;
    uint32_t colour = C_HEAD_Y;                    // HEAD
    std::vector<std::string> opts;                 // CHOICE
    std::function<int()> get;                      // CHOICE: option, METER: value
    std::function<void(int)> set;
    int vmax = 200;                                // METER: 0..vmax in fives
    std::function<std::string()> value;            // ACTION / INFO
    std::function<void(int)> act;                  // ACTION: 0 Cross, -1 / 1 Left / Right
    std::function<bool()> enabled;
    int bind = -1;                                 // BIND: the action
    bool selectable() const { return kind == CHOICE || kind == METER || kind == ACTION || kind == BIND; }
    bool on() const { return !enabled || enabled(); }
};
struct Page { std::string title, blurb; std::vector<Row> rows; int pinned = 0; };

Row head(const char* t, uint32_t c) { Row r{HEAD, t, ""}; r.colour = c; return r; }
Row choice(const char* label, const char* help, std::vector<std::string> opts, std::function<int()> get,
           std::function<void(int)> set) {
    Row r{CHOICE, label, help};
    r.opts = std::move(opts);
    r.get = std::move(get);
    r.set = std::move(set);
    return r;
}
// an on / off setting kept in a g_cfg flag and one ini key
Row flag(const char* label, const char* help, const char* off, const char* on, bool* f, const char* sec, const char* key) {
    return choice(label, help, {off, on}, [f] { return *f ? 1 : 0; }, [f, sec, key](int v) {
        *f = v != 0;
        put(sec, key, b01(*f));
    });
}

struct Res { const char* name; int w, h; };
const Res kRes[] = {{"Native", 320, 240}, {"2x", 640, 480}, {"720p", 1280, 720},
                    {"1080p", 1920, 1080}, {"1440p", 2560, 1440}, {"4K", 3840, 2160}};
const int kLocks[] = {0, 180, 270, 360, 450, 540, 720};

std::vector<Page> g_pages;

void build_pages() {
    g_pages.clear();
    {   // ---- the game
        Page p{"Game Settings", "Arcade Mode, the opponents and your car."};
        p.rows.push_back(head("Arcade Mode", C_HEAD_Y));
        p.rows.push_back(choice("Cars & Courses", "All Open: every course and maker in Arcade Mode. Your save is not changed.",
                                {"As Earned", "All Open"}, [] { return g_cfg.unlock_all_tracks ? 1 : 0; }, [](int v) {
                                    g_cfg.unlock_all_tracks = v != 0;
                                    put("game", "unlock_all", b01(v));
                                    if (config_int("dev.unlock_all_tracks", 0)) put("dev", "unlock_all_tracks", "0");
                                }));
        p.rows.push_back(flag("Extra Courses", "Special Stage Route 11, Autumn Ring Mini and Sunset Coast Road in Arcade Mode.",
                              "Off", "On", &g_cfg.arcade_extra, "game", "arcade_extra_courses"));
        p.rows.push_back(head("Racing", C_HEAD_R));
        p.rows.push_back(flag("Opponents", "Smarter: varied lines, safer braking, and they race you for position.",
                              "Original", "Smarter", &g_cfg.smart_ai, "game", "smart_ai"));
        p.rows.push_back(flag("Braking", "Stable: no snap when braking or lifting off with the wheel turned.",
                              "Original", "Stable", &g_cfg.stable_braking, "game", "stable_braking"));
        p.rows.push_back(flag("Pit Lanes", "Open: drive into the pits. Custom Race stops for tyres and fuel.",
                              "Closed", "Open", &g_cfg.open_pits, "game", "open_pits"));
        p.rows.push_back(choice("Restart", "Restart in the pause menu of races, time trials and licence tests.",
                                {"Off", "On"}, [] { return g_pause_restart ? 1 : 0; }, [](int v) {
                                    g_pause_restart = v != 0;
                                    put("game", "restart_option", b01(v));
                                }));
        p.rows.push_back(head("Controller", C_HEAD_B));
        p.rows.push_back(choice("Controller Type", "What the game is told is plugged in. DualShock: analogue steering, gas and brake.",
                                {"DualShock", "Digital"},
                                [] { return config_str("input.controller", "dualshock") == "digital" ? 1 : 0; },
                                [](int v) { put("input", "controller", v ? "digital" : "dualshock"); }));
        g_pages.push_back(std::move(p));
    }
    {   // ---- screen
        Page p{"Display", "The picture's size and shape, and the race HUD."};
        p.rows.push_back(head("Screen", C_HEAD_Y));
        p.rows.push_back(choice("Resolution", "The picture is drawn at this size. Takes effect the next time the game starts.",
                                {kRes[0].name, kRes[1].name, kRes[2].name, kRes[3].name, kRes[4].name, kRes[5].name},
                                [] {
                                    int w = config_int("video.render_width", 2560), h = config_int("video.render_height", 1440), r = 4;
                                    for (int i = 0; i < 6; i++)
                                        if (kRes[i].w == w && kRes[i].h == h) r = i;
                                    return r;
                                },
                                [](int v) {
                                    put("video", "render_width", std::to_string(kRes[v].w));
                                    put("video", "render_height", std::to_string(kRes[v].h));
                                }));
        p.rows.push_back(choice("Display Mode", "Borderless full screen on the monitor the window is on. F11 also switches.",
                                {"Window", "Full Screen"}, [] { return host_is_fullscreen() ? 1 : 0; },
                                [](int v) { host_set_fullscreen(v != 0); }));
        p.rows.push_back(choice("Widescreen", "16:9 in races and replays. The menus stay 4:3.", {"Off", "On"},
                                [] { return g_cfg.widescreen ? 1 : 0; }, [](int v) {
                                    g_cfg.widescreen = v != 0;
                                    pgxp_set_ws_scale(g_cfg.widescreen ? 0.75 : 1.0);
                                    put("video", "widescreen", b01(v));
                                    render_settings_changed();
                                }));
        p.rows.push_back(head("Race HUD", C_HEAD_R));
        p.rows.push_back(choice("HUD Style", "HD: the race HUD redrawn at full resolution.", {"Original", "HD"},
                                [] { return std::clamp(config_int("video.hud_style", 1), 0, 1); }, [](int v) {
                                    put("video", "hud_style", std::to_string(v));
                                    render_settings_changed();
                                }));
        Row pos = choice("HUD Position", "Where the race HUD sits on a widescreen picture.",
                         {"Stretched", "4:3 Centre", "Screen Edges"},
                         [] { return std::clamp(config_int("video.hud", 2), 0, 2); }, [](int v) {
                             put("video", "hud", std::to_string(v));
                             render_settings_changed();
                         });
        pos.enabled = [] { return g_cfg.widescreen; };
        p.rows.push_back(pos);
        g_pages.push_back(std::move(p));
    }
    {   // ---- picture
        Page p{"Picture Quality", "How the 3D scenery and cars are drawn."};
        p.rows.push_back(head("Scenery", C_HEAD_Y));
        p.rows.push_back(flag("Draw Distance", "Whole Track: every part of the course is drawn, no pop-in.",
                              "Original", "Whole Track", &g_cfg.full_track, "video", "full_track"));
        p.rows.push_back(flag("Geometry", "Corrected: no wobbling polygons, perspective-correct textures.",
                              "Original", "Corrected", &g_cfg.pgxp, "video", "pgxp"));
        p.rows.push_back(flag("Textures", "Smooth: bilinear filtering of the 3D scenery.", "Sharp", "Smooth",
                              &g_cfg.texture_filter, "video", "texture_filter"));
        p.rows.push_back(head("Cars", C_HEAD_R));
        p.rows.push_back(flag("Car Detail", "Full: opponents keep their near model at any distance.",
                              "Original", "Full", &g_cfg.full_detail_cars, "video", "full_detail_cars"));
        p.rows.push_back(choice("Menu Anti-Aliasing", "Supersampled car models on the menu screens.", {"Off", "On"},
                                [] { return config_int("video.menu_ssaa", 2) ? 1 : 0; }, [](int v) {
                                    int cur = config_int("video.menu_ssaa", 2);
                                    put("video", "menu_ssaa", std::to_string(v ? (cur > 0 ? cur : 2) : 0));
                                    render_settings_changed();
                                }));
        g_pages.push_back(std::move(p));
    }
    {   // ---- button mapping
        Page p{"Button Mapping", "Controller, keyboard and racing wheel."};
        p.pinned = 1;
        p.rows.push_back(Row{COLS, "", ""});
        for (int i = 0; i < NACT; i++) {
            Row r{BIND, kActs[i].label, ""};
            r.bind = i;
            p.rows.push_back(r);
        }
        Row reset{ACTION, "Reset to Defaults", "Every action back to its default buttons, keys and wheel inputs."};
        reset.value = [] { return std::string(); };
        reset.act = [](int d) { if (d == 0) { reset_binds(); g_note = "Every binding is back to its default."; g_note_until = vblank() + 240; } };
        p.rows.push_back(reset);
        g_pages.push_back(std::move(p));
    }
    {   // ---- racing wheel
        Page p{"Racing Wheel", "Steering, pedals and force feedback."};
        p.rows.push_back(head("Racing Wheel", C_HEAD_Y));
        Row st{INFO, "Wheel", ""};
        st.value = [] {
            const WheelState& w = input_wheel_state();
            if (!w.connected) return std::string("Not Connected");
            std::string n = w.name;
            if (n.size() > 18) n = n.substr(0, 17) + ".";
            return n;
        };
        p.rows.push_back(st);
        p.rows.push_back(choice("Steering Lock", "How far the rim turns for full lock. The wheel stops there.",
                                {"Whole Wheel", "180 Degrees", "270 Degrees", "360 Degrees", "450 Degrees", "540 Degrees", "720 Degrees"},
                                [] {
                                    int lock = config_int("wheel.steer_lock", 0), r = 0;
                                    for (int i = 0; i < 7; i++)
                                        if (kLocks[i] == lock) r = i;
                                    return r;
                                },
                                [](int v) { put("wheel", "steer_lock", std::to_string(kLocks[v])); }));
        p.rows.push_back(choice("Pedals", "Auto finds each pedal's rest end. Inverted: released is the axis maximum.",
                                {"Auto", "Inverted", "Normal"},
                                [] {
                                    std::string m = config_str("wheel.pedals", "auto");
                                    return m == "inverted" ? 1 : m == "normal" ? 2 : 0;
                                },
                                [](int v) { put("wheel", "pedals", v == 1 ? "inverted" : v == 2 ? "normal" : "auto"); }));
        p.rows.push_back(choice("Force Direction", "Inverted: for a wheel that pushes the wrong way in the test.",
                                {"Normal", "Inverted"}, [] { return config_int("wheel.ffb_invert", 0) ? 1 : 0; },
                                [](int v) { put("wheel", "ffb_invert", b01(v)); }));
        Row test{ACTION, "Test Force", "Left / Right: a short push that way. The rim should turn the same way."};
        test.value = [] { return std::string("Left  /  Right"); };
        test.act = [](int d) { if (d) wheel_test_pulse(d); };
        test.enabled = [] { return input_wheel_state().connected; };
        p.rows.push_back(test);
        p.rows.push_back(head("Force Feedback", C_HEAD_R));
        static const struct { const char* key; const char* label; const char* help; int def, max; } kSliders[] = {
            {"wheel.ffb", "Overall", "The strength of every force.", 100, 200},
            {"wheel.self_align", "Tyre Pull", "The front tyres pulling the wheel straight, lighter as they slide.", 100, 200},
            {"wheel.collisions", "Collisions", "Knocks from hitting walls and cars.", 100, 200},
            {"wheel.road_feel", "Road Feel", "Kerbs, gravel and the road surface.", 100, 200},
            {"wheel.spring", "Centring", "A spring back to the centre.", 100, 200},
            {"wheel.damper", "Damping", "Weight that slows the rim down.", 100, 200},
            {"wheel.friction", "Friction", "Resistance to turning the rim at all.", 100, 200},
            {"wheel.min_force", "Minimum Force", "Lifts small forces over a wheel's dead zone.", 0, 50},
        };
        for (auto& s : kSliders) {
            Row r{METER, s.label, s.help};
            r.vmax = s.max;
            const char* key = s.key;
            int def = s.def, mx = s.max;
            r.get = [key, def, mx] { return std::clamp(config_int(key, def), 0, mx); };
            r.set = [key](int v) { put("wheel", key + 6, std::to_string(v)); };
            p.rows.push_back(r);
        }
        g_pages.push_back(std::move(p));
    }
}

// ---- state ---------------------------------------------------------------
int g_page = -1;          // ours up (index), -1 a game page
bool g_edit = false;      // editing (rows) rather than choosing a page
int g_row = 0, g_col = 0, g_top = 0;
uint64_t g_flip_vb = 0;   // the page came up (for its slide-in)
int g_flip_dir = 0;
// a press the runtime makes for the game: the button, for how long, then a wait for the page
struct Inject { uint16_t btn = 0; uint64_t until = 0, give_up = 0; int want_page = -1; bool leave = false; } g_inj;
uint16_t g_prev = 0;
uint64_t g_last_vb = ~0ull;
int g_repeat[4];

int first_row(const Page& p) {
    for (int i = 0; i < (int)p.rows.size(); i++)
        if (p.rows[i].selectable() && p.rows[i].on()) return i;
    return -1;
}
void keep_visible() {
    const Page& p = g_pages[(size_t)g_page];
    int window = LINES - p.pinned;
    if (g_row < p.pinned) return;
    int r = g_row - p.pinned;
    // a section head just above the row stays in sight
    int want_top = r;
    if (r > 0 && p.rows[(size_t)g_row - 1].kind == HEAD) want_top = r - 1;
    if (want_top < g_top) g_top = want_top;
    if (r >= g_top + window) g_top = r - window + 1;
    g_top = std::clamp(g_top, 0, std::max(0, (int)p.rows.size() - p.pinned - window));
}
void show_page(int i, int dir) {
    if (g_pages.empty()) build_pages();
    g_page = i;
    g_edit = false;
    g_row = first_row(g_pages[(size_t)i]);
    g_col = 0;
    g_top = 0;
    g_flip_vb = vblank();
    g_flip_dir = dir;
    fe_play_se(0);
}
// leave our pages to the game's page on that side (dir -1: its last, 1: its first)
void leave(int dir) {
    int want = dir < 0 ? GAME_PAGES - 1 : 0, cur = mem_r8(OPT_MENU + 1);
    fe_play_se(0);
    if (cur == want) { g_page = -1; return; }
    g_inj = Inject{};
    g_inj.btn = dir < 0 ? B_LEFT : B_RIGHT;
    g_inj.until = vblank() + 6;
    g_inj.give_up = vblank() + 90;
    g_inj.want_page = want;
}

void step_row(int d) {
    const Page& p = g_pages[(size_t)g_page];
    int n = (int)p.rows.size();
    for (int k = 1; k < n; k++) {
        int i = (g_row + d * k + n * 4) % n;
        if (p.rows[(size_t)i].selectable() && p.rows[(size_t)i].on()) { g_row = i; break; }
    }
    keep_visible();
    fe_play_se(0);
}

void change(Row& r, int d) {
    if (!r.on()) return;
    if (r.kind == CHOICE) {
        int n = (int)r.opts.size(), v = std::clamp(r.get(), 0, n - 1);
        int nv = std::clamp(v + d, 0, n - 1);
        if (nv == v) return;
        r.set(nv);
        fe_play_se(0);
    } else if (r.kind == METER) {
        int v = r.get(), nv = std::clamp(v + d * 5, 0, r.vmax);
        if (nv == v) return;
        r.set(nv);
        fe_play_se(0);
    } else if (r.kind == ACTION && r.act) {
        r.act(d);
    }
}

// One vblank of the pad while the Options screen is up (pressed bits).
void navigate(uint16_t held) {
    uint16_t edge = held & ~g_prev;
    g_prev = held;
    // directions repeat while held
    static const uint16_t dirs[4] = {B_UP, B_DOWN, B_LEFT, B_RIGHT};
    bool fire[4];
    for (int i = 0; i < 4; i++) {
        if (!(held & dirs[i])) { g_repeat[i] = 0; fire[i] = false; continue; }
        fire[i] = g_repeat[i] == 0 || (g_repeat[i] > 24 && g_repeat[i] % 5 == 0);
        g_repeat[i]++;
    }
    bool up = fire[0], down = fire[1], left = fire[2], right = fire[3];
    if (g_inj.btn || cap.act >= 0) return;
    if (g_page < 0) {
        if (!choosing()) return;
        int cur = mem_r8(OPT_MENU + 1);
        if (cur == GAME_PAGES - 1 && (edge & B_RIGHT)) show_page(0, 1);
        else if (cur == 0 && (edge & B_LEFT)) { if (g_pages.empty()) build_pages(); show_page((int)g_pages.size() - 1, -1); }
        return;
    }
    Page& p = g_pages[(size_t)g_page];
    bool back = edge & (B_TRI | B_CIRCLE);
    if (!g_edit) {
        if (edge & B_LEFT) { if (g_page == 0) leave(-1); else show_page(g_page - 1, -1); }
        else if (edge & B_RIGHT) { if (g_page + 1 == (int)g_pages.size()) leave(1); else show_page(g_page + 1, 1); }
        else if ((edge & B_CROSS) && g_row >= 0) { g_edit = true; fe_play_se(4); keep_visible(); }
        else if (back) {   // the game leaves Options
            g_inj = Inject{};
            g_inj.btn = B_TRI;
            g_inj.until = vblank() + 8;
            g_inj.give_up = vblank() + 60;
            g_inj.leave = true;
        }
        return;
    }
    if (back) { g_edit = false; fe_play_se(2); return; }
    if (g_row < 0) return;
    if (up) step_row(-1);
    if (down) step_row(1);
    Row& r = p.rows[(size_t)g_row];
    if (r.kind == BIND) {
        if (left || right) {
            int c = g_col;
            for (int k = 0; k < 3; k++) {
                c = (c + (left ? 2 : 1)) % 3;
                if (bind_cell_used(r.bind, c)) break;
            }
            g_col = c;
            fe_play_se(0);
        }
        if (!bind_cell_used(r.bind, g_col)) g_col = 0;
        if (edge & B_CROSS) { start_capture(r.bind, g_col); fe_play_se(4); }
        if (edge & B_SQUARE) { clear_bind(r.bind, g_col); fe_play_se(2); }
        return;
    }
    if (left) change(r, -1);
    if (right) change(r, 1);
    if (edge & B_CROSS) {
        if (r.kind == ACTION) { if (r.on() && r.act) { r.act(0); fe_play_se(4); } }
        else if (r.kind == CHOICE && r.on()) {   // Cross steps through the choices too
            int n = (int)r.opts.size();
            r.set((std::clamp(r.get(), 0, n - 1) + 1) % n);
            fe_play_se(0);
        }
    }
}

void reset_state() {
    g_page = -1;
    g_edit = false;
    g_inj = Inject{};
    cap.act = -1;
    g_note.clear();
}

}  // namespace

bool options_pages_active() { return g_page >= 0 && on_options(); }

bool options_pages_pad(uint8_t& lo, uint8_t& hi) {
    if (g_cfg.headless) return false;
    if (!on_options()) {
        if (g_page >= 0 || g_inj.btn) reset_state();
        g_prev = 0;
        return false;
    }
    uint16_t held = (uint16_t)~(lo | hi << 8);
    uint64_t now = vblank();
    if (now != g_last_vb) {
        g_last_vb = now;
        navigate(held);
    }
    if (g_inj.btn) {   // the runtime's press for the game
        uint16_t press = now < g_inj.until ? g_inj.btn : 0;
        bool done = now >= g_inj.until && (g_inj.want_page < 0 || (mem_r8(OPT_MENU + 13) == g_inj.want_page && choosing()));
        if (g_inj.leave) done = now >= g_inj.until + 2;
        if (done || now > g_inj.give_up) {
            if (!g_inj.leave) g_page = -1;
            g_inj = Inject{};
        }
        lo = (uint8_t)~press;
        hi = (uint8_t)(~press >> 8);
        return true;
    }
    if (g_page >= 0) { lo = hi = 0xFF; return true; }
    // a game page: the press that brings one of ours up is not the game's
    if (choosing()) {
        int cur = mem_r8(OPT_MENU + 1);
        uint16_t mask = cur == GAME_PAGES - 1 ? B_RIGHT : cur == 0 ? B_LEFT : 0;
        lo |= (uint8_t)mask;
        hi |= (uint8_t)(mask >> 8);
    }
    return false;
}

void options_pages_frame() {
    if (g_page < 0) { if (cap.act >= 0) cap.act = -1; return; }
    poll_capture();
}

void options_pages_draw(FeCanvas& c) {
    using namespace fe;
    if (g_page < 0 || g_page >= (int)g_pages.size()) return;
    Page& p = g_pages[(size_t)g_page];
    std::vector<FeString> strs;
    std::vector<FeBox> boxes;
    float k = 3.4f * c.u;
    auto nat_w = [&](const std::string& s, int cap) { return c.text_w(s, std::max(14 * c.u, cap * k * 0.95f), 1) / k; };
    auto str = [&](const std::string& s, int x, int y0, int h, int cap, uint32_t bgr, bool centre = false) {
        if (s.empty()) return;
        int w = (int)std::ceil(nat_w(s, cap));
        if (centre) x = 160 - w / 2;
        int x1 = centre ? 320 - x : x + w;
        strs.push_back({s, x, y0, x1, y0 + h, cap, bgr});
    };
    str("Options", 121, 18, 25, 20, C_TEXT);
    str(p.title, 0, 49, 25, 15, g_edit ? C_DIMMED : C_TEXT, true);
    if (!g_edit && c.t % 33 < 25) {   // the page markers, blinking as the game's
        boxes.push_back({28, 55, 34, 67, C_MARK, false});
        boxes.push_back({286, 55, 292, 67, C_MARK, false});
    }
    // the rows shown: the pinned ones, then a window of the rest
    std::vector<int> shown;
    for (int i = 0; i < p.pinned; i++) shown.push_back(i);
    int window = LINES - p.pinned;
    for (int i = p.pinned + g_top; i < (int)p.rows.size() && (int)shown.size() < LINES; i++) shown.push_back(i);
    (void)window;
    bool blink = (c.t / 20) % 2 == 0;
    float val_x = 0, val_w = 0, val_y = 0;
    bool val_arrows = false;
    for (int line = 0; line < (int)shown.size(); line++) {
        int idx = shown[(size_t)line];
        Row& r = p.rows[(size_t)idx];
        int y0 = LINE0 + LINE_H * line;
        bool sel = g_edit && idx == g_row;
        uint32_t lc = r.on() ? C_TEXT : C_OFF;
        switch (r.kind) {
        case HEAD: str(r.label, 19, y0, 17, 10, r.colour); break;
        case COLS:
            for (int col = 0; col < 3; col++)
                str(kColName[col], BIND_X[col], y0, 17, 10, col == 0 ? C_HEAD_B : col == 1 ? C_HEAD_Y : C_HEAD_R);
            break;
        case BIND: {
            str(r.label, 30, y0, 17, 13, C_TEXT);
            for (int col = 0; col < 3; col++) {
                bool used = bind_cell_used(r.bind, col);
                bool here = sel && col == g_col;
                if (here) boxes.push_back({(float)BIND_X[col] - 4, (float)y0 + 1, (float)BIND_X[col] + 64, (float)y0 + 15, C_SEL, true});
                std::string t;
                if (here && cap.act >= 0) t = blink ? "Press..." : "";
                else t = used ? bind_text(r.bind, col) : "";
                if (used && t.empty() && !(here && cap.act >= 0)) t = "-";
                while (t.size() > 3 && nat_w(t, 10) > 64) t = t.substr(0, t.size() - 2) + ".";
                str(t, BIND_X[col], y0, 15, 10, used ? C_TEXT : C_OFF);
            }
            break;
        }
        default: {
            if (sel) boxes.push_back({22, (float)y0 + 1, 298, (float)y0 + 16, C_SEL, true});
            str(r.label, 30, y0, 17, 13, lc);
            std::string v;
            if (r.kind == CHOICE) v = r.opts[(size_t)std::clamp(r.get(), 0, (int)r.opts.size() - 1)];
            else if (r.value) v = r.value();
            if (r.kind == METER) {
                int val = r.get(), lit = (int)std::lround(16.0 * val / std::max(1, r.vmax));
                for (int s = 0; s < 16; s++)
                    boxes.push_back({(float)(200 + 5 * s), (float)y0 + 1, (float)(204 + 5 * s), (float)y0 + 13, s < lit ? C_LIT : C_UNLIT, false});
                v = std::to_string(val) + "%";
                str(v, 284, y0, 15, 10, lc);
                if (sel) { val_x = 200; val_w = 80; val_y = y0 + 7.0f; val_arrows = true; }
            } else {
                str(v, 200, y0, 15, 10, lc);
                if (sel && r.kind == CHOICE && r.on()) { val_x = 200; val_w = nat_w(v, 10); val_y = y0 + 7.5f; val_arrows = true; }
            }
            break;
        }
        }
    }
    FeTextPanel m = fe_text_panel(c, strs, boxes, "GRAN TURISMO", "fe_menu", "OPTIONS");
    float u = c.u;
    c.layer();
    // the value being changed between arrows
    if (val_arrows) c.arrows(m.X(val_x + val_w * 0.5f), m.Y(val_y), (val_w * 0.5f) * m.k + 16 * u, 9 * u, true);
    // more rows above / below
    int rest = (int)p.rows.size() - p.pinned;
    if (rest > window) {
        float x = m.x1 - 46 * u;
        uint32_t on = rgba(255, 255, 255, 200), off = rgba(255, 255, 255, 40);
        float ya = m.Y(LINE0 + LINE_H * p.pinned) + 4 * u, yb = m.Y(LINE0 + LINE_H * LINES) - 4 * u;
        uint32_t ca = g_top > 0 ? on : off, cb = g_top + window < rest ? on : off;
        c.quad(x - 12 * u, ya + 12 * u, x, ya, x, ya, x + 12 * u, ya + 12 * u, ca, ca, 1.2f * u);
        c.quad(x - 12 * u, yb - 12 * u, x + 12 * u, yb - 12 * u, x, yb, x, yb, cb, cb, 1.2f * u);
    }
    // the help strip: the row's help while editing, the page's blurb while choosing
    std::string help;
    if (cap.act >= 0) {
        help = std::string("Press the ") + (cap.col == 0 ? "controller input" : cap.col == 1 ? "key" : "wheel input") +
               " for " + kActs[cap.act].label + ".   Esc: keep it as it is.";
    } else if (!g_note.empty() && vblank() < g_note_until) {
        help = g_note;
    } else if (g_edit && g_row >= 0) {
        const Row& r = p.rows[(size_t)g_row];
        help = r.kind == BIND ? std::string(kColName[g_col]) + " for " + kActs[r.bind].label +
                                    ".   Set: press a new input.   Clear: none."
                              : r.help;
    } else {
        help = p.blurb;
    }
    float hy = std::max(m.y1 + 36 * u, 0.0f);
    hy = std::min(hy, c.H - 122 * u);
    c.text(help, m.cx, hy, 24 * u, SOFT, SOFT, 0, 1, 0, 2 * u);
    if (cap.act >= 0) c.footer({});
    else if (!g_edit) c.footer({{2, "Page"}, {0, "Select"}, {1, "Back"}});
    else if (g_row >= 0 && p.rows[(size_t)g_row].kind == BIND) c.footer({{3, "Choose"}, {0, "Set"}, {5, "Clear"}, {1, "Back"}});
    else c.footer({{3, "Choose"}, {2, "Change"}, {1, "Back"}});
}

#endif
