// Controller input: XInput, DualSense / DualShock 4 (HID) and keyboard, fully
// remappable, presented to the game as a DualShock (analog sticks, gas and
// brake on the right stick) or as a digital pad.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include "rt.h"
#include "pad_hid.h"
#include "ui.h"
#include "wheel.h"

namespace {

std::map<std::string, std::string> cfg;   // "section.key" -> value

const char* kDefaultIni = R"INI(; Gran Turismo recomp settings
[game]
; Path to the .cue or .chd of your Gran Turismo (USA) disc image. Leave empty to
; search next to the exe and up to two folders above it (plus their subfolders).
disc=
arcade_extra_courses=1   ; Arcade courses 9-11: Special Stage Route 11, Autumn Ring Mini, Sunset Coast Road
autosave=1               ; write the memory card save as progress is made, with a "Progress saved" card
smart_ai=1               ; opponents spread over the road, brake safer and race you (pass, leave room, defend); 0 = the game's own
unlock_all=1             ; Arcade: every course and every maker's cars open (the memory card save is not changed)
stable_braking=1         ; your car no longer snaps round when you brake or lift off with the wheel turned; 0 = the game's own
interior_view=1          ; the in-car camera (R1 by default) sits in the driver's seat, with a cockpit;
                         ; the next R1 press is the game's own bumper view, then the chase views
interior_x=-0.36         ; its eye point in metres from the car's centre (x right, y up, z forward): the driver's seat
interior_y=1.05
interior_z=-0.35
restart_option=1         ; "Restart" in the in-race pause menu (races, time trials, licence tests)
units=imperial           ; metric = speed in km/h, weight in kg, car sizes in cm (torque kgm, engines cc); imperial = the game's mph, lb, in
original_game=0          ; 1 = Preservation Mode: every enhancement off (the game as it was on PS1, at its own 320x240);
                         ; 2 = Preservation+: the same, but at the set resolution, and races keep 16:9, the whole track and geometry correction
                         ; (the [video] widescreen / full_track / pgxp settings); from the next start
plus_interior_view=0     ; Preservation+ only (its Select / Esc panel sets these): the cockpit in-car view,
plus_stable_braking=0    ; the stable braking handling
plus_smart_ai=0          ; and the smarter opponents, as above; 0 = the game's own

[update]
check=1                  ; look for a newer release at startup (the startup window offers it)

[video]
render_width=2560        ; internal resolution (2560x1440 = 1440p)
render_height=1440
window_width=0           ; 0 = fit to monitor
window_height=0
fullscreen=0             ; F11 toggles borderless fullscreen
widescreen=1             ; 16:9 field of view and presentation
hud=2                    ; widescreen HUD: 1 = 4:3 centred, 2 = pulled to the screen edges, 0 = stretched
hud_style=1              ; race HUD: 1 = redrawn HD HUD, 0 = the game's own 320x240 HUD
pgxp=1                   ; geometry correction (sub-pixel + perspective-correct textures)
texture_filter=1         ; smooth (bilinear) textures on 3D scenery; 0 = sharp PS1 texels
full_track=1             ; 1 = draw the whole track (no pop-in); 0 = game's own draw distance
draw_distance=2.0        ; with full_track=0: multiplier on the game's far clip distance
full_detail_cars=1       ; 1 = cars keep their full-detail model and wheels at any distance
full_mirror=1            ; 1 = the rear-view mirror draws the sky dome and distant hills like the main view
hd_sky=1                 ; HD race skies (hd/sky_<course>.png from tools/hd_sky.py)
hd_hills=1               ; HD distant hills (hd/hill_*.png from tools/hd_hills.py)
menu_ssaa=2              ; menu car models: supersampling (anti-aliasing) factor per axis, 1..4; 0 = off
menu_art=1               ; HD front-end art (hd/<hash>.png from tools/hd_menu.py): title items, Arcade menus

[input]
; controller = dualshock (analog sticks; gas / brake on the right stick, set the game's
;              controller options to "analog") | digital (standard PlayStation pad)
controller=dualshock
vibration=100            ; rumble strength in percent (0 = off)
trigger_effects=1        ; DualSense adaptive triggers: brake and throttle resistance
analog_triggers=1        ; gas and brake each on their own analogue trigger / pedal (both at once works)
; Xbox pads use XInput; DualSense / DualShock 4 are read directly (USB or Bluetooth)
; and use the same pad.* names (pad.a = Cross, pad.b = Circle, pad.x = Square,
; pad.y = Triangle, pad.back = Create/Share/touchpad, pad.start = Options).
;
; Bindings: any of
;   pad.a pad.b pad.x pad.y pad.lb pad.rb pad.lt pad.rt pad.back pad.start
;   pad.ls pad.rs pad.dpup pad.dpdown pad.dpleft pad.dpright
;   pad.lx pad.ly pad.rx pad.ry (full axes) or pad.lx- pad.lx+ (half axes)
;   key.<name>: A-Z 0-9 UP DOWN LEFT RIGHT SPACE ENTER SHIFT CTRL ALT TAB BACKSPACE
;               INSERT DELETE HOME END PGUP PGDN F1-F24 NUM0-NUM9 COMMA PERIOD ...
;               or key.VK<n> for any other key (its Windows virtual-key code)
;   wheel.b<n> (wheel button n, from 0), wheel.hat_up / _down / _left / _right,
;   wheel.<axis> or wheel.<axis>+ / - (x y z rx ry rz s0 s1)
; Combine alternatives with |. Options > Driving Controls / Menu Controls set these for you.
; Driving and the menus have bindings of their own: the driving ones are used
; only while you drive (the race reads your controls), the menu ones everywhere
; else (menus, the pause menu, replays). A button can do one thing in each.
;
; --- driving ---
steer=pad.lx             ; left stick X
steer_y=pad.ly           ; left stick Y
gas=pad.rt|pad.ry+|key.Z ; right trigger, right stick up (analogue)
brake=pad.lt|pad.ry-|key.A
right_x=pad.rx
right_y=pad.ry           ; right stick Y as the game sees it (gas / brake above come on top)
steer_deadzone=0.08
steer_curve=1.0          ; >1 = finer control near centre
trigger_deadzone=0.02
g_steer_left=pad.dpleft|key.LEFT|wheel.hat_left
g_steer_right=pad.dpright|key.RIGHT|wheel.hat_right
g_shift_up=pad.a|key.R|wheel.b4     ; a wheel's paddles
g_shift_down=pad.x|key.E|wheel.b5
g_ebrake=pad.b|key.X|wheel.b2
g_reverse=pad.y|key.S|wheel.b3
g_view=pad.rb|key.W|wheel.b6
g_look_back=pad.lb|key.Q|wheel.b7
g_pause=pad.start|key.ENTER|wheel.b9
;
; --- menus (as the PlayStation's buttons) ---
d_cross=pad.a|key.Z|wheel.b0       ; confirm
d_circle=pad.b|key.X|wheel.b2
d_square=pad.x|key.A|wheel.b1
d_triangle=pad.y|key.S|wheel.b3    ; back
d_l1=pad.lb|key.Q|wheel.b7
d_r1=pad.rb|key.W|wheel.b6
d_l2=pad.lt|key.E|wheel.b5
d_r2=pad.rt|key.R|wheel.b4
d_l3=pad.ls|wheel.b11
d_r3=pad.rs|wheel.b10
d_select=pad.back|key.BACKSPACE|wheel.b8
d_start=pad.start|key.ENTER|wheel.b9
d_up=pad.dpup|key.UP|wheel.hat_up
d_down=pad.dpdown|key.DOWN|wheel.hat_down
d_left=pad.dpleft|key.LEFT|wheel.hat_left
d_right=pad.dpright|key.RIGHT|wheel.hat_right

[wheel]
; Racing wheels (DirectInput: Logitech, Thrustmaster, Fanatec ...). Steering and pedals
; drive the car directly; its buttons are bound in [input] (wheel.b<n>).
enabled=1
device=                  ; empty = first driving controller; else part of its name
steer_axis=x             ; axes: x y z rx ry rz s0 s1 (none = unused)
gas_axis=y
brake_axis=rz
clutch_axis=s0
pedals=auto              ; auto | inverted (released = axis max) | normal
rotation=900             ; the wheel's rotation in degrees, with steer_lock
steer_lock=0             ; >0: degrees of rim travel for full lock (e.g. 540); 0 = whole wheel
invert_steering=0
soft_lock=1              ; with steer_lock: the wheel stops where the car's steering runs out
; force feedback, each in percent (0 = off, up to 200)
ffb=100                  ; overall strength
self_align=100           ; the tyres' pull: cornering weight, lightens as the front slides, counter-steers
collisions=100           ; jolts from hits
road_feel=100            ; kerbs, gravel, bumps and scrapes (vibration)
spring=100               ; castor centring (light; the tyres do most of it)
damper=100               ; weight while the rim turns, most at low speed
friction=100             ; tyre scrub when parked and slow
min_force=0              ; 0-50: lift small forces past a geared wheel's dead zone (Logitech G29 / G920: ~8)
ffb_invert=0             ; 1 if the forces push the wrong way
; (older files: button_<n> = pad.* name still works)
)INI";

void parse_ini(std::istream& in) {
    std::string line, section;
    while (std::getline(in, line)) {
        size_t sc = line.find(';');
        if (sc != std::string::npos) line.resize(sc);
        auto trim = [](std::string s) {
            size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        };
        line = trim(line);
        if (line.empty()) continue;
        if (line[0] == '[') { section = trim(line.substr(1, line.find(']') - 1)); continue; }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        cfg[section + "." + trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
}

std::string get(const std::string& k, const std::string& def = "") {
    auto it = cfg.find(k);
    return it == cfg.end() ? def : it->second;
}
float getf(const std::string& k, float def) {
    std::string v = get(k);
    return v.empty() ? def : (float)atof(v.c_str());
}

// ---- sources -----------------------------------------------------------
XINPUT_STATE xs;
bool xs_ok;
// Player 2 (controller port 2, the 2 Player Battle): a second pad of its own.
// It uses the same pad.* bindings; keys and a wheel stay player 1's.
XINPUT_GAMEPAD xs2;
bool xs2_ok;
bool reading_p2;   // source() is reading player 2's pad
bool focused = true;
WheelState wheel;

// Key names for key.<name> bindings (letters and digits are themselves).
const struct KeyName { const char* name; int vk; } kKeys[] = {
    {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT}, {"SPACE", VK_SPACE},
    {"ENTER", VK_RETURN}, {"SHIFT", VK_SHIFT}, {"CTRL", VK_CONTROL}, {"ALT", VK_MENU}, {"TAB", VK_TAB},
    {"BACKSPACE", VK_BACK}, {"ESC", VK_ESCAPE}, {"INSERT", VK_INSERT}, {"DELETE", VK_DELETE}, {"HOME", VK_HOME},
    {"END", VK_END}, {"PGUP", VK_PRIOR}, {"PGDN", VK_NEXT}, {"CAPSLOCK", VK_CAPITAL},
    {"F1", VK_F1}, {"F2", VK_F2}, {"F3", VK_F3}, {"F4", VK_F4}, {"F5", VK_F5}, {"F6", VK_F6}, {"F7", VK_F7},
    {"F8", VK_F8}, {"F9", VK_F9}, {"F10", VK_F10}, {"F11", VK_F11}, {"F12", VK_F12},
    {"NUM0", VK_NUMPAD0}, {"NUM1", VK_NUMPAD1}, {"NUM2", VK_NUMPAD2}, {"NUM3", VK_NUMPAD3}, {"NUM4", VK_NUMPAD4},
    {"NUM5", VK_NUMPAD5}, {"NUM6", VK_NUMPAD6}, {"NUM7", VK_NUMPAD7}, {"NUM8", VK_NUMPAD8}, {"NUM9", VK_NUMPAD9},
    {"NUMPLUS", VK_ADD}, {"NUMMINUS", VK_SUBTRACT}, {"NUMMULT", VK_MULTIPLY}, {"NUMDIV", VK_DIVIDE},
    {"NUMDOT", VK_DECIMAL}, {"COMMA", VK_OEM_COMMA}, {"PERIOD", VK_OEM_PERIOD}, {"MINUS", VK_OEM_MINUS},
    {"EQUALS", VK_OEM_PLUS}, {"SEMICOLON", VK_OEM_1}, {"SLASH", VK_OEM_2}, {"GRAVE", VK_OEM_3},
    {"LBRACKET", VK_OEM_4}, {"BACKSLASH", VK_OEM_5}, {"RBRACKET", VK_OEM_6}, {"QUOTE", VK_OEM_7},
    {"OEM8", VK_OEM_8}, {"OEM102", VK_OEM_102}, {"PAUSE", VK_PAUSE}, {"SCROLLLOCK", VK_SCROLL},
    {"NUMLOCK", VK_NUMLOCK}, {"PRINTSCREEN", VK_SNAPSHOT}, {"LWIN", VK_LWIN}, {"RWIN", VK_RWIN},
    {"APPS", VK_APPS}, {"CLEAR", VK_CLEAR},
    {"F13", VK_F13}, {"F14", VK_F14}, {"F15", VK_F15}, {"F16", VK_F16}, {"F17", VK_F17}, {"F18", VK_F18},
    {"F19", VK_F19}, {"F20", VK_F20}, {"F21", VK_F21}, {"F22", VK_F22}, {"F23", VK_F23}, {"F24", VK_F24}};

// wheel.b<n>, wheel.hat_<dir>, wheel.<axis>[+-]
float wheel_source(const std::string& n) {
    if (!wheel.connected) return 0.0f;
    if (n.size() > 1 && n[0] == 'b' && isdigit((unsigned char)n[1])) {
        int b = atoi(n.c_str() + 1);
        return b >= 0 && b < 64 && (wheel.buttons >> b & 1) ? 1.0f : 0.0f;
    }
    if (n.rfind("hat_", 0) == 0) {
        int a = wheel.pov;
        if (a < 0) return 0.0f;
        std::string d = n.substr(4);
        bool on = d == "up" ? (a >= 315 || a <= 45) : d == "right" ? (a >= 45 && a <= 135)
                : d == "down" ? (a >= 135 && a <= 225) : d == "left" ? (a >= 225 && a <= 315) : false;
        return on ? 1.0f : 0.0f;
    }
    std::string ax = n;
    int sign = 0;
    if (!ax.empty() && (ax.back() == '+' || ax.back() == '-')) { sign = ax.back() == '+' ? 1 : -1; ax.pop_back(); }
    for (int i = 0; i < 8; i++)
        if (ax == kWheelAxisNames[i]) {
            float v = wheel.axes[i];
            return sign > 0 ? std::max(0.0f, v) : sign < 0 ? std::max(0.0f, -v) : v;
        }
    return 0.0f;
}

int vk_from_name(const std::string& n) {
    if (n.size() == 1 && ((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= '0' && n[0] <= '9'))) return n[0];
    for (const KeyName& k : kKeys)
        if (n == k.name) return k.vk;
    // any other key by its virtual-key code (layout keys with no name above)
    if (n.size() > 2 && n.compare(0, 2, "VK") == 0 && isdigit((unsigned char)n[2])) {
        int vk = atoi(n.c_str() + 2);
        return vk > 6 && vk < 256 ? vk : 0;
    }
    return 0;
}

float axis(SHORT v) { return std::max(-1.0f, (float)v / 32767.0f); }

// Value of one source: [-1,1] for full axes, [0,1] otherwise.
bool key_held_over(int vk);   // a key that closed the settings menu, not yet released

float source(const std::string& s) {
    if (reading_p2 && s.rfind("pad.", 0) != 0) return 0.0f;
    if (s.rfind("key.", 0) == 0) {
        int vk = vk_from_name(s.substr(4));
        return (focused && vk && (GetAsyncKeyState(vk) & 0x8000) && !key_held_over(vk)) ? 1.0f : 0.0f;
    }
    if (s.rfind("wheel.", 0) == 0) return wheel_source(s.substr(6));
    if (s.rfind("pad.", 0) != 0 || !xs_ok) return 0.0f;
    std::string n = s.substr(4);
    const XINPUT_GAMEPAD& g = xs.Gamepad;
    int sign = 0;
    if (!n.empty() && (n.back() == '+' || n.back() == '-')) { sign = n.back() == '+' ? 1 : -1; n.pop_back(); }
    float v;
    if (n == "lx") v = axis(g.sThumbLX);
    else if (n == "ly") v = axis(g.sThumbLY);
    else if (n == "rx") v = axis(g.sThumbRX);
    else if (n == "ry") v = axis(g.sThumbRY);
    else if (n == "lt") return g.bLeftTrigger / 255.0f;
    else if (n == "rt") return g.bRightTrigger / 255.0f;
    else {
        static const std::map<std::string, WORD> b = {
            {"a", XINPUT_GAMEPAD_A}, {"b", XINPUT_GAMEPAD_B}, {"x", XINPUT_GAMEPAD_X}, {"y", XINPUT_GAMEPAD_Y},
            {"lb", XINPUT_GAMEPAD_LEFT_SHOULDER}, {"rb", XINPUT_GAMEPAD_RIGHT_SHOULDER},
            {"back", XINPUT_GAMEPAD_BACK}, {"start", XINPUT_GAMEPAD_START},
            {"ls", XINPUT_GAMEPAD_LEFT_THUMB}, {"rs", XINPUT_GAMEPAD_RIGHT_THUMB},
            {"dpup", XINPUT_GAMEPAD_DPAD_UP}, {"dpdown", XINPUT_GAMEPAD_DPAD_DOWN},
            {"dpleft", XINPUT_GAMEPAD_DPAD_LEFT}, {"dpright", XINPUT_GAMEPAD_DPAD_RIGHT}};
        auto it = b.find(n);
        return it != b.end() && (g.wButtons & it->second) ? 1.0f : 0.0f;
    }
    if (sign > 0) return std::max(0.0f, v);
    if (sign < 0) return std::max(0.0f, -v);
    return v;
}

std::vector<std::string> alternatives(const std::string& key) {
    std::string spec = get("input." + key);
    std::vector<std::string> o;
    size_t p = 0;
    while (p <= spec.size()) {
        size_t e = spec.find('|', p);
        std::string s = spec.substr(p, e == std::string::npos ? std::string::npos : e - p);
        size_t l = s.find_first_not_of(" \t"), r = s.find_last_not_of(" \t");
        if (l != std::string::npos) o.push_back(s.substr(l, r - l + 1));
        if (e == std::string::npos) break;
        p = e + 1;
    }
    return o;
}

// Max-magnitude of '|'-separated alternatives, leaving out those `other`
// also has (nullptr: none left out).
float binding(const std::string& key, const char* other = nullptr) {
    std::vector<std::string> skip;
    if (other) skip = alternatives(other);
    float best = 0;
    for (const std::string& s : alternatives(key)) {
        if (std::find(skip.begin(), skip.end(), s) != skip.end()) continue;
        float v = source(s);
        if (std::fabs(v) > std::fabs(best)) best = v;
    }
    return best;
}

bool pressed(const std::string& key) { return std::fabs(binding(key)) >= 0.5f; }

uint8_t to_byte(float v) { return (uint8_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); }

}  // namespace

void config_original_game(int mode);
std::string config_default(const std::string& key);
static bool mode_base_set;   // config_original_game has the ini's own values
void config_load(const std::string& path) {
    mode_base_set = false;
    std::istringstream def(kDefaultIni);
    parse_ini(def);
    std::ifstream in(path);
    bool split_binds = true;   // the file has driving bindings of its own
    if (in) {
        std::stringstream ss;
        ss << in.rdbuf();
        in.close();
        std::string text = ss.str();
        std::istringstream user(text);
        parse_ini(user);
        std::istringstream probe(text);
        std::string l;
        split_binds = false;
        while (std::getline(probe, l))
            if (l.find("g_shift_up") != std::string::npos && l.find('=') != std::string::npos) split_binds = true;
    }
    else {
        std::ofstream out(path);
        if (out) out << kDefaultIni;
    }
    // A file from before wheel bindings ([input] without wheel.*, no [wheel]
    // button_<n>) keeps the wheel's buttons on their old pad layout.
    bool input_wheel = false, legacy_buttons = false;
    for (auto& kv : cfg) {
        if (kv.first.rfind("input.", 0) == 0 && kv.second.find("wheel.") != std::string::npos) input_wheel = true;
        if (kv.first.rfind("wheel.button_", 0) == 0 && !kv.second.empty()) legacy_buttons = true;
    }
    if (!input_wheel) {
        static const char* const legacy[][2] = {{"0", "a"}, {"1", "x"}, {"2", "b"}, {"3", "y"}, {"4", "rb"}, {"5", "lb"},
                                                {"8", "back"}, {"9", "start"}, {"10", "rs"}, {"11", "ls"}};
        if (!legacy_buttons)
            for (auto& l : legacy) cfg[std::string("wheel.button_") + l[0]] = l[1];
        for (const char* d : {"up", "down", "left", "right"}) {   // the hat moved the d-pad
            std::string& b = cfg[std::string("input.d_") + d];
            if (b.find("wheel.") == std::string::npos) b += std::string(b.empty() ? "" : "|") + "wheel.hat_" + d;
        }
    }
    // Files from before the shift defaults (shift only on the keyboard, a
    // wheel's paddles on change view / look back): if those six buttons are
    // all still as they came, they take the new defaults (the file too).
    {
        static const char* const kShift[][3] = {
            {"d_l1", "pad.lb|key.Q|wheel.b5", "pad.lb|key.Q|wheel.b7"},
            {"d_r1", "pad.rb|key.W|wheel.b4", "pad.rb|key.W|wheel.b6"},
            {"d_l2", "key.E", "pad.x|key.E|wheel.b5"},
            {"d_r2", "key.R", "pad.a|key.R|wheel.b4"},
        };
        bool old = true;
        for (auto& s : kShift) old = old && get(std::string("input.") + s[0]) == s[1];
        if (old) {
            bool config_set(const std::string&, const std::string&, const std::string&, const std::string&);
            for (auto& s : kShift) {
                cfg[std::string("input.") + s[0]] = s[2];
                config_set(path, "input", s[0], s[2]);
            }
        }
    }
    // Files from before driving and the menus had bindings of their own: one
    // set made both, so a button moved to a driving action left its menu
    // button (B on Shift Down: no Back). The driving actions take the old
    // buttons (gas / brake also the old Cross / Square keys), the menus go
    // back to their defaults, and the file is rewritten.
    if (!split_binds) {
        bool config_set(const std::string&, const std::string&, const std::string&, const std::string&);
        std::vector<std::pair<std::string, std::string>> out;
        static const char* const kMove[][2] = {
            {"g_shift_up", "d_r2"}, {"g_shift_down", "d_l2"}, {"g_ebrake", "d_circle"}, {"g_reverse", "d_triangle"},
            {"g_view", "d_r1"}, {"g_look_back", "d_l1"}, {"g_pause", "d_start"}, {"g_steer_left", "d_left"},
            {"g_steer_right", "d_right"}};
        for (auto& m : kMove) out.push_back({m[0], get(std::string("input.") + m[1])});
        auto alts_of = [](const std::string& key) {
            std::vector<std::string> v;
            std::string spec = get("input." + key);
            size_t p = 0;
            while (p <= spec.size()) {
                size_t e = spec.find('|', p);
                std::string a = spec.substr(p, e == std::string::npos ? std::string::npos : e - p);
                size_t l = a.find_first_not_of(" \t"), r = a.find_last_not_of(" \t");
                if (l != std::string::npos) v.push_back(a.substr(l, r - l + 1));
                if (e == std::string::npos) break;
                p = e + 1;
            }
            return v;
        };
        // while driving the old Cross / Square were gas / brake, less what they shared with the shifts
        static const char* const kPedal[][3] = {{"gas", "d_cross", "d_r2"}, {"brake", "d_square", "d_l2"}};
        for (auto& pd : kPedal) {
            auto have = alts_of(pd[0]), shared = alts_of(pd[2]);
            std::string spec = get(std::string("input.") + pd[0]);
            for (const std::string& a : alts_of(pd[1]))
                if (a.rfind("pad.", 0) != 0 && std::find(have.begin(), have.end(), a) == have.end() &&
                    std::find(shared.begin(), shared.end(), a) == shared.end())
                    spec += (spec.empty() ? "" : "|") + a;
            out.push_back({pd[0], spec});
        }
        for (auto& kv : std::vector<std::pair<std::string, std::string>>(cfg.begin(), cfg.end()))
            if (kv.first.rfind("input.d_", 0) == 0) out.push_back({kv.first.substr(6), config_default(kv.first)});
        for (auto& o : out) {
            cfg["input." + o.first] = o.second;
            config_set(path, "input", o.first, o.second);
        }
    }
    g_cfg.disc_path = get("game.disc");
    if (g_cfg.disc_path.size() >= 2 && g_cfg.disc_path.front() == '"' && g_cfg.disc_path.back() == '"')
        g_cfg.disc_path = g_cfg.disc_path.substr(1, g_cfg.disc_path.size() - 2);
    g_cfg.render_width = (int)getf("video.render_width", 2560);
    g_cfg.render_height = (int)getf("video.render_height", 1440);
    g_cfg.widescreen = getf("video.widescreen", 1) != 0;
    g_cfg.pgxp = getf("video.pgxp", 1) != 0;
    g_cfg.texture_filter = getf("video.texture_filter", 1) != 0;
    g_cfg.draw_distance = getf("video.draw_distance", 2.0f);
    g_cfg.full_track = getf("video.full_track", 1) != 0;
    g_cfg.skip_fmv = getf("game.skip_intro", 0) != 0;
    g_cfg.unlock_all_tracks = getf("game.unlock_all", 1) != 0;
    g_cfg.arcade_extra = getf("game.arcade_extra_courses", 1) != 0;
    g_cfg.ai_difficulty = std::clamp((int)getf("game.ai_difficulty", 1), 0, 2);
    g_cfg.auto_repair = getf("game.auto_repair", 0) != 0;
    g_cfg.smart_ai = getf("game.smart_ai", 1) != 0;
    g_cfg.stable_braking = getf("game.stable_braking", 1) != 0;
    g_cfg.autosave = getf("game.autosave", 1) != 0;
    g_cfg.metric_units = get("game.units", "imperial") == "metric";
    g_cfg.full_detail_cars = getf("video.full_detail_cars", 1) != 0;
    g_cfg.full_mirror = getf("video.full_mirror", 1) != 0;
    g_cfg.hd_sky = getf("video.hd_sky", 1) != 0;
    g_cfg.hd_hills = getf("video.hd_hills", 1) != 0;
    g_cfg.interior_view = getf("game.interior_view", 1) != 0;
    g_cfg.interior_x = getf("game.interior_x", -0.36f);
    g_cfg.interior_y = getf("game.interior_y", 1.05f);
    g_cfg.interior_z = getf("game.interior_z", -0.35f);
    g_cfg.vibration = std::clamp((int)getf("input.vibration", 100), 0, 100);
    g_cfg.trigger_effects = getf("input.trigger_effects", 1) != 0;
    g_cfg.analog_triggers = getf("input.analog_triggers", 1) != 0;
    extern bool g_pause_restart;
    g_pause_restart = getf("game.restart_option", 1) != 0;
    std::string pr = get("input.prompts", "auto");
    g_cfg.prompts = pr == "xbox" ? 1 : pr == "playstation" ? 2 : 0;
    int mode = (int)getf("game.original_game", 0);
    config_original_game(mode == 0 ? 0 : mode == 2 ? 2 : 1);
}

// Preservation (1) / Preservation+ (2) (game.original_game, or --preservation /
// --preservation-plus), set at start: the hooks, the renderer and the HD assets
// are set up from it. Every enhancement takes the game's own value for this run
// only; the file keeps the player's choices for when it is switched off.
// Controls, window and wheel stay as set. Preservation draws at the PS1's own
// 320x240: its integer vertex snapping drawn sharp at a high resolution wobbles
// far more visibly than on a PlayStation. Preservation+ keeps, for
// races only, 16:9, the whole track and geometry correction as the [video]
// settings have them (the game's own HUD, moved to the 16:9 edges per video.hud).
// Called again by a command-line flag after the ini's mode: it starts over
// from the values the ini gave.
void config_original_game(int mode) {
    struct Base {
        bool widescreen, pgxp, full_track;
        float draw_distance;
        int render_width, render_height;
        std::map<std::string, std::string> cfg;
    };
    static Base base;
    if (!mode_base_set) {   // the call from config_load, straight after the ini was read
        base = {g_cfg.widescreen, g_cfg.pgxp, g_cfg.full_track, g_cfg.draw_distance, g_cfg.render_width, g_cfg.render_height, cfg};
        mode_base_set = true;
    } else if (mode != (g_cfg.original_game ? (g_cfg.preservation_plus ? 2 : 1) : 0)) {
        if (mode == 0) return;   // the ini's mode has already cut the enhancements; only a restart brings them back
        g_cfg.widescreen = base.widescreen;
        g_cfg.pgxp = base.pgxp;
        g_cfg.full_track = base.full_track;
        g_cfg.draw_distance = base.draw_distance;
        g_cfg.render_width = base.render_width;
        g_cfg.render_height = base.render_height;
        for (const char* k : {"video.full_track", "video.draw_distance"}) cfg[k] = base.cfg.count(k) ? base.cfg[k] : "";
    }
    bool on = mode != 0, plus = mode == 2;
    g_cfg.original_game = on;
    g_cfg.preservation_plus = plus;
    g_original_game = mode;
    if (!on) return;
    if (!plus) {
        g_cfg.widescreen = g_cfg.pgxp = g_cfg.full_track = false;
        g_cfg.draw_distance = 1.0f;
        g_cfg.render_width = 320;   // native: the renderer's 1x scale
        g_cfg.render_height = 240;
        cfg["video.full_track"] = "0";
        cfg["video.draw_distance"] = "1";
    }
    g_cfg.texture_filter = false;
    g_cfg.unlock_all_tracks = g_cfg.arcade_extra = false;
    g_cfg.smart_ai = g_cfg.stable_braking = g_cfg.auto_repair = false;
    g_cfg.autosave = false;
    g_cfg.metric_units = false;   // the game's own mph, lb, in
    g_cfg.full_detail_cars = g_cfg.full_mirror = g_cfg.hd_sky = g_cfg.hd_hills = false;
    g_cfg.interior_view = false;
    g_cfg.trigger_effects = g_cfg.analog_triggers = false;
    extern bool g_pause_restart;
    g_pause_restart = false;
    static const char* const kOff[][2] = {
        {"video.hud_style", "0"}, {"video.menu_ssaa", "0"},
        {"video.full_detail_cars", "0"}, {"video.full_mirror", "0"}, {"video.hd_sky", "0"}, {"video.hd_hills", "0"},
    };
    for (auto& kv : kOff) cfg[kv[0]] = kv[1];
    if (plus) {   // the extras the Preservation+ panel offers (ingame_menu.cpp); off unless the player turned them on
        g_cfg.interior_view = getf("game.plus_interior_view", 0) != 0;
        g_cfg.stable_braking = getf("game.plus_stable_braking", 0) != 0;
        g_cfg.smart_ai = getf("game.plus_smart_ai", 0) != 0;
    }
}

// Write the in-game settings back to the ini.
void config_save_features(const std::string& path) {
    bool config_set(const std::string&, const std::string&, const std::string&, const std::string&);
    config_set(path, "video", "texture_filter", g_cfg.texture_filter ? "1" : "0");
    config_set(path, "input", "vibration", std::to_string(g_cfg.vibration));
    config_set(path, "input", "prompts", g_cfg.prompts == 1 ? "xbox" : g_cfg.prompts == 2 ? "playstation" : "auto");
}

int config_int(const char* key, int def) { return (int)getf(key, (float)def); }

// A setting's value in the built-in defaults ("section.key").
std::string config_default(const std::string& key) {
    static std::map<std::string, std::string> defs;
    if (defs.empty()) {
        std::map<std::string, std::string> saved;
        saved.swap(cfg);
        std::istringstream def(kDefaultIni);
        parse_ini(def);
        defs.swap(cfg);
        cfg.swap(saved);
    }
    auto it = defs.find(key);
    return it == defs.end() ? std::string() : it->second;
}

// Change a setting for this run only (the launcher's live wheel preview).
void config_set_mem(const std::string& key, const std::string& value) { cfg[key] = value; }

// key.<name> for a virtual-key code ("" if it has no name).
std::string input_key_name(int vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, (char)vk);
    for (const KeyName& k : kKeys)
        if (k.vk == vk) return k.name;
    // mouse buttons and the left / right copies of Shift, Ctrl and Alt (the
    // plain ones come first) are not keys to bind
    if (vk <= 6 || (vk >= VK_LSHIFT && vk <= VK_RMENU) || vk == VK_PROCESSKEY || vk == VK_PACKET || vk >= 255) return "";
    return "VK" + std::to_string(vk);
}
std::string config_str(const char* key, const char* def) { return get(key, def); }

// Change one value in the ini file, keeping its layout and comments; adds
// the key (and section) if missing.
bool config_set(const std::string& path, const std::string& section, const std::string& key, const std::string& value) {
    std::vector<std::string> lines;
    {
        std::ifstream in(path);
        std::string l;
        while (std::getline(in, l)) {
            if (!l.empty() && l.back() == 13) l.pop_back();
            lines.push_back(l);
        }
    }
    auto trim = [](const std::string& s) {
        size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    int sec_start = -1, sec_end = (int)lines.size(), found = -1;
    for (int i = 0; i < (int)lines.size(); i++) {
        std::string t = trim(lines[i]);
        if (!t.empty() && t[0] == '[') {
            if (sec_start >= 0) { sec_end = i; break; }
            if (trim(t.substr(1, t.find(']') - 1)) == section) sec_start = i;
            continue;
        }
        if (sec_start < 0 || t.empty() || t[0] == ';') continue;
        size_t eq = t.find('=');
        if (eq != std::string::npos && trim(t.substr(0, eq)) == key) found = i;
    }
    std::string line = key + "=" + value;
    if (found >= 0) {
        // keep an aligned trailing comment
        const std::string& old = lines[found];
        size_t sc = old.find(';', old.find('='));
        if (sc != std::string::npos) {
            size_t col = std::max(sc, line.size() + 1);
            line += std::string(col - line.size(), ' ') + old.substr(sc);
        }
        lines[found] = line;
    } else if (sec_start >= 0) {
        int at = sec_end;
        while (at > sec_start + 1 && trim(lines[at - 1]).empty()) at--;
        lines.insert(lines.begin() + at, line);
    } else {
        if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
        lines.push_back("[" + section + "]");
        lines.push_back(line);
    }
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    for (auto& l : lines) out << l << '\n';
    cfg[section + "." + key] = value;
    return true;
}

void input_set_focus(bool f) { focused = f; wheel_set_focus(f); }

namespace {
HidPadState hid;
WORD wheel_menu = 0;         // menu buttons held on the wheel (its bindings, as XInput bits)
int xi_index = -1;           // XInput pad in use (player 1)
int xi_index2 = -1;          // player 2's XInput pad
HidPadState hid2;            // a second PlayStation pad
int hid_p1 = 0;              // which PlayStation pad (0 / 1) is player 1's, -1 none
int hid_p2 = -1;             // player 2's PlayStation pad, -1 none
int active_type = 0;         // 1 XInput, 2 PlayStation
// Buttons / keys that closed the settings menu: each is hidden from the game
// until it is released. (Waiting for every input to be idle kept the game
// deaf while the throttle trigger or a stick was held.)
WORD held_mask = 0;
std::vector<int> held_keys;
bool kb_toggle = false;

bool any_input(const XINPUT_GAMEPAD& g) {
    return g.wButtons || g.bLeftTrigger > 40 || g.bRightTrigger > 40 || std::abs(g.sThumbLX) > 12000 ||
           std::abs(g.sThumbLY) > 12000 || std::abs(g.sThumbRX) > 12000 || std::abs(g.sThumbRY) > 12000;
}
}  // namespace

namespace {
bool key_held_over(int vk) { return std::find(held_keys.begin(), held_keys.end(), vk) != held_keys.end(); }
SHORT to_short(float v) { return (SHORT)std::clamp((int)std::lround(v * 32767.0f), -32768, 32767); }
}  // namespace

namespace {
// A PlayStation pad seen through XInput as well (Steam Input, DS4Windows)
// must not count as a second player: a raw pad is taken as its own device
// once it has been used while no XInput pad was (or the other way round).
bool hid_distinct[2];
int split_frames[2];
void note_distinct(int k, bool hid_in, bool x_in) {
    if (hid_distinct[k]) return;
    split_frames[k] = hid_in != x_in ? split_frames[k] + 1 : 0;
    if (split_frames[k] >= 6) hid_distinct[k] = true;
}

XINPUT_GAMEPAD from_hid(const HidPadState& hp) {
    XINPUT_GAMEPAD h{};
    uint32_t b = hp.buttons;
    auto map = [&](uint32_t bit, WORD w) { if (b & bit) h.wButtons |= w; };
    map(HidPadState::CROSS, XINPUT_GAMEPAD_A); map(HidPadState::CIRCLE, XINPUT_GAMEPAD_B);
    map(HidPadState::SQUARE, XINPUT_GAMEPAD_X); map(HidPadState::TRIANGLE, XINPUT_GAMEPAD_Y);
    map(HidPadState::L1, XINPUT_GAMEPAD_LEFT_SHOULDER); map(HidPadState::R1, XINPUT_GAMEPAD_RIGHT_SHOULDER);
    map(HidPadState::L3, XINPUT_GAMEPAD_LEFT_THUMB); map(HidPadState::R3, XINPUT_GAMEPAD_RIGHT_THUMB);
    map(HidPadState::SHARE, XINPUT_GAMEPAD_BACK); map(HidPadState::TOUCHPAD, XINPUT_GAMEPAD_BACK);
    map(HidPadState::OPTIONS, XINPUT_GAMEPAD_START);
    map(HidPadState::UP, XINPUT_GAMEPAD_DPAD_UP); map(HidPadState::DOWN, XINPUT_GAMEPAD_DPAD_DOWN);
    map(HidPadState::LEFT, XINPUT_GAMEPAD_DPAD_LEFT); map(HidPadState::RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT);
    h.sThumbLX = to_short(hp.lx); h.sThumbLY = to_short(hp.ly);
    h.sThumbRX = to_short(hp.rx); h.sThumbRY = to_short(hp.ry);
    h.bLeftTrigger = (BYTE)std::lround(hp.lt * 255); h.bRightTrigger = (BYTE)std::lround(hp.rt * 255);
    return h;
}

void merge_pad(XINPUT_GAMEPAD& g, const XINPUT_GAMEPAD& h) {
    g.wButtons |= h.wButtons;
    auto pick = [](SHORT a, SHORT b2) { return std::abs(b2) > std::abs(a) ? b2 : a; };
    g.sThumbLX = pick(g.sThumbLX, h.sThumbLX); g.sThumbLY = pick(g.sThumbLY, h.sThumbLY);
    g.sThumbRX = pick(g.sThumbRX, h.sThumbRX); g.sThumbRY = pick(g.sThumbRY, h.sThumbRY);
    g.bLeftTrigger = std::max(g.bLeftTrigger, h.bLeftTrigger);
    g.bRightTrigger = std::max(g.bRightTrigger, h.bRightTrigger);
}
}  // namespace

void input_poll() {
    // The pads plugged in, in order: XInput slots, then the PlayStation pads.
    // The first is player 1, the second player 2; any others also drive
    // player 1, as do the keyboard and a wheel.
    struct Dev { XINPUT_GAMEPAD g; int xi; int hid; };
    Dev devs[XUSER_MAX_COUNT + 2];
    int nd = 0;
    bool x_input = false;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; i++) {
        XINPUT_STATE x{};
        if (XInputGetState(i, &x) != ERROR_SUCCESS) continue;
        devs[nd++] = {x.Gamepad, (int)i, -1};
        x_input = x_input || any_input(x.Gamepad);
    }
    int n_xi = nd;
    HidPadState hp[2];
    hidpad_poll(hp[0], &hp[1]);
    hid = hp[0].connected ? hp[0] : hp[1];   // the Options screen's button mapping reads it
    hid2 = hp[1];
    for (int k = 0; k < 2; k++) {
        if (!hp[k].connected) { hid_distinct[k] = false; split_frames[k] = 0; continue; }
        XINPUT_GAMEPAD h = from_hid(hp[k]);
        note_distinct(k, any_input(h), x_input);
        devs[nd++] = {h, -1, k};
    }
    // which device is player 2's: the second one, unless it is (maybe) the
    // XInput copy of a PlayStation pad
    int p2 = -1;
    for (int d = 1; d < nd && p2 < 0; d++)
        if (devs[d].hid < 0 || n_xi == 0 || hid_distinct[devs[d].hid]) p2 = d;
    XINPUT_GAMEPAD g{};
    xi_index = xi_index2 = -1;
    hid_p1 = hid_p2 = -1;
    bool any_p1 = false;
    for (int d = 0; d < nd; d++) {
        if (d == p2) continue;
        merge_pad(g, devs[d].g);
        any_p1 = true;
        if (devs[d].xi >= 0 && xi_index < 0) xi_index = devs[d].xi;
        if (devs[d].hid >= 0 && hid_p1 < 0) hid_p1 = devs[d].hid;
        if (any_input(devs[d].g)) active_type = devs[d].hid >= 0 ? 2 : 1;
    }
    xs2_ok = p2 >= 0;
    xs2 = xs2_ok ? devs[p2].g : XINPUT_GAMEPAD{};
    if (xs2_ok) { xi_index2 = devs[p2].xi; hid_p2 = devs[p2].hid; }
    bool have_x = any_p1;
    wheel_poll(wheel);
    if (wheel.connected) {
        static const std::map<std::string, WORD> names = {
            {"a", XINPUT_GAMEPAD_A}, {"b", XINPUT_GAMEPAD_B}, {"x", XINPUT_GAMEPAD_X}, {"y", XINPUT_GAMEPAD_Y},
            {"lb", XINPUT_GAMEPAD_LEFT_SHOULDER}, {"rb", XINPUT_GAMEPAD_RIGHT_SHOULDER},
            {"back", XINPUT_GAMEPAD_BACK}, {"start", XINPUT_GAMEPAD_START},
            {"ls", XINPUT_GAMEPAD_LEFT_THUMB}, {"rs", XINPUT_GAMEPAD_RIGHT_THUMB},
            {"dpup", XINPUT_GAMEPAD_DPAD_UP}, {"dpdown", XINPUT_GAMEPAD_DPAD_DOWN},
            {"dpleft", XINPUT_GAMEPAD_DPAD_LEFT}, {"dpright", XINPUT_GAMEPAD_DPAD_RIGHT}};
        // older ini files: button_<n> = pad.* name
        for (int i = 0; i < 64; i++) {
            if (!(wheel.buttons >> i & 1)) continue;
            auto it = names.find(get("wheel.button_" + std::to_string(i)));
            if (it != names.end()) g.wButtons |= it->second;
        }
        if (wheel.buttons || wheel.gas > 0.2f || wheel.brake > 0.2f || std::fabs(wheel.steer) > 0.2f) active_type = 1;
    }
    xs_ok = have_x || wheel.connected;
    xs.Gamepad = g;
    // the wheel's own bindings also drive the settings menu
    wheel_menu = 0;
    if (wheel.connected) {
        auto wheel_pressed = [](const std::string& key) {
            std::string spec = get("input." + key);
            size_t p = 0;
            while (p <= spec.size()) {
                size_t e = spec.find('|', p);
                std::string s = spec.substr(p, e == std::string::npos ? std::string::npos : e - p);
                if (s.rfind("wheel.", 0) == 0 && std::fabs(wheel_source(s.substr(6))) >= 0.5f) return true;
                if (e == std::string::npos) break;
                p = e + 1;
            }
            return false;
        };
        static const struct { const char* key; WORD bit; } menu_keys[] = {
            {"d_cross", XINPUT_GAMEPAD_A}, {"d_circle", XINPUT_GAMEPAD_B}, {"d_select", XINPUT_GAMEPAD_BACK},
            {"d_start", XINPUT_GAMEPAD_START}, {"d_up", XINPUT_GAMEPAD_DPAD_UP}, {"d_down", XINPUT_GAMEPAD_DPAD_DOWN},
            {"d_left", XINPUT_GAMEPAD_DPAD_LEFT}, {"d_right", XINPUT_GAMEPAD_DPAD_RIGHT}};
        for (auto& m : menu_keys)
            if (wheel_pressed(m.key)) wheel_menu |= m.bit;
    }
    held_mask &= g.wButtons;
    held_keys.erase(std::remove_if(held_keys.begin(), held_keys.end(),
                                   [](int vk) { return !(GetAsyncKeyState(vk) & 0x8000); }),
                    held_keys.end());
}

int input_active_pad_type() { return active_type; }

// The raw devices as last polled (the Options screen's button mapping reads them).
const HidPadState& input_hid_state() { return hid; }
const WheelState& input_wheel_state() { return wheel; }

void input_keyboard_toggle() { kb_toggle = true; }

// Edge-triggered menu navigation from the pad and the keyboard.
void input_menu_state(MenuInput& m) {
    XINPUT_GAMEPAD g = xs.Gamepad;
    g.wButtons |= wheel_menu;
    static XINPUT_GAMEPAD last{};
    static bool kb_last[8];
    static int repeat[4];
    auto edge = [&](WORD w) { return (g.wButtons & w) && !(last.wButtons & w); };
    auto key = [&](int i, int vk) {
        bool d = focused && (GetAsyncKeyState(vk) & 0x8000);
        bool e = d && !kb_last[i];
        kb_last[i] = d;
        return e;
    };
    // directions repeat while held (left stick or d-pad)
    bool held[4] = {(g.wButtons & XINPUT_GAMEPAD_DPAD_UP) || g.sThumbLY > 16000,
                    (g.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) || g.sThumbLY < -16000,
                    (g.wButtons & XINPUT_GAMEPAD_DPAD_LEFT) || g.sThumbLX < -16000,
                    (g.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT) || g.sThumbLX > 16000};
    bool dir[4];
    for (int i = 0; i < 4; i++) {
        if (!held[i]) { repeat[i] = 0; dir[i] = false; continue; }
        dir[i] = repeat[i] == 0 || (repeat[i] > 24 && repeat[i] % 6 == 0);
        repeat[i]++;
    }
    m.up = dir[0] | key(0, VK_UP);
    m.down = dir[1] | key(1, VK_DOWN);
    m.left = dir[2] | key(2, VK_LEFT);
    m.right = dir[3] | key(3, VK_RIGHT);
    m.accept = edge(XINPUT_GAMEPAD_A) | key(4, VK_RETURN) | key(5, VK_SPACE);
    m.back = edge(XINPUT_GAMEPAD_B) | key(6, VK_BACK);
    m.toggle = edge(XINPUT_GAMEPAD_BACK) || kb_toggle;
    m.key_toggle = kb_toggle;
    m.select_held = (g.wButtons & XINPUT_GAMEPAD_BACK) != 0;
    kb_toggle = false;
    last = g;
}

// The buttons that closed the menu must not reach the game.
void input_suppress_until_release() {
    held_mask = xs.Gamepad.wButtons;
    held_keys.clear();
    for (int vk : {VK_RETURN, VK_SPACE, VK_ESCAPE, VK_BACK, VK_F1})
        if (GetAsyncKeyState(vk) & 0x8000) held_keys.push_back(vk);
}

void input_set_rumble(float strong, float weak, const TriggerFx& l2, const TriggerFx& r2, uint32_t rgb) {
    float k = g_cfg.vibration / 100.0f;
    strong = std::clamp(strong * k, 0.0f, 1.0f);
    weak = std::clamp(weak * k, 0.0f, 1.0f);
    if (!focused) strong = weak = 0;
    static WORD ls = 0xFFFF, lw = 0xFFFF;
    static int li = -2;
    WORD s16 = (WORD)std::lround(strong * 65535), w16 = (WORD)std::lround(weak * 65535);
    if (xi_index >= 0 && (s16 != ls || w16 != lw || xi_index != li)) {
        XINPUT_VIBRATION v{s16, w16};
        XInputSetState((DWORD)xi_index, &v);
        ls = s16; lw = w16; li = xi_index;
    }
    if (hid_p1 >= 0) {
        HidPadOutput o;
        o.strong = strong;
        o.weak = weak;
        o.triggers = true;
        bool fx = g_cfg.trigger_effects && focused;
        o.l2 = fx ? l2 : TriggerFx{};
        o.r2 = fx ? r2 : TriggerFx{};
        o.rgb = rgb;
        hidpad_output(o, hid_p1);
    }
    // player 2's pad: the game's motors for port 2 (no trigger effects)
    extern float g_motor2_strong, g_motor2_weak;
    float s2 = focused ? std::clamp(g_motor2_strong * k, 0.0f, 1.0f) : 0.0f;
    float w2 = focused ? std::clamp(g_motor2_weak * k, 0.0f, 1.0f) : 0.0f;
    static WORD ls2 = 0xFFFF, lw2 = 0xFFFF;
    static int li2 = -2;
    WORD s2_16 = (WORD)std::lround(s2 * 65535), w2_16 = (WORD)std::lround(w2 * 65535);
    if (xi_index2 >= 0 && (s2_16 != ls2 || w2_16 != lw2 || xi_index2 != li2)) {
        XINPUT_VIBRATION v{s2_16, w2_16};
        XInputSetState((DWORD)xi_index2, &v);
        ls2 = s2_16; lw2 = w2_16; li2 = xi_index2;
    }
    if (hid_p2 >= 0) {
        HidPadOutput o;
        o.strong = s2;
        o.weak = w2;
        o.triggers = true;   // trigger effects off
        o.rgb = 0x0000C0;    // red light bar for player 2
        hidpad_output(o, hid_p2);
    }
}

// DualShock motors as the game sets them (sio_pad.cpp): small = on/off high-frequency motor, large = 0-255.
float g_motor_strong, g_motor_weak;   // sent every frame by host_win32.cpp
float g_motor2_strong, g_motor2_weak;  // port 2's (player 2's pad)
void input_pad_motors(uint8_t small, uint8_t large) {
    g_motor_strong = large / 255.0f;
    g_motor_weak = small ? 1.0f : 0.0f;
}
void input_pad2_motors(uint8_t small, uint8_t large) {
    g_motor2_strong = large / 255.0f;
    g_motor2_weak = small ? 1.0f : 0.0f;
}

void input_shutdown() {
    for (int i : {xi_index, xi_index2}) {
        if (i < 0) continue;
        XINPUT_VIBRATION v{0, 0};
        XInputSetState((DWORD)i, &v);
    }
    hidpad_shutdown();
    wheel_shutdown();
}

static void pad_report(bool p2, uint8_t* out, int* len);

// Port 1: player 1 (every device but player 2's pad). Port 2: player 2's
// pad; with no second pad nothing is plugged into port 2.
void input_pad_report(int port, uint8_t* out, int maxlen, int* len) {
    if (port < 0 || port > 1 || maxlen < 8 || (port == 1 && !xs2_ok)) { out[0] = 0xFF; *len = 1; return; }
    XINPUT_GAMEPAD saved = xs.Gamepad;
    bool saved_ok = xs_ok;
    struct Restore {
        XINPUT_GAMEPAD& d; XINPUT_GAMEPAD v; bool& ok; bool okv;
        ~Restore() { d = v; ok = okv; reading_p2 = false; }
    } restore{xs.Gamepad, saved, xs_ok, saved_ok};
    if (port == 1) {
        // player 2's pad read through the same bindings (pad.* sources only)
        xs.Gamepad = xs2;
        xs_ok = true;
        reading_p2 = true;
    } else {
        // Until the buttons that closed a runtime screen are released the game
        // does not see them.
        xs.Gamepad.wButtons &= (WORD)~held_mask;
    }
    pad_report(port == 1, out, len);
}

// (outside the unnamed namespace: its block-scope externs name the globals)
static void pad_report(bool p2, uint8_t* out, int* len) {
    // Driving and the menus have bindings of their own: while the player
    // drives (the race reads their controls) the g_* actions make the game's
    // buttons (its default controller configuration: R2 / L2 shift, Circle
    // the hand brake, Triangle reverse, R1 the view, L1 a look back, Start
    // pause, the d-pad steers; gas and brake below), elsewhere (menus, the
    // pause menu, replays) the d_* PlayStation buttons do, so a button can
    // shift in a race and still confirm or go back in the menus.
    static const char* menu_names[16] = {"d_select", "d_l3", "d_r3", "d_start", "d_up", "d_right", "d_down", "d_left",
                                         "d_l2", "d_r2", "d_l1", "d_r1", "d_triangle", "d_circle", "d_cross", "d_square"};
    static const char* drive_names[16] = {nullptr, nullptr, nullptr, "g_pause", nullptr, "g_steer_right", nullptr,
                                          "g_steer_left", "g_shift_down", "g_shift_up", "g_look_back", "g_view",
                                          "g_reverse", "g_ebrake", nullptr, nullptr};
    extern bool gt_player_driving();   // gt_controls.cpp
    bool driving = gt_player_driving();
    const char* const* names = driving ? drive_names : menu_names;
    uint16_t down = 0;
    for (int bit = 0; bit < 16; bit++)
        if (names[bit] && pressed(names[bit])) down |= (uint16_t)(1u << bit);
    // A button held as the player starts or stops driving does nothing until
    // it is let go (the shift button held over the line does not confirm the
    // results screen).
    static bool was_driving_[2];
    static uint16_t carried_[2];
    bool& was_driving = was_driving_[p2];
    uint16_t& carried = carried_[p2];
    if (driving != was_driving) carried = down, was_driving = driving;
    carried &= down;
    down &= (uint16_t)~carried;
    uint16_t btn = (uint16_t)~down;
    // In menus the left stick also moves the cursor.
    bool analog = get("input.controller", "dualshock") != "digital";
    out[0] = 0x00;
    out[1] = analog ? 0x73 : 0x41;
    out[2] = (uint8_t)btn;
    out[3] = (uint8_t)(btn >> 8);
    *len = 4;
    float tdz = getf("input.trigger_deadzone", 0.02f);
    auto trig = [&](float v) { v = std::fabs(v); return v <= tdz ? 0.0f : (v - tdz) / (1.0f - tdz); };
    extern float g_trig_gas, g_trig_brake;   // gt_controls.cpp: gas / brake on their own
    // the wheel's pedals drive gas and brake whatever the pad bindings are
    bool pedals = wheel.connected && !p2;
    float gas = std::max(trig(binding("gas")), pedals ? wheel.gas : 0.0f);
    float brake = std::max(trig(binding("brake")), pedals ? wheel.brake : 0.0f);
    // Player 2's car takes its controls from the game's own decoder (the
    // runtime's direct gas / brake / steering are player 1's).
    bool direct = !p2 && g_cfg.analog_triggers;
    if (!p2) {
        g_trig_gas = g_cfg.analog_triggers ? gas : 0.0f;
        g_trig_brake = g_cfg.analog_triggers ? brake : 0.0f;
    }
    // without analog triggers gas / brake are the game's Cross / Square while driving
    if (driving && !direct) {
        if (gas >= 0.5f) out[3] &= (uint8_t)~0x40;
        if (brake >= 0.5f) out[3] &= (uint8_t)~0x80;
    }
    extern bool g_wheel_active;   // gt_controls.cpp: the wheel steers the car directly
    extern float g_wheel_steer;
    extern bool g_pad_steer_active;   // gt_controls.cpp: an analogue stick steers the car directly
    extern float g_pad_steer;
    if (!p2) {
        g_wheel_active = pedals;
        g_wheel_steer = pedals ? wheel.steer : 0.0f;
        g_pad_steer_active = false;
        g_pad_steer = 0.0f;
    }
    if (!analog) {
        // digital: the left stick works as the d-pad
        float x = binding("steer"), y = binding("steer_y");
        if (x < -0.5f) out[2] &= (uint8_t)~0x80;
        if (x > 0.5f) out[2] &= (uint8_t)~0x20;
        if (y > 0.5f) out[2] &= (uint8_t)~0x10;
        if (y < -0.5f) out[2] &= (uint8_t)~0x40;
        return;
    }
    float dz = getf("input.steer_deadzone", 0.08f);
    auto shape = [&](float v) {
        float m = std::fabs(v);
        m = m <= dz ? 0.0f : std::min(1.0f, (m - dz) / (1.0f - dz));
        m = std::pow(m, std::max(0.1f, getf("input.steer_curve", 1.0f)));
        return v < 0 ? -m : m;
    };
    auto stick = [](float v) { return (uint8_t)std::clamp((int)std::lround(128.0f + v * 127.5f), 0, 255); };
    float lx = shape(binding("steer")), ly = shape(binding("steer_y"));
    if (p2) {
        // player 2: the sticks as they are, gas / brake on the right stick
        out[4] = stick(binding("right_x"));
        out[5] = stick(std::clamp(brake - gas, -1.0f, 1.0f));
        out[6] = stick(lx);
        out[7] = stick(-ly);
        *len = 8;
        return;
    }
    // The stick steers the car directly too (gt_controls.cpp): the game's own
    // decoder would add a 29% dead zone of its own on top of this one.
    g_pad_steer_active = true;
    g_pad_steer = lx;
    // Steer Left / Right (keys, d-pad) steer the car the same way: with the
    // stick steering, the game's decoder dropped the d-pad bits. Eased to
    // full lock in ~0.15 s and back faster, not snapped.
    {
        static float key_steer = 0;
        static auto last = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        float dt = std::min(0.1f, std::chrono::duration<float>(now - last).count());
        last = now;
        float want = !driving ? 0.0f : (pressed("g_steer_right") ? 1.0f : 0.0f) - (pressed("g_steer_left") ? 1.0f : 0.0f);
        float rate = (want == 0.0f || want * key_steer < 0.0f) ? 12.0f : 6.5f;
        float d = want - key_steer;
        key_steer += std::clamp(d, -rate * dt, rate * dt);
        if (std::fabs(key_steer) > std::fabs(g_pad_steer)) g_pad_steer = key_steer;
    }
    // a wheel steers directly: no dead zone or curve
    if (wheel.connected && std::fabs(wheel.steer) > std::fabs(lx)) lx = wheel.steer;
    // With analog_triggers the right stick goes to the game as it is (for a
    // controller layout that uses it); gas and brake reach the car on their own.
    float ry = g_cfg.analog_triggers ? -binding("right_y")
                                     : brake - gas;   // PS1: up = 0x00
    out[4] = stick(binding("right_x"));
    out[5] = stick(std::clamp(ry, -1.0f, 1.0f));
    out[6] = stick(lx);
    out[7] = stick(-ly);
    *len = 8;
}
