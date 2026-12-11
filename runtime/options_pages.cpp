// The game's Options screen, extended: the settings that used to be in the
// launcher are more pages of it, after the game's own five, laid out and
// driven the way the game's pages are.
//
// GTOS Options (screen 0x8004E82C) is a row of pages: menu 0x8004E81C {+0 5
// pages, +1 the page chosen, +2 the slide width, +8 the page table (12 bytes
// each, 0x40 = skipped), +12 0x20 while a page is being edited, +13 the page
// before, +14 a flip under way (1 Left, 2 Right), +15 its step 0..11}, labels
// Configuration 1, 2, 3, Analog Setting 1P, 2P. Only Configuration 1 and 2
// are kept (the others get the skip flag). Left / Right flip pages
// (wrapping), Cross edits the page, Triangle leaves. Ours sit between the
// last page and the first: Right on Configuration 2 or Left on Configuration
// 1 brings one up, and while it is up the game sees an idle pad (it stays on
// its page underneath); leaving to the other side of the ring puts the
// game's menu mid-flip to that page. Like the game's pages, Cross edits a
// page (Up / Down rows, Left / Right values) and Triangle / Circle goes back,
// with the game's sounds.
//
// Drawing: the game's pages are laid out from what they print (front_end.cpp
// text_panel, native 320 x 240); ours are written in the same native layout
// (title y 49, section heads x 19 cap 10, rows x 30 cap 13 every 16 px,
// values x 200 cap 10, 16-segment bars) and go through the same layout. A
// flip slides both pages as the game's do, cut at the screen's edges.
//
// Settings take effect at once (resolution at the next start) and are written
// to gtrecomp.ini as they change. Game Settings also has Original Game (every
// enhancement off, from the next start: Restart Now relaunches) and Quit
// Game.
#include "rt.h"
#include "front_end.h"
#include "jukebox.h"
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
void options_pages_game_strings(FeCanvas&, std::vector<FeString>&, std::vector<FeBox>&) {}
void options_pages_rebuild() {}
bool options_pages_take_launcher_request() { return false; }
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
void host_request_quit();
bool host_restart_game();
void fe_play_se(int id);   // custom_race.cpp: one of the game's menu sounds (0x8001409c)
extern bool g_pause_restart;

namespace {

constexpr uint32_t OS_CTX_PTR = 0x80078638, SCR_OPTIONS = 0x8004E82C;
constexpr uint32_t OPT_MENU = 0x8004E81C;
constexpr int GAME_PAGES = 5;
// Of the game's pages only Configuration 1 and 2 are kept: Configuration 3
// and Analog Setting 1P / 2P carry the 0x40 flag the page menu (0x80023DA4)
// skips, so Left / Right pass over them. Original Game keeps all five.
int last_game_page() { return g_cfg.original_game ? GAME_PAGES - 1 : 1; }
#define LAST_GAME_PAGE last_game_page()
// The sounds the game's Options screen makes (0x8001409c ids): page flip 1
// (0x80023DA4), cursor 0, a value changed / a page entered / confirmed 5,
// a page left with Triangle 3, a refused press 6.
enum : int { SE_CURSOR = 0, SE_PAGE = 1, SE_CANCEL = 3, SE_OK = 5, SE_BUZZ = 6 };
// The page menu's label slide (0x8002417C): over 12 of its frames the old
// label moves the menu's width (+2, 240) out and the new one comes in after
// it, fading across (brightness = alpha / 2).
constexpr int SLIDE_FRAMES = 12;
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
constexpr int BIND_X[3] = {118, 186, 254};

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
//
// Driving and the menus each have their own bindings (input.cpp
// input_pad_report): the driving actions (g_*, and the analogue steer / gas /
// brake) are used only while the player drives, the menu ones (d_*, the
// PlayStation's buttons) everywhere else, so a button may be in both sets.
// Within one set a source is on one action: taking it moves it, and the
// action it left takes the one it had (a swap), so no action is left with
// nothing. In a race the driving buttons make the game's default controller
// configuration (0x800CB7B2, read by the decoder 0x80028C10): R2 / L2 shift
// up / down, Circle the hand brake, Triangle reverse, R1 the view, L1 a look
// back; 0x80020BDC turns those bits into the car's controls. L3 / R3 do
// nothing in the game and are kept off the page (still reset).
enum ActKind { ACT_BUTTON, ACT_STEER, ACT_GAS, ACT_BRAKE };
enum ActSet { SET_DRIVE, SET_MENU };
struct Act { const char* key; const char* label; ActKind kind; ActSet set; bool shown = true; };
const Act kActs[] = {
    {"steer", "Steering", ACT_STEER, SET_DRIVE},
    {"gas", "Gas", ACT_GAS, SET_DRIVE},
    {"brake", "Brake", ACT_BRAKE, SET_DRIVE},
    {"g_shift_up", "Shift Up", ACT_BUTTON, SET_DRIVE},
    {"g_shift_down", "Shift Down", ACT_BUTTON, SET_DRIVE},
    {"g_ebrake", "E-Brake", ACT_BUTTON, SET_DRIVE},
    {"g_reverse", "Reverse", ACT_BUTTON, SET_DRIVE},
    {"g_view", "Change View", ACT_BUTTON, SET_DRIVE},
    {"g_look_back", "Look Back", ACT_BUTTON, SET_DRIVE},
    {"g_pause", "Pause", ACT_BUTTON, SET_DRIVE},
    {"g_steer_left", "Steer Left", ACT_BUTTON, SET_DRIVE},
    {"g_steer_right", "Steer Right", ACT_BUTTON, SET_DRIVE},
    {"d_cross", "Cross / Confirm", ACT_BUTTON, SET_MENU},
    {"d_triangle", "Triangle / Back", ACT_BUTTON, SET_MENU},
    {"d_circle", "Circle", ACT_BUTTON, SET_MENU},
    {"d_square", "Square", ACT_BUTTON, SET_MENU},
    {"d_up", "Up", ACT_BUTTON, SET_MENU},
    {"d_down", "Down", ACT_BUTTON, SET_MENU},
    {"d_left", "Left", ACT_BUTTON, SET_MENU},
    {"d_right", "Right", ACT_BUTTON, SET_MENU},
    {"d_start", "Start", ACT_BUTTON, SET_MENU},
    {"d_select", "Select", ACT_BUTTON, SET_MENU},
    {"d_l1", "L1", ACT_BUTTON, SET_MENU},
    {"d_r1", "R1", ACT_BUTTON, SET_MENU},
    {"d_l2", "L2", ACT_BUTTON, SET_MENU},
    {"d_r2", "R2", ACT_BUTTON, SET_MENU},
    {"d_l3", "L3", ACT_BUTTON, SET_MENU, false},
    {"d_r3", "R3", ACT_BUTTON, SET_MENU, false},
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
        // a key with no name of ours: Windows' name for it on this layout
        // (the UI font is ASCII, so else its code)
        if (k == "OEM8" || k == "OEM102" || (k.size() > 2 && k.compare(0, 2, "VK") == 0 && isdigit((unsigned char)k[2]))) {
            int vk = k == "OEM8" ? VK_OEM_8 : k == "OEM102" ? VK_OEM_102 : atoi(k.c_str() + 2);
            char nm[64] = {};
            LONG sc = (LONG)MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
            bool ok = sc && GetKeyNameTextA(sc << 16, nm, sizeof nm) > 0;
            for (char* q = nm; ok && *q; q++) ok = (unsigned char)*q >= 32 && (unsigned char)*q < 127;
            if (ok) {
                std::string n = nm;
                for (size_t i = 1; i < n.size(); i++) n[i] = (char)tolower((unsigned char)n[i]);
                return n.size() == 1 ? "Key " + n : n;
            }
            return "Key " + std::to_string(vk);
        }
        if (k.rfind("NUM", 0) == 0 && k.size() > 3) {
            std::string n = k.substr(3);
            for (size_t i = 1; i < n.size(); i++) n[i] = (char)tolower((unsigned char)n[i]);
            return "Num " + n;
        }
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

bool bind_cell_used(int, int) { return true; }

// Steering's Keyboard cell stands for the Steer Left / Steer Right keys (keys
// have no axis): it shows both and sets both, left then right.
int act_index(const char* key) {
    for (int i = 0; i < NACT; i++)
        if (!strcmp(kActs[i].key, key)) return i;
    return -1;
}
bool steer_keys_cell(int act, int col) { return col == 1 && kActs[act].kind == ACT_STEER; }

std::string bind_text(int act, int col) {
    if (steer_keys_cell(act, col)) {
        std::string l = bind_text(act_index("g_steer_left"), 1), r = bind_text(act_index("g_steer_right"), 1);
        if (l.empty() && r.empty()) return "";
        return (l.empty() ? "-" : l) + "/" + (r.empty() ? "-" : r);
    }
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
    if (steer_keys_cell(act, col)) {
        clear_bind(act_index("g_steer_left"), 1);
        clear_bind(act_index("g_steer_right"), 1);
        return;
    }
    if (col == 2 && kActs[act].kind != ACT_BUTTON) { put("wheel", kAxisKey[kActs[act].kind] + 6, "none"); return; }
    auto alts = split_alts(bind_spec(act));
    alts.erase(std::remove_if(alts.begin(), alts.end(), [&](const std::string& a) { return alt_column(a) == col; }), alts.end());
    set_spec(act, join_alts(alts));
}

// A new source for one cell. It leaves any other action of the same set
// (driving or menus) that had it; a button action it left takes this
// action's old source(s) in that column (a swap). Returns what happened to
// the other action ("" nothing).
std::string set_bind(int act, int col, const std::string& src) {
    std::string moved;
    if (col == 2 && kActs[act].kind != ACT_BUTTON) {
        put("wheel", kAxisKey[kActs[act].kind] + 6, src.substr(6));
        if (kActs[act].kind != ACT_STEER)   // the pedal's rest end is found again
            config_set_mem(kActs[act].kind == ACT_GAS ? "wheel.gas_pedal" : "wheel.brake_pedal", "");
        return moved;
    }
    auto alts = split_alts(bind_spec(act));
    std::vector<std::string> old;
    for (auto& a : alts)
        if (alt_column(a) == col && a != src) old.push_back(a);
    alts.erase(std::remove_if(alts.begin(), alts.end(), [&](const std::string& a) { return alt_column(a) == col; }), alts.end());
    alts.push_back(src);
    set_spec(act, join_alts(alts));
    for (int i = 0; i < NACT; i++) {
        if (i == act || kActs[i].set != kActs[act].set || kActs[i].kind == ACT_STEER) continue;
        auto o = split_alts(bind_spec(i));
        auto it = std::find(o.begin(), o.end(), src);
        if (it == o.end()) continue;
        o.erase(it);
        bool swap = kActs[i].kind == ACT_BUTTON && kActs[act].kind == ACT_BUTTON && !old.empty();
        if (swap)
            for (auto& a : old)
                if (std::find(o.begin(), o.end(), a) == o.end()) o.push_back(a);
        set_spec(i, join_alts(o));
        std::string l = kActs[i].label;
        if (swap) {
            std::string give;
            for (auto& a : old) give += (give.empty() ? "" : ", ") + source_label(a);
            moved = l + " is now " + give;
        } else {
            moved = "no longer on " + l;
        }
    }
    return moved;
}

void reset_binds(ActSet set) {
    for (int i = 0; i < NACT; i++)
        if (kActs[i].set == set) set_spec(i, config_default(std::string("input.") + kActs[i].key));
    if (set != SET_DRIVE) return;
    for (int k = 1; k < 4; k++) put("wheel", kAxisKey[k] + 6, config_default(kAxisKey[k]));
    for (int n = 0; n < 64; n++)   // older files' wheel button table
        if (!config_str(("wheel.button_" + std::to_string(n)).c_str(), "").empty())
            put("wheel", ("button_" + std::to_string(n)).c_str(), "");
}

// ---- capture: the next new input becomes a cell's binding -----------------
constexpr DWORD CAPTURE_MS = 6000;
struct Capture {
    int act = -1, col = 0;
    int then = -1;   // Steering's keys: the action captured next (Steer Right)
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
// A capture ended: the buttons still held then (the one just captured) are
// not presses on the page until let go. A captured A is also Cross and X
// Square in the menus: they started the capture again / cleared the cell.
bool g_swallow_pending = false;
uint64_t g_note_until = 0;

void start_capture(int act, int col) {
    int then = -1;
    if (steer_keys_cell(act, col)) act = act_index("g_steer_left"), then = act_index("g_steer_right");
    cap = Capture{};
    cap.act = act;
    cap.then = then;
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
        g_swallow_pending = true;
        fe_play_se(SE_CANCEL);
        return;
    }
    std::string got = cap.col == 0 ? capture_pad() : cap.col == 1 ? capture_key() : capture_wheel();
    if (got.empty()) return;
    int act = cap.act;
    std::string moved = set_bind(act, cap.col, got);
    if (cap.then >= 0) {   // Steer Left set: now Steer Right (the key held now is not taken again)
        start_capture(cap.then, cap.col);
        fe_play_se(SE_OK);
        return;
    }
    cap.act = -1;
    g_swallow_pending = true;
    g_note = std::string(kActs[act].label) + ": " + source_label(got);
    if (!moved.empty()) g_note += "  (" + moved + ")";
    g_note_until = vblank() + 240;
    fe_play_se(SE_OK);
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
    int value_x = 200;                             // where the value is printed (native x)
    std::function<void()> preview;                 // CHOICE: Cross plays this (the Jukebox's songs)
    std::function<bool()> playing;                 //   and it is playing
    bool selectable() const { return kind == CHOICE || kind == METER || kind == ACTION || kind == BIND; }
    bool on() const { return !enabled || enabled(); }
};
struct Page {
    std::string title, blurb;
    std::vector<Row> rows;
    int pinned = 0;
    std::function<std::string()> blurb_fn;   // a blurb worked out when shown
};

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

// An enhancement's row: dimmed (and passed over) in Original Game, which
// runs with the game's own value; the choice is kept for when it ends.
Row enh(Row r) {
    auto was = r.enabled;
    r.enabled = [was] { return !g_cfg.original_game && (!was || was()); };
    return r;
}
// The mode as saved (from the next start) and as running: 0 Enhanced,
// 1 Preservation, 2 Preservation+ (game.original_game)
int mode_saved() {
    std::string v = config_str("game.original_game", "0");
    return v == "0" ? 0 : v == "2" ? 2 : 1;
}
int mode_running() { return g_cfg.original_game ? (g_cfg.preservation_plus ? 2 : 1) : 0; }
const char* mode_name(int m) { return m == 0 ? "Enhanced" : m == 2 ? "Preservation+" : "Preservation Mode"; }

struct Res { const char* name; int w, h; };
const Res kRes[] = {{"Native", 320, 240}, {"2x", 640, 480}, {"720p", 1280, 720},
                    {"1080p", 1920, 1080}, {"1440p", 2560, 1440}, {"4K", 3840, 2160}};
const int kLocks[] = {0, 180, 270, 360, 450, 540, 720};

// Preservation Mode draws at the PS1's own 320x240 (input.cpp config_original_game)
const char* const kPresRes = "Preservation runs at the original 320x240: it will look soft and blocky on a high resolution display.";

std::vector<Page> g_pages;
bool g_launcher_request = false;   // Music Discs: open the launcher (host_win32.cpp, between frames)
bool g_exit_armed = false;   // Quit Game pressed once: the next Cross quits

void build_pages() {
    g_pages.clear();
    {   // ---- the game
        Page p{"Game Settings", "Arcade Mode, the opponents and your car."};
        p.blurb_fn = [] {
            if (mode_saved() != mode_running() && mode_saved() == 1)
                return std::string("Preservation (320x240: soft and blocky on high resolution displays) starts after Restart Now.");
            if (mode_saved() != mode_running() && mode_saved() != 0)
                return std::string(mode_name(mode_saved())) + " starts after Restart Now. Hold Select / Back there to return.";
            if (mode_saved() != mode_running())
                return std::string(mode_name(mode_saved())) + " starts when the game restarts: choose Restart Now.";
            return std::string("Arcade Mode, the opponents and your car.");
        };
        p.rows.push_back(head("Game Mode", C_HEAD_Y));
        // the row's order (Enhanced, Preservation+, Preservation) -> ini value 0, 2, 1
        p.rows.push_back(choice("Mode",
                                "Preservation+: HD 16:9 races. Preservation: as on PS1. In both, hold Select / Back to return.",
                                {"Enhanced", "Preservation+", "Preservation"},
                                [] { int m = mode_saved(); return m == 2 ? 1 : m == 1 ? 2 : 0; },
                                [](int v) {
                                    put("game", "original_game", v == 1 ? "2" : v == 2 ? "1" : "0");
                                    if (v == 2) { g_note = kPresRes; g_note_until = vblank() + 420; }
                                }));
        Row rs{ACTION, "Restart Now", "Start the game again, so the mode change takes effect. Progress since the last save is lost."};
        rs.value = [] { return mode_saved() != mode_running() ? std::string("To apply") : std::string(); };
        rs.act = [](int d) {
            if (d == 0 && !host_restart_game()) { g_note = "The game could not be started again."; g_note_until = vblank() + 240; }
        };
        rs.enabled = [] { return mode_saved() != mode_running(); };
        p.rows.push_back(rs);
        p.rows.push_back(head("Arcade Mode", C_HEAD_Y));
        p.rows.push_back(enh(choice("Cars & Courses", "All Open: every course and maker in Arcade Mode. Your save is not changed.",
                                {"As Earned", "All Open"}, [] { return g_cfg.unlock_all_tracks ? 1 : 0; }, [](int v) {
                                    g_cfg.unlock_all_tracks = v != 0;
                                    put("game", "unlock_all", b01(v));
                                })));
        p.rows.push_back(enh(flag("Extra Courses", "Special Stage Route 11, Autumn Ring Mini and Sunset Coast Road in Arcade Mode.",
                              "Off", "On", &g_cfg.arcade_extra, "game", "arcade_extra_courses")));
        p.rows.push_back(head("Racing", C_HEAD_R));
        p.rows.push_back(enh(flag("Opponents", "Smarter: varied lines, safer braking, and they race you for position.",
                              "Original", "Smarter", &g_cfg.smart_ai, "game", "smart_ai")));
        p.rows.push_back(enh(flag("Braking", "Stable: no snap when braking or lifting off with the wheel turned.",
                              "Original", "Stable", &g_cfg.stable_braking, "game", "stable_braking")));
        p.rows.push_back(enh(choice("Restart", "Restart in the pause menu of races, time trials and licence tests.",
                                {"Off", "On"}, [] { return g_pause_restart ? 1 : 0; }, [](int v) {
                                    g_pause_restart = v != 0;
                                    put("game", "restart_option", b01(v));
                                })));
        p.rows.push_back(head("Controller", C_HEAD_B));
        p.rows.push_back(choice("Controller Type", "What the game is told is plugged in. DualShock: analogue steering, gas and brake.",
                                {"DualShock", "Digital"},
                                [] { return config_str("input.controller", "dualshock") == "digital" ? 1 : 0; },
                                [](int v) { put("input", "controller", v ? "digital" : "dualshock"); }));
        p.rows.push_back(choice("Vibration", "Rumble strength, as the game drives the DualShock's motors.",
                                {"Off", "25%", "50%", "75%", "100%"},
                                [] { return std::clamp((g_cfg.vibration + 12) / 25, 0, 4); }, [](int v) {
                                    g_cfg.vibration = v * 25;
                                    put("input", "vibration", std::to_string(g_cfg.vibration));
                                }));
        p.rows.push_back(choice("Button Prompts", "The buttons shown on screen. Auto follows the controller you use.",
                                {"Auto", "Xbox", "PlayStation"}, [] { return std::clamp(g_cfg.prompts, 0, 2); }, [](int v) {
                                    g_cfg.prompts = v;
                                    put("input", "prompts", v == 1 ? "xbox" : v == 2 ? "playstation" : "auto");
                                }));
        p.rows.push_back(head("Game", C_HEAD_Y));
        Row ex{ACTION, "Quit Game", "Close the game and go back to the desktop. Progress since the last save is lost."};
        ex.value = [] { return g_exit_armed ? std::string("Press again to quit") : std::string(); };
        ex.act = [](int d) {
            if (d != 0) return;
            if (g_exit_armed) host_request_quit();
            g_exit_armed = !g_exit_armed;
        };
        p.rows.push_back(ex);
        g_pages.push_back(std::move(p));
    }
    {   // ---- screen
        Page p{"Display", "The picture's size and shape, the race HUD and the units."};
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
        p.rows.push_back(choice("Display Mode", "Borderless: the picture fills the monitor the window is on. F11 also switches.",
                                {"Window", "Borderless"}, [] { return host_is_fullscreen() ? 1 : 0; },
                                [](int v) { host_set_fullscreen(v != 0); }));
        p.rows.push_back(enh(choice("Widescreen", "16:9 in races and replays. The menus stay 4:3.", {"Off", "On"},
                                [] { return g_cfg.widescreen ? 1 : 0; }, [](int v) {
                                    g_cfg.widescreen = v != 0;
                                    pgxp_set_ws_scale(g_cfg.widescreen ? 0.75 : 1.0);
                                    put("video", "widescreen", b01(v));
                                    render_settings_changed();
                                })));
        p.rows.push_back(head("Race HUD", C_HEAD_R));
        p.rows.push_back(enh(choice("HUD Style", "HD: the race HUD redrawn at full resolution.", {"Original", "HD"},
                                [] { return std::clamp(config_int("video.hud_style", 1), 0, 1); }, [](int v) {
                                    put("video", "hud_style", std::to_string(v));
                                    render_settings_changed();
                                })));
        Row pos = choice("HUD Position", "Where the race HUD sits on a widescreen picture.",
                         {"Stretched", "4:3 Centre", "Screen Edges"},
                         [] { return std::clamp(config_int("video.hud", 2), 0, 2); }, [](int v) {
                             put("video", "hud", std::to_string(v));
                             render_settings_changed();
                         });
        pos.enabled = [] { return g_cfg.widescreen; };
        p.rows.push_back(enh(pos));
        p.rows.push_back(head("Units", C_HEAD_B));
        p.rows.push_back(enh(choice("Units", "Metric: speed in km/h, weight in kg, sizes in cm (torque in kgm, engines in cc).",
                                {"Imperial", "Metric"}, [] { return g_cfg.metric_units ? 1 : 0; }, [](int v) {
                                    g_cfg.metric_units = v != 0;
                                    put("game", "units", v ? "metric" : "imperial");
                                })));
        g_pages.push_back(std::move(p));
    }
    {   // ---- picture
        Page p{"Picture Quality", "How the 3D scenery and cars are drawn."};
        p.rows.push_back(head("Scenery", C_HEAD_Y));
        p.rows.push_back(enh(flag("Draw Distance", "Whole Track: every part of the course is drawn, no pop-in.",
                              "Original", "Whole Track", &g_cfg.full_track, "video", "full_track")));
        p.rows.push_back(enh(flag("Geometry", "Corrected: no wobbling polygons, perspective-correct textures.",
                              "Original", "Corrected", &g_cfg.pgxp, "video", "pgxp")));
        p.rows.push_back(enh(flag("Textures", "Smooth: bilinear filtering of the 3D scenery.", "Sharp", "Smooth",
                              &g_cfg.texture_filter, "video", "texture_filter")));
        p.rows.push_back(head("Cars", C_HEAD_R));
        p.rows.push_back(enh(flag("Car Detail", "Full: opponents keep their near model at any distance.",
                              "Original", "Full", &g_cfg.full_detail_cars, "video", "full_detail_cars")));
        p.rows.push_back(enh(choice("Menu Anti-Aliasing", "Supersampled car models on the menu screens.", {"Off", "On"},
                                [] { return config_int("video.menu_ssaa", 2) ? 1 : 0; }, [](int v) {
                                    int cur = config_int("video.menu_ssaa", 2);
                                    put("video", "menu_ssaa", std::to_string(v ? (cur > 0 ? cur : 2) : 0));
                                    render_settings_changed();
                                })));
        g_pages.push_back(std::move(p));
    }
    // ---- button mapping: driving and the menus apart
    for (ActSet set : {SET_DRIVE, SET_MENU}) {
        Page p = set == SET_DRIVE
                     ? Page{"Driving Controls", "Used while you drive. The menus keep their own buttons."}
                     : Page{"Menu Controls", "Menus, the pause menu and replays. Driving has its own buttons."};
        p.pinned = 1;
        p.rows.push_back(Row{COLS, "", ""});
        for (int i = 0; i < NACT; i++) {
            if (!kActs[i].shown || kActs[i].set != set) continue;
            Row r{BIND, kActs[i].label, ""};
            r.bind = i;
            p.rows.push_back(r);
        }
        Row reset{ACTION, "Reset to Defaults",
                  set == SET_DRIVE ? "Every driving action back to its default buttons, keys and wheel inputs."
                                   : "Every menu button back to its default buttons, keys and wheel inputs."};
        reset.value = [] { return std::string(); };
        reset.act = [set](int d) {
            if (d == 0) {
                reset_binds(set);
                g_note = set == SET_DRIVE ? "Every driving binding is back to its default."
                                          : "Every menu binding is back to its default.";
                g_note_until = vblank() + 240;
            }
        };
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
    {   // ---- the jukebox: which discs' race music plays
        Page p{"Jukebox", "The music in races and licence tests."};
        p.blurb_fn = [] {
            std::string m = config_str("jukebox.mode", "original");
            if (m == "playlist" && config_str("jukebox.playlist", "").empty())
                return std::string("My Playlist is empty: the game's own music plays. Turn songs on below.");
            if (!jukebox_region_installed(MR_EUROPE) && !jukebox_region_installed(MR_JAPAN))
                return std::string("Add the European or Japanese disc on the Music Discs page for their music.");
            return std::string("The music in races and licence tests.");
        };
        // the choices: the regions installed, all of them together, the playlist
        std::vector<std::string> keys{"original", "us"}, names{"Original", "USA"};
        for (int r : {MR_EUROPE, MR_JAPAN})
            if (jukebox_region_installed(r)) keys.push_back(music_region_key(r)), names.push_back(music_region_name(r));
        if (keys.size() > 2) keys.push_back("all"), names.push_back("All Regions");
        keys.push_back("playlist"), names.push_back("My Playlist");
        auto mode_on = [] { return config_str("jukebox.mode", "original") != "original"; };
        p.rows.push_back(head("Race Music", C_HEAD_Y));
        p.rows.push_back(choice("Music", "Original: the game's own choice. A region: its songs. All Regions: every disc's songs.",
                                names,
                                [keys] {
                                    std::string m = config_str("jukebox.mode", "original");
                                    for (size_t i = 0; i < keys.size(); i++)
                                        if (keys[i] == m) return (int)i;
                                    return 0;
                                },
                                [keys](int v) { put("jukebox", "mode", keys[(size_t)v]); }));
        Row ord = choice("Play Order", "Shuffle: a new order each race. In Order: down the list, each race starting one further.",
                         {"Shuffle", "In Order"}, [] { return config_str("jukebox.order", "shuffle") == "inorder" ? 1 : 0; },
                         [](int v) { put("jukebox", "order", v ? "inorder" : "shuffle"); });
        ord.enabled = mode_on;
        p.rows.push_back(ord);
        p.rows.push_back(head("My Playlist", C_HEAD_R));
        auto in_list = [](const std::string& id) {
            std::string l = "," + config_str("jukebox.playlist", "") + ",";
            return l.find("," + id + ",") != std::string::npos;
        };
        for (const JukeboxSong& sg : jukebox_songs()) {
            std::string id = sg.id;
            Row sr = choice(sg.name.c_str(), "Cross: listen. Left / Right: On puts it in My Playlist.", {"Off", "On"},
                            [in_list, id] { return in_list(id) ? 1 : 0; },
                            [in_list, id](int v) {
                                std::string l;   // kept in the list's order
                                for (const JukeboxSong& o : jukebox_songs())
                                    if (o.id == id ? v != 0 : in_list(o.id)) l += (l.empty() ? "" : ",") + o.id;
                                put("jukebox", "playlist", l);
                            });
            sr.preview = [id] { jukebox_preview(id); };
            sr.playing = [id] { return jukebox_previewing() == id; };
            p.rows.push_back(sr);
        }
        Row all{ACTION, "Add Every Song", "Every song of every installed disc into My Playlist."};
        all.value = [] { return std::string(); };
        all.act = [](int d) {
            if (d) return;
            std::string l;
            for (const JukeboxSong& o : jukebox_songs()) l += (l.empty() ? "" : ",") + o.id;
            put("jukebox", "playlist", l);
        };
        p.rows.push_back(all);
        Row clr{ACTION, "Clear Playlist", "Take every song out of My Playlist."};
        clr.value = [] { return std::string(); };
        clr.act = [](int d) { if (!d) put("jukebox", "playlist", ""); };
        p.rows.push_back(clr);
        g_pages.push_back(std::move(p));
    }
    {   // ---- the extra music discs
        Page p{"Music Discs", "Add the European and Japanese discs for their race music."};
        p.rows.push_back(head("Music Discs", C_HEAD_Y));
        for (int r : {MR_USA, MR_EUROPE, MR_JAPAN}) {
            Row d{INFO, music_region_name(r), ""};
            d.value = [r] {
                std::string st = jukebox_disc_status(r);
                if (!jukebox_region_installed(r)) return st;
                int n = 0;
                for (const JukeboxSong& s : jukebox_songs()) n += s.region == r;
                return (r == MR_USA ? std::string("Game Disc") : st) + ", " + std::to_string(n) + " Songs";
            };
            p.rows.push_back(d);
        }
        Row open{ACTION, "Add or Remove Discs", "Opens the launcher to choose the European or Japanese disc image."};
        open.value = [] { return std::string("Open Launcher"); };
        open.act = [](int d) { if (!d) g_launcher_request = true; };
        p.rows.push_back(open);
        g_pages.push_back(std::move(p));
    }
}

// ---- state ---------------------------------------------------------------
int g_page = -1;          // ours up (index), -1 a game page
bool g_edit = false;      // editing (rows) rather than choosing a page
int g_row = 0, g_col = 0, g_top = 0;
// A page flip slides the pages as the game's do: the page going out (one of
// ours, or the game's as it last printed it: old_page -1), which way (1:
// Right was pressed, the old page leaves to the left), when it started.
struct Slide { int old_page = -1, old_top = 0, dir = 0; uint64_t start = 0; bool on = false; } g_slide;
std::vector<FeString> g_game_strs;   // the game page as last printed (below the screen title)
std::vector<FeBox> g_game_boxes;
// leaving to a game page: the game slides it in, ours goes out beside it
struct Leave { int page = -1, top = 0, dir = 0; uint64_t until = 0; bool seen = false; } g_leave;
// a press the runtime makes for the game (Triangle: leave Options)
struct Inject { uint16_t btn = 0; uint64_t until = 0; } g_inj;
uint16_t g_prev = 0;
uint64_t g_last_vb = ~0ull;
int g_repeat[4];

// The game's frame count on this screen, for the slide's pace (GTOS's menus
// run every vblank).
uint64_t game_frame() { return vblank(); }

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
    g_slide.old_page = g_page;
    g_slide.old_top = g_top;
    g_slide.dir = dir;
    g_slide.start = game_frame();
    g_slide.on = true;
    g_page = i;
    g_edit = false;
    g_exit_armed = false;
    g_row = first_row(g_pages[(size_t)i]);
    g_col = 0;
    g_top = 0;
    fe_play_se(SE_PAGE);
}
// Leave our pages to the game's page on that side (dir -1: its last, 1: its
// first): the game's page menu is put mid-flip to it from page 7, which its
// Options draw (0x8001D8F0) leaves empty, so the game slides its page in and
// ours is drawn going out beside it (options_pages_game_strings).
constexpr int NO_PAGE = 7;
void leave(int dir) {
    int want = dir < 0 ? LAST_GAME_PAGE : 0;
    mem_w8(OPT_MENU + 13, NO_PAGE);
    mem_w8(OPT_MENU + 1, (uint32_t)want);
    mem_w8(OPT_MENU + 14, dir < 0 ? 1u : 2u);
    mem_w8(OPT_MENU + 15, 0);
    g_leave.page = g_page;
    g_leave.top = g_top;
    g_leave.dir = dir;
    g_leave.until = vblank() + 4 * SLIDE_FRAMES + 30;
    g_leave.seen = false;
    g_page = -1;
    g_slide.on = false;
    fe_play_se(SE_PAGE);
}

void step_row(int d) {
    const Page& p = g_pages[(size_t)g_page];
    int n = (int)p.rows.size();
    for (int k = 1; k < n; k++) {
        int i = (g_row + d * k + n * 4) % n;
        if (p.rows[(size_t)i].selectable() && p.rows[(size_t)i].on()) { g_row = i; break; }
    }
    keep_visible();
    fe_play_se(SE_CURSOR);
}

void change(Row& r, int d) {
    if (!r.on()) { fe_play_se(SE_BUZZ); return; }
    if (r.kind == CHOICE) {
        int n = (int)r.opts.size(), v = std::clamp(r.get(), 0, n - 1);
        int nv = std::clamp(v + d, 0, n - 1);
        if (nv == v) { fe_play_se(SE_BUZZ); return; }   // the game buzzes at a value's end (0x80025258)
        r.set(nv);
        fe_play_se(SE_OK);
    } else if (r.kind == METER) {
        int v = r.get(), nv = std::clamp(v + d * 5, 0, r.vmax);
        if (nv == v) { fe_play_se(SE_BUZZ); return; }
        r.set(nv);
        fe_play_se(SE_OK);
    } else if (r.kind == ACTION && r.act) {
        r.act(d);
    }
}

// One vblank of the pad while the Options screen is up (pressed bits).
void navigate(uint16_t held) {
    static uint16_t swallow = 0;
    if (g_swallow_pending) swallow = held, g_swallow_pending = false;
    swallow &= held;
    held &= (uint16_t)~swallow;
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
        if (!choosing() || g_leave.page >= 0) return;
        int cur = mem_r8(OPT_MENU + 1);
        if (cur == LAST_GAME_PAGE && (edge & B_RIGHT)) show_page(0, 1);
        else if (cur == 0 && (edge & B_LEFT)) { if (g_pages.empty()) build_pages(); show_page((int)g_pages.size() - 1, -1); }
        return;
    }
    Page& p = g_pages[(size_t)g_page];
    bool back = edge & (B_TRI | B_CIRCLE);
    if (!g_edit) {
        if (g_slide.on && game_frame() - g_slide.start < (uint64_t)SLIDE_FRAMES) return;   // as the game: no flip mid-slide
        if (edge & B_LEFT) { if (g_page == 0) leave(-1); else show_page(g_page - 1, -1); }
        else if (edge & B_RIGHT) { if (g_page + 1 == (int)g_pages.size()) leave(1); else show_page(g_page + 1, 1); }
        else if ((edge & B_CROSS) && g_row >= 0) { g_edit = true; fe_play_se(SE_OK); keep_visible(); }
        else if (back) {   // the game leaves Options (and makes its own sound)
            g_inj = Inject{};
            g_inj.btn = B_TRI;
            g_inj.until = vblank() + 8;
        }
        return;
    }
    Row* er = g_row >= 0 ? &p.rows[(size_t)g_row] : nullptr;
    bool exit_press = er && er->kind == ACTION && er->label == "Quit Game" && (edge & B_CROSS);
    if (g_exit_armed && !exit_press && (edge || up || down || left || right)) g_exit_armed = false;
    if (back) { g_edit = false; fe_play_se(SE_CANCEL); return; }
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
            fe_play_se(SE_CURSOR);
        }
        if (!bind_cell_used(r.bind, g_col)) g_col = 0;
        if (edge & B_CROSS) { start_capture(r.bind, g_col); fe_play_se(SE_OK); }
        if (edge & B_SQUARE) { clear_bind(r.bind, g_col); fe_play_se(SE_OK); }
        return;
    }
    if (left) change(r, -1);
    if (right) change(r, 1);
    if (edge & B_CROSS) {
        if (r.kind == ACTION) { if (r.on() && r.act) { r.act(0); fe_play_se(SE_OK); } }
        else if (r.kind == CHOICE && r.preview) { r.preview(); fe_play_se(SE_OK); }
        else if (r.kind == CHOICE && r.on()) {   // Cross steps through the choices too
            int n = (int)r.opts.size();
            r.set((std::clamp(r.get(), 0, n - 1) + 1) % n);
            fe_play_se(SE_OK);
        }
    }
}

void reset_state() {
    g_page = -1;
    g_edit = false;
    g_inj = Inject{};
    g_leave = Leave{};
    g_slide.on = false;
    g_exit_armed = false;
    cap.act = -1;
    g_note.clear();
}

// The game's labels at the top of its pages (y 49, cap 15).
bool is_label(const FeString& s) { return s.y0 >= 40 && s.y0 <= 62 && s.cap >= 12; }

// Configuration 3 and the Analog Setting pages are left out of the ring.
void hide_game_pages() {
    if (g_cfg.original_game) return;
    uint32_t tab = mem_r32(OPT_MENU + 8);
    if (!ram_ptr(tab) || mem_r8(OPT_MENU) != GAME_PAGES) return;
    for (int i = LAST_GAME_PAGE + 1; i < GAME_PAGES; i++) mem_w8(tab + 12 * (uint32_t)i, mem_r8(tab + 12 * (uint32_t)i) | 0x40u);
    // a page left over from before (the game keeps the page it was on)
    if (choosing() && mem_r8(OPT_MENU + 14) == 0 && mem_r8(OPT_MENU + 1) > LAST_GAME_PAGE) {
        mem_w8(OPT_MENU + 1, 0);
        mem_w8(OPT_MENU + 13, 0);
    }
}

}  // namespace

bool options_pages_active() { return g_page >= 0 && on_options(); }

bool options_pages_pad(uint8_t& lo, uint8_t& hi) {
    if (g_cfg.headless || g_cfg.original_game) return false;   // Original Game: the game's own Options
    if (!on_options()) {
        if (g_page >= 0 || g_inj.btn || g_leave.page >= 0) reset_state();
        g_prev = 0;
        return false;
    }
    hide_game_pages();
    uint16_t held = (uint16_t)~(lo | hi << 8);
    uint64_t now = vblank();
    if (now != g_last_vb) {
        g_last_vb = now;
        navigate(held);
    }
    if (g_leave.page >= 0) {   // the game's slide to its page, ours going out
        if (mem_r8(OPT_MENU + 14)) g_leave.seen = true;
        else if (g_leave.seen || now > g_leave.until) g_leave = Leave{};
        lo = hi = 0xFF;   // no presses mid-slide, as the game itself
        return true;
    }
    if (g_inj.btn) {   // the runtime's press for the game
        uint16_t press = now < g_inj.until ? g_inj.btn : 0;
        if (now >= g_inj.until + 2) g_inj = Inject{};
        lo = (uint8_t)~press;
        hi = (uint8_t)(~press >> 8);
        return true;
    }
    if (g_page >= 0) { lo = hi = 0xFF; return true; }
    // a game page: the press that brings one of ours up is not the game's
    if (choosing()) {
        int cur = mem_r8(OPT_MENU + 1);
        uint16_t mask = cur == LAST_GAME_PAGE ? B_RIGHT : cur == 0 ? B_LEFT : 0;
        lo |= (uint8_t)mask;
        hi |= (uint8_t)(mask >> 8);
    }
    return false;
}

// The discs changed (the launcher closed): the Jukebox's rows again, the same page and row kept.
void options_pages_rebuild() {
    if (g_pages.empty()) return;
    int page = g_page, row = g_row;
    build_pages();
    if (page < 0) return;
    g_page = std::min(page, (int)g_pages.size() - 1);
    const Page& p = g_pages[(size_t)g_page];
    g_row = row >= 0 && row < (int)p.rows.size() && p.rows[(size_t)row].selectable() ? row : first_row(p);
    g_top = 0;
    if (g_row >= 0) keep_visible();
    g_slide.on = false;
    g_prev = 0xFFFF;   // the buttons that closed the launcher are not presses here
}

bool options_pages_take_launcher_request() {
    bool r = g_launcher_request;
    g_launcher_request = false;
    return r;
}

void options_pages_frame() {
    // Songs are heard on the Jukebox page only: the menu music pauses at the
    // first one and plays on when the page is left.
    bool on_jukebox = g_page >= 0 && on_options() && g_pages[(size_t)g_page].title == "Jukebox";
    if (!jukebox_previewing().empty() && (!on_jukebox || !g_edit)) jukebox_preview_stop();
    if (!jukebox_previewing().empty()) jukebox_hold_game_music(true);
    else if (!on_jukebox) jukebox_hold_game_music(false);
    if (g_page < 0) { if (cap.act >= 0) cap.act = -1; return; }
    poll_capture();
}

namespace {

float nat_w(FeCanvas& c, const std::string& s, int cap) {
    float k = 3.4f * c.u;
    return c.text_w(s, std::max(14 * c.u, cap * k * 0.95f), 1) / k;
}
uint32_t grey(int alpha) { uint32_t g = (uint32_t)(std::clamp(alpha, 0, 255) >> 1); return g | g << 8 | g << 16; }
uint32_t scaled(uint32_t bgr, int alpha) {
    uint32_t o = 0;
    for (int sh = 0; sh < 24; sh += 8) o |= ((bgr >> sh & 255) * (uint32_t)std::clamp(alpha, 0, 255) / 255) << sh;
    return o;
}
// the game's page markers (they do not slide)
bool is_marker(const FeBox& b) { return b.y0 >= 54 && b.y1 <= 68 && b.x1 - b.x0 <= 8 && (b.x0 < 40 || b.x0 > 280); }

// A page moved off native x by off, cut at the screen's edges as the PS1 cuts
// it (letters off the screen are not drawn; text_panel lays out the rest).
void shifted(const std::vector<FeString>& ss, const std::vector<FeBox>& bs, int off, std::vector<FeString>& out_s,
             std::vector<FeBox>& out_b) {
    for (FeString s : ss) {
        s.x0 += off, s.x1 += off;
        if (s.x1 <= 0 || s.x0 >= 320 || s.s.empty()) continue;
        float w = (float)std::max(1, s.x1 - s.x0), per = w / (float)s.s.size();
        if (s.x0 < 0) {
            size_t n = std::min(s.s.size(), (size_t)std::ceil(-s.x0 / per));
            s.s.erase(0, n);
            s.x0 += (int)std::lround(n * per);
        }
        if (s.x1 > 320) {
            size_t n = std::min(s.s.size(), (size_t)std::ceil((s.x1 - 320) / per));
            s.s.erase(s.s.size() - n);
            s.x1 -= (int)std::lround(n * per);
        }
        while (!s.s.empty() && s.s[0] == ' ') { s.s.erase(0, 1); s.x0 += (int)per; }
        if (!s.s.empty()) out_s.push_back(s);
    }
    for (FeBox b : bs) {
        if (b.y1 < 44 || b.x1 - b.x0 > 300) continue;
        b.x0 = std::max(0.0f, b.x0 + off), b.x1 = std::min(320.0f, b.x1 + off);
        if (b.x1 - b.x0 >= 1) out_b.push_back(b);
    }
}

// What the value arrows need (the row being changed).
struct Arrows { bool on = false; float x = 0, w = 0, y = 0; };

// One of our pages as the game would print it: the label in label_bgr, the
// rows from top; live: the selection, value arrows and capture prompt.
void page_content(FeCanvas& c, int idx, int top, bool live, uint32_t label_bgr, std::vector<FeString>& strs,
                  std::vector<FeBox>& boxes, Arrows* arrows) {
    Page& p = g_pages[(size_t)idx];
    auto str = [&](const std::string& s, int x, int y0, int h, int cap, uint32_t bgr, bool centre = false) {
        if (s.empty()) return;
        int w = (int)std::ceil(nat_w(c, s, cap));
        if (centre) x = 160 - w / 2;
        int x1 = centre ? 320 - x : x + w;
        strs.push_back({s, x, y0, x1, y0 + h, cap, bgr});
    };
    str(p.title, 0, 49, 25, 15, label_bgr, true);
    // the rows shown: the pinned ones, then a window of the rest
    std::vector<int> shown;
    for (int i = 0; i < p.pinned; i++) shown.push_back(i);
    for (int i = p.pinned + top; i < (int)p.rows.size() && (int)shown.size() < LINES; i++) shown.push_back(i);
    bool blink = (c.t / 20) % 2 == 0;
    for (int line = 0; line < (int)shown.size(); line++) {
        int ri = shown[(size_t)line];
        Row& r = p.rows[(size_t)ri];
        int y0 = LINE0 + LINE_H * line;
        bool sel = live && g_edit && ri == g_row;
        uint32_t lc = r.on() ? C_TEXT : C_OFF;
        switch (r.kind) {
        case HEAD: str(r.label, 19, y0, 17, 10, r.colour); break;
        case COLS:
            for (int col = 0; col < 3; col++)
                str(kColName[col], BIND_X[col], y0, 17, 10, col == 0 ? C_HEAD_B : col == 1 ? C_HEAD_Y : C_HEAD_R);
            break;
        case BIND: {
            {   // the action names share one size, the largest at which all clear the first column
                int cap = 13;
                for (const Row& o : p.rows)
                    if (o.kind == BIND)
                        while (cap > 9 && nat_w(c, o.label, cap) > BIND_X[0] - 40) cap--;
                str(r.label, 30, y0 + (13 - cap) / 2, 17, cap, C_TEXT);
            }
            for (int col = 0; col < 3; col++) {
                bool used = bind_cell_used(r.bind, col);
                bool here = sel && col == g_col;
                if (here) boxes.push_back({(float)BIND_X[col] - 4, (float)y0 + 1, (float)BIND_X[col] + 64, (float)y0 + 15, C_SEL, true});
                std::string t;
                if (here && cap.act >= 0) t = blink ? "Press..." : "";
                else t = used ? bind_text(r.bind, col) : "";
                if (used && t.empty() && !(here && cap.act >= 0)) t = "-";
                while (t.size() > 3 && nat_w(c, t, 10) > 64) t = t.substr(0, t.size() - 2) + ".";
                str(t, BIND_X[col], y0, 15, 10, used ? C_TEXT : C_OFF);
            }
            break;
        }
        default: {
            if (sel) boxes.push_back({22, (float)y0 + 1, 298, (float)y0 + 16, C_SEL, true});
            str(r.label, 30, y0, 17, 13, lc);
            std::string v;
            if (r.kind == CHOICE) v = r.opts[(size_t)std::clamp(r.get(), 0, (int)r.opts.size() - 1)];
            if (r.playing && r.playing()) {   // the song being heard
                str(blink || !live ? "Playing" : "", 244, y0, 15, 10, C_HEAD_Y);
            }
            else if (r.value) v = r.value();
            if (r.kind == METER) {
                int val = r.get(), lit = (int)std::lround(16.0 * val / std::max(1, r.vmax));
                for (int s = 0; s < 16; s++)
                    boxes.push_back({(float)(200 + 5 * s), (float)y0 + 1, (float)(204 + 5 * s), (float)y0 + 13, s < lit ? C_LIT : C_UNLIT, false});
                v = std::to_string(val) + "%";
                str(v, 284, y0, 15, 10, lc);
                if (sel && arrows) *arrows = {true, 200, 80, y0 + 7.0f};
            } else {
                str(v, r.value_x, y0, 15, 10, lc);
                if (sel && arrows && r.kind == CHOICE && r.on()) *arrows = {true, (float)r.value_x, nat_w(c, v, 10), y0 + 7.5f};
            }
            break;
        }
        }
    }
}

// The slide's offsets and label brightness at step t of SLIDE_FRAMES
// (0x8002417C): the old page moves the menu's width (+2) out, the new one
// follows a width behind it; the labels fade across.
struct SlideAt { int off_old, off_new, a_old, a_new; };
SlideAt slide_at(int t, int dir) {
    int span = std::max<int>(1, (int)(int16_t)mem_r16(OPT_MENU + 2));
    t = std::clamp(t, 0, SLIDE_FRAMES);
    SlideAt s;
    s.off_old = -dir * span * t / SLIDE_FRAMES;
    s.off_new = s.off_old + dir * span;
    s.a_old = 255 * (SLIDE_FRAMES - t) / SLIDE_FRAMES;
    s.a_new = 255 * t / SLIDE_FRAMES;
    return s;
}

}  // namespace

// What a game page printed, before it is laid out. Settled, it is kept (it
// slides out when one of ours comes in); while the game slides to its page
// from ours, ours is added going out beside it.
void options_pages_game_strings(FeCanvas& c, std::vector<FeString>& strs, std::vector<FeBox>& boxes) {
    if (g_leave.page < 0 || g_leave.page >= (int)g_pages.size()) {
        if (mem_r8(OPT_MENU + 14) == 0 && choosing()) {
            g_game_strs.clear();
            g_game_boxes.clear();
            for (const FeString& s : strs)
                if (s.y0 >= 44) g_game_strs.push_back(s);
            for (const FeBox& b : boxes)
                if (!is_marker(b)) g_game_boxes.push_back(b);
        }
        return;
    }
    int t = mem_r8(OPT_MENU + 14) ? (int)(int8_t)mem_r8(OPT_MENU + 15) : (g_leave.seen ? SLIDE_FRAMES : 0);
    if (t >= SLIDE_FRAMES) return;
    SlideAt a = slide_at(t, g_leave.dir);
    std::vector<FeString> ps;
    std::vector<FeBox> pb;
    page_content(c, g_leave.page, g_leave.top, false, grey(a.a_old), ps, pb, nullptr);
    shifted(ps, pb, a.off_old, strs, boxes);
}

void options_pages_draw(FeCanvas& c) {
    using namespace fe;
    if (g_page < 0 || g_page >= (int)g_pages.size()) return;
    Page& p = g_pages[(size_t)g_page];
    std::vector<FeString> strs;
    std::vector<FeBox> boxes;
    float k = 3.4f * c.u;
    {
        const char* t = "Options";
        int w = (int)std::ceil(nat_w(c, t, 20));
        strs.push_back({t, 121, 18, 121 + w, 18 + 25, 20, C_TEXT});
    }
    (void)k;
    int t = g_slide.on ? (int)std::min<uint64_t>(game_frame() - g_slide.start, SLIDE_FRAMES) : SLIDE_FRAMES;
    if (t >= SLIDE_FRAMES) g_slide.on = false;
    Arrows arr;
    if (!g_slide.on) {
        page_content(c, g_page, g_top, true, g_edit ? C_DIMMED : C_TEXT, strs, boxes, &arr);
        if (!g_edit && c.t % 33 < 25) {   // the page markers, blinking as the game's
            boxes.push_back({28, 55, 34, 67, C_MARK, false});
            boxes.push_back({286, 55, 292, 67, C_MARK, false});
        }
    } else {   // mid-flip, as the game's pages: both slide, no markers
        SlideAt a = slide_at(t, g_slide.dir);
        std::vector<FeString> os;
        std::vector<FeBox> ob;
        if (g_slide.old_page >= 0 && g_slide.old_page < (int)g_pages.size()) {
            page_content(c, g_slide.old_page, g_slide.old_top, false, grey(a.a_old), os, ob, nullptr);
        } else {
            os = g_game_strs;
            ob = g_game_boxes;
            for (FeString& s : os)
                if (is_label(s)) s.bgr = scaled(s.bgr, a.a_old);
        }
        shifted(os, ob, a.off_old, strs, boxes);
        std::vector<FeString> ns;
        std::vector<FeBox> nb;
        page_content(c, g_page, g_top, false, grey(a.a_new), ns, nb, nullptr);
        shifted(ns, nb, a.off_new, strs, boxes);
    }
    FeTextPanel m = fe_text_panel(c, strs, boxes, "GRAN TURISMO", "fe_menu", "OPTIONS");
    float u = c.u;
    c.layer();
    // the value being changed between arrows
    if (arr.on) c.arrows(m.X(arr.x + arr.w * 0.5f), m.Y(arr.y), (arr.w * 0.5f) * m.k + 16 * u, 9 * u, true);
    // more rows above / below
    int window = LINES - p.pinned, rest = (int)p.rows.size() - p.pinned;
    if (rest > window && !g_slide.on) {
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
        if (g_exit_armed && r.label == "Quit Game") help = "Press Cross again to quit to the desktop. Any other button: stay.";
    } else {
        help = p.blurb_fn ? p.blurb_fn() : p.blurb;
    }
    float hy = std::max(m.y1 + 36 * u, 0.0f);
    hy = std::min(hy, c.H - 122 * u);
    c.text(help, m.cx, hy, 24 * u, SOFT, SOFT, 0, 1, 0, 2 * u);
    if (cap.act >= 0) c.footer({});
    else if (!g_edit) c.footer({{2, "Page"}, {0, "Select"}, {1, "Back"}});
    else if (g_row >= 0 && p.rows[(size_t)g_row].kind == BIND) c.footer({{3, "Choose"}, {0, "Set"}, {5, "Clear"}, {1, "Back"}});
    else if (g_row >= 0 && p.rows[(size_t)g_row].kind == ACTION)
        c.footer(p.rows[(size_t)g_row].act ? std::vector<std::pair<int, std::string>>{{3, "Choose"}, {0, "Select"}, {1, "Back"}}
                                           : std::vector<std::pair<int, std::string>>{{3, "Choose"}, {1, "Back"}});
    else if (g_row >= 0 && p.rows[(size_t)g_row].preview)
        c.footer({{3, "Choose"}, {2, "Playlist"}, {0, p.rows[(size_t)g_row].playing() ? "Stop" : "Listen"}, {1, "Back"}});
    else c.footer({{3, "Choose"}, {2, "Change"}, {1, "Back"}});
}

#endif

// 0x8001CCA0: the Options screen's input, every frame it is up. The game's
// menu calls that play a queued sound (custom_race.cpp) don't run while one of
// our pages is shown, so our pages' sounds are played from here, on the frame
// of the press, as the game plays its own from this function.
void play_queued_se(CPU* c);
extern "C" void hook_options_input(CPU* c, RecompFunc orig) {
    play_queued_se(c);
    orig(c);
}
