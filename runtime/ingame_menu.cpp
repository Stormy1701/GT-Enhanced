// Runtime overlay drawn over the game's picture: toasts, the autosave card,
// and the controller button glyphs other screens use. (The settings pop-up
// that used to open with Select / Esc is gone: every setting is on the
// game's Options screen, options_pages.cpp.)
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include "rt.h"
#include "ui.h"

float ui_button_glyph(int which, float cx, float cy, float r);

namespace {

struct Toast { std::string text; int frames; };
Toast toast{"", 0};

// Autosave confirmation (autosave.cpp), lower right: slides in, holds, fades.
struct SavePopup { std::string title, detail; int frames = 0; };
SavePopup save_popup;
constexpr int kSavePopupFrames = 200;

uint32_t rgba(int r, int g, int b, int a = 255) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

void add(UiItem::Kind k, float x0, float y0, float x1, float y1, float r, uint32_t c0, uint32_t c1) {
    UiItem it;
    it.kind = k; it.x0 = x0; it.y0 = y0; it.x1 = x1; it.y1 = y1; it.r = r; it.c0 = c0; it.c1 = c1;
    g_ui.push_back(it);
}
void text(const std::string& s, float x, float y, float cap, uint32_t c0, uint32_t c1, int align, float shadow = 0) {
    UiItem it;
    it.kind = UiItem::TEXT; it.x0 = x; it.y0 = y; it.r = cap; it.c0 = c0; it.c1 = c1; it.align = align;
    it.shadow = shadow; it.text = s;
    g_ui.push_back(it);
}

// ---- Preservation / Preservation+ panel: the way back to the enhanced game,
// or across to the other of the two (the Options screen is the game's own
// then, so it has no settings of ours).
// Preservation+ adds three game options there (each its own ini key, read by
// config_original_game in input.cpp, and applied at once: the hooks behind
// them stay in for Preservation+, recomp.py KEEP_IN_PLUS).
enum OrigItem { OI_ENHANCED, OI_OTHER_MODE, OI_COCKPIT, OI_HANDLING, OI_AI, OI_QUIT, OI_CONTINUE };
struct OrigPanel {
    bool open = false;
    int cur = 0;            // a row: orig_kind(cur) says which item
    int select_frames = 0;  // how long the pad's Select has been held
    std::string note;       // an error after an action
};
OrigPanel orig;
constexpr int kSelectHoldFrames = 60;   // Select held a second opens it (a tap is the game's)
int orig_count() { return g_cfg.preservation_plus ? 7 : 4; }
OrigItem orig_kind(int i) {
    static const OrigItem plus[7] = {OI_ENHANCED, OI_OTHER_MODE, OI_COCKPIT, OI_HANDLING, OI_AI, OI_QUIT, OI_CONTINUE};
    static const OrigItem plain[4] = {OI_ENHANCED, OI_OTHER_MODE, OI_QUIT, OI_CONTINUE};
    return g_cfg.preservation_plus ? plus[i] : plain[i];
}
struct OrigToggle { bool* flag; const char* key; const char* off; const char* on; };
const OrigToggle* orig_toggle(OrigItem k) {
    static const OrigToggle t[3] = {
        {&g_cfg.interior_view, "plus_interior_view", "Original", "Cockpit"},
        {&g_cfg.stable_braking, "plus_stable_braking", "Original", "Stable"},
        {&g_cfg.smart_ai, "plus_smart_ai", "Original", "Smarter"},
    };
    return k == OI_COCKPIT ? &t[0] : k == OI_HANDLING ? &t[1] : k == OI_AI ? &t[2] : nullptr;
}
const char* orig_item(OrigItem k) {
    switch (k) {
    case OI_ENHANCED: return "Enhanced Mode";
    case OI_OTHER_MODE: return g_cfg.preservation_plus ? "Preservation Mode" : "Preservation+";
    case OI_COCKPIT: return "In-Car View";
    case OI_HANDLING: return "Handling";
    case OI_AI: return "Opponents";
    case OI_QUIT: return "Quit Game";
    default: return "Continue";
    }
}
const char* orig_help(OrigItem k) {
    switch (k) {
    case OI_ENHANCED: return "Restart with every enhancement on. Progress since your last memory card save is lost.";
    case OI_OTHER_MODE:
        return g_cfg.preservation_plus
                   ? "Restart as on PS1, at the original 320x240: it will look soft and blocky on a high resolution display. Progress since your last memory card save is lost."
                   : "Restart with races in HD 16:9, the whole track drawn and no wobble; the rest as on PS1. Progress since your last memory card save is lost.";
    case OI_COCKPIT: return "Cockpit: the in-car camera from the driver's seat, the car's interior around it; R1 then gives the bumper view. Original: the game's own.";
    case OI_HANDLING: return "Stable: your car no longer snaps round when you brake or lift off with the wheel turned. Original: the game's own handling.";
    case OI_AI: return "Smarter: opponents spread over the road, brake safer and race you. Original: the game's own opponents.";
    case OI_QUIT: return "Close the game. Progress since your last memory card save is lost.";
    default: return "Back to the game.";
    }
}

void orig_panel_build(float u, int W, int H) {
    if (!orig.open) return;
    add(UiItem::RECT, 0, 0, (float)W, (float)H, 0, rgba(0, 0, 0, 150), rgba(0, 0, 0, 150));
    const int count = orig_count();
    float pw = 820 * u, ph = (500 + (count - 4) * 58) * u;
    float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
    add(UiItem::RRECT, px, py, px + pw, py + ph, 18 * u, rgba(30, 33, 44, 250), rgba(14, 16, 22, 250));
    add(UiItem::RECT, px + 18 * u, py + 6 * u, px + pw - 18 * u, py + 10 * u, 0, rgba(255, 122, 24), rgba(255, 122, 24));
    text(g_cfg.preservation_plus ? "Preservation+" : "Preservation Mode", px + 48 * u, py + 56 * u, 34 * u,
         rgba(255, 255, 255), rgba(255, 214, 170), -1);
    text(g_cfg.preservation_plus ? "The original game, races in HD, a few options. The game is paused."
                                 : "Every enhancement is off. The game is paused.",
         px + 48 * u, py + 98 * u, 19 * u, rgba(170, 176, 190), rgba(150, 156, 170), -1);
    for (int i = 0; i < count; i++) {
        float y = py + 160 * u + i * 58 * u;
        bool sel = i == orig.cur;
        if (sel) {
            add(UiItem::RRECT, px + 32 * u, y - 24 * u, px + pw - 32 * u, y + 24 * u, 10 * u, rgba(255, 122, 24, 70),
                rgba(214, 64, 10, 50));
            add(UiItem::RECT, px + 32 * u, y - 24 * u, px + 38 * u, y + 24 * u, 0, rgba(255, 122, 24), rgba(255, 122, 24));
        }
        text(orig_item(orig_kind(i)), px + 60 * u, y, 26 * u, rgba(255, 255, 255, sel ? 255 : 190), rgba(230, 234, 242, sel ? 255 : 170), -1);
        if (const OrigToggle* t = orig_toggle(orig_kind(i))) {   // its value, right-aligned between arrows
            bool on = *t->flag;
            float vx = px + pw - 64 * u;
            uint32_t vc = on ? rgba(255, 170, 90, sel ? 255 : 200) : rgba(220, 224, 234, sel ? 255 : 170);
            if (sel) text(">", vx, y, 24 * u, rgba(255, 122, 24), rgba(255, 122, 24), 1);
            float vr = vx - (sel ? 28 * u : 0);
            text(on ? t->on : t->off, vr, y, 24 * u, vc, vc, 1);
            if (sel) text("<", vr - ui_text_width(on ? t->on : t->off, 24 * u) - 16 * u, y, 24 * u, rgba(255, 122, 24), rgba(255, 122, 24), 1);
        }
    }
    // help line, word-wrapped to the panel's width (the last line sits above the prompts)
    const std::string help = orig.note.empty() ? std::string(orig_help(orig_kind(orig.cur))) : orig.note;
    const float help_cap = 18 * u, help_w = pw - 96 * u, help_lh = 26 * u;
    std::vector<std::string> lines;
    std::string line;
    size_t pos = 0;
    while (pos < help.size()) {
        size_t sp = help.find(' ', pos);
        std::string word = help.substr(pos, sp == std::string::npos ? std::string::npos : sp - pos);
        pos = sp == std::string::npos ? help.size() : sp + 1;
        std::string trial = line.empty() ? word : line + " " + word;
        if (!line.empty() && ui_text_width(trial, help_cap) > help_w) {
            lines.push_back(line);
            line = word;
        } else {
            line = trial;
        }
    }
    if (!line.empty()) lines.push_back(line);
    float hy = py + ph - 78 * u - (float)(lines.empty() ? 0 : lines.size() - 1) * help_lh;
    for (const std::string& l : lines) {
        text(l, px + 48 * u, hy, help_cap, orig.note.empty() ? rgba(190, 196, 210) : rgba(255, 120, 110),
             orig.note.empty() ? rgba(170, 176, 190) : rgba(255, 120, 110), -1);
        hy += help_lh;
    }
    // button prompts, lower right
    float gx = px + pw - 48 * u, gy = py + ph - 34 * u, r = 14 * u;
    auto prompt = [&](int which, const char* label) {
        float tw = ui_text_width(label, 18 * u);
        gx -= tw;
        text(label, gx, gy, 18 * u, rgba(220, 224, 234), rgba(200, 204, 214), -1);
        gx -= 10 * u + r;
        ui_button_glyph(which, gx, gy, r);
        gx -= r + 28 * u;
    };
    prompt(1, "Back");
    prompt(0, "Select");
}

}  // namespace

bool host_restart_game();
bool config_set(const std::string& path, const std::string& section, const std::string& key, const std::string& value);

bool original_panel_open() { return orig.open; }

bool original_panel_update(const MenuInput& in) {
    if (!g_cfg.original_game) return false;
    {   // once, when the title's items first show: how to get back (the game's own Options have no way)
        extern uint64_t g_title_items_vblank;   // front_end.cpp: the title's items were last uploaded
        static bool told = false;
        uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
        if (!told && g_title_items_vblank != ~0ull && now - g_title_items_vblank <= 8) {
            told = true;
            ui_toast(g_cfg.preservation_plus
                         ? "Hold Select / Back (or press Esc) for Enhanced Mode and more game options"
                         : "Hold Select / Back (or press Esc) for Enhanced Mode");
        }
    }
    if (!orig.open) {
        orig.select_frames = in.select_held ? orig.select_frames + 1 : 0;
        if (in.key_toggle || orig.select_frames == kSelectHoldFrames) {
            orig.open = true;
            orig.cur = 0;
            orig.note.clear();
        }
        return orig.open;
    }
    orig.select_frames = 0;
    const int count = orig_count();
    if (in.up || in.down) {
        orig.cur = (orig.cur + (in.down ? 1 : count - 1)) % count;
        orig.note.clear();
    }
    const OrigItem kind = orig_kind(orig.cur);
    if (in.back || in.toggle) orig.open = false;
    else if (const OrigToggle* t = orig_toggle(kind)) {
        // Left / Right / accept flip it: on at once, and kept in the ini for the next Preservation+ start
        if (in.left || in.right || in.accept) {
            *t->flag = !*t->flag;
            orig.note = config_set("gtrecomp.ini", "game", t->key, *t->flag ? "1" : "0")
                            ? "" : "The settings file could not be written.";
        }
    } else if (in.accept) {
        if (kind == OI_ENHANCED || kind == OI_OTHER_MODE) {
            // the ini decides the mode after the restart (host_restart_game drops --preservation and co.)
            const char* mode = kind == OI_ENHANCED ? "0" : g_cfg.preservation_plus ? "1" : "2";
            if (!config_set("gtrecomp.ini", "game", "original_game", mode))
                orig.note = "The settings file could not be written.";
            else if (!host_restart_game())
                orig.note = "The game could not be started again.";
            else
                orig.open = false;
        } else if (kind == OI_QUIT) {
            host_request_quit();
            orig.open = false;
        } else {
            orig.open = false;
        }
    }
    return orig.open;
}

// A controller face button glyph: which = 0 accept (A / Cross), 1 back (B / Circle).
float ui_button_glyph(int which, float cx, float cy, float r) {
    int style = prompt_style();
    if (style == 1) {
        uint32_t col = which == 0 ? rgba(84, 182, 62) : rgba(214, 58, 52);
        add(UiItem::DISC, cx, cy, 0, 0, r, col, col);
        text(which == 0 ? "A" : "B", cx, cy, r * 1.05f, rgba(255, 255, 255), rgba(255, 255, 255), 0);
    } else {
        uint32_t base = rgba(34, 36, 44);
        add(UiItem::DISC, cx, cy, 0, 0, r, base, base);
        if (which == 0) {
            uint32_t c = rgba(124, 168, 255);
            float d = r * 0.42f;
            add(UiItem::LINE, cx - d, cy - d, cx + d, cy + d, r * 0.22f, c, c);
            add(UiItem::LINE, cx - d, cy + d, cx + d, cy - d, r * 0.22f, c, c);
        } else {
            uint32_t c = rgba(255, 102, 112);
            add(UiItem::DISC, cx, cy, 0, 0, r * 0.52f, c, c);
            add(UiItem::DISC, cx, cy, 0, 0, r * 0.31f, base, base);
        }
    }
    return r * 2;
}

int prompt_style() {
    if (g_cfg.prompts == 1 || g_cfg.prompts == 2) return g_cfg.prompts;
    // until a pad is used: the one RecompLauncher saw (RECOMPLAUNCHER_PAD), else Xbox
    static int last = [] {
        const char* p = getenv("RECOMPLAUNCHER_PAD");
        return p && strcmp(p, "playstation") == 0 ? 2 : 1;
    }();
    int t = input_active_pad_type();
    if (t == 1 || t == 2) last = t;
    return last;
}

void ui_overlay_build() {
    g_ui.clear();
    int W, H;
    ui_output_size(W, H);
    // layout unit: 1 px at 1080p, smaller in a window too narrow for the panel
    float u = std::min(H / 1080.0f, W / 1240.0f);
    float toast_top = H - 130 * u;   // the save popup: above the menus' button prompts (and a toast)
    if (toast.frames > 0) {
        float a = std::min(1.0f, toast.frames / 30.0f);
        float tw = ui_text_width(toast.text, 24 * u) + 60 * u, th = 56 * u;
        float tx = W - tw - 40 * u, ty = H - th - 40 * u;
        toast_top = std::min(toast_top, ty - 16 * u);
        add(UiItem::RRECT, tx, ty, tx + tw, ty + th, 14 * u, rgba(20, 22, 30, (int)(220 * a)), rgba(10, 12, 16, (int)(220 * a)));
        add(UiItem::RECT, tx + 14 * u, ty + th - 8 * u, tx + tw - 14 * u, ty + th - 5 * u, 0, rgba(255, 122, 24, (int)(255 * a)),
            rgba(255, 122, 24, (int)(255 * a)));
        text(toast.text, tx + 30 * u, ty + th * 0.45f, 24 * u, rgba(255, 255, 255, (int)(255 * a)), rgba(230, 234, 242, (int)(255 * a)), -1);
    }
    if (save_popup.frames > 0) {
        int age = kSavePopupFrames - save_popup.frames;
        float in = std::min(1.0f, age / 14.0f);
        in = 1 - (1 - in) * (1 - in) * (1 - in);              // ease out
        float a = std::min(1.0f, save_popup.frames / 30.0f);   // fade at the end
        auto al = [&](int v) { return (int)(v * a); };
        float pw = std::max(ui_text_width(save_popup.title, 26 * u), ui_text_width(save_popup.detail, 18 * u)) + 132 * u;
        float ph = 92 * u;
        float px = W - 40 * u - pw + (1 - in) * (pw + 60 * u), py = toast_top - ph;
        add(UiItem::RRECT, px, py, px + pw, py + ph, 16 * u, rgba(30, 33, 44, al(250)), rgba(14, 16, 22, al(250)));
        add(UiItem::RECT, px + 16 * u, py + ph - 7 * u, px + pw - 16 * u, py + ph - 4 * u, 0, rgba(255, 122, 24, al(255)),
            rgba(255, 122, 24, al(255)));
        // icon: an orange disc with a tick drawn in once the panel is in
        float cx = px + 46 * u, cy = py + ph * 0.5f - 2 * u, r = 24 * u;
        add(UiItem::DISC, cx, cy, 0, 0, r, rgba(255, 150, 50, al(255)), rgba(214, 86, 10, al(255)));
        float t = std::clamp((age - 10) / 12.0f, 0.0f, 1.0f);
        float ax = cx - 10 * u, ay = cy + 1 * u, bx = cx - 3 * u, by = cy + 8 * u, ex = cx + 11 * u, ey = cy - 8 * u;
        auto line = [&](float x0, float y0, float x1, float y1) {
            add(UiItem::LINE, x0, y0, x1, y1, 4.5f * u, rgba(255, 255, 255, al(255)), rgba(255, 255, 255, al(255)));
        };
        if (t > 0) {
            float t1 = std::min(1.0f, t / 0.35f);
            line(ax, ay, ax + (bx - ax) * t1, ay + (by - ay) * t1);
            if (t > 0.35f) {
                float t2 = (t - 0.35f) / 0.65f;
                line(bx, by, bx + (ex - bx) * t2, by + (ey - by) * t2);
            }
        }
        text(save_popup.title, px + 88 * u, py + 32 * u, 26 * u, rgba(255, 255, 255, al(255)), rgba(255, 214, 170, al(255)), -1);
        text(save_popup.detail, px + 88 * u, py + 63 * u, 18 * u, rgba(170, 176, 190, al(255)), rgba(150, 156, 170, al(255)), -1);
    }
    orig_panel_build(u, W, H);
}

void ui_save_popup(const std::string& title, const std::string& detail) {
    // a second save while it is still up just refreshes the hold
    bool showing = save_popup.frames > 30;
    int keep = showing ? save_popup.frames : 0;
    save_popup.title = title;
    save_popup.detail = detail;
    save_popup.frames = showing ? std::max(keep, kSavePopupFrames - 14) : kSavePopupFrames;
}

void ui_toast(const std::string& t) { toast = {t, 180}; }

void ui_toast_tick() {
    if (toast.frames > 0) toast.frames--;
    if (save_popup.frames > 0) save_popup.frames--;
}
