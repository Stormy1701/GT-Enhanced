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

void add_stroke(const std::vector<float>& pts, bool closed, float w, uint32_t c, float feather = 1.0f) {
    UiItem it;
    it.kind = UiItem::STROKE;
    it.pts = pts;
    it.align = closed ? 1 : 0;
    it.r = w;
    it.outline = feather;
    it.c0 = c;
    it.c1 = c & 0x00FFFFFFu;
    g_ui.push_back(it);
}
void add_box(float x0, float y0, float x1, float y1, float w, uint32_t c) {
    add_stroke({x0, y0, x1, y0, x1, y1, x0, y1}, true, w, c, 0.8f);
}
void add_ring(float cx, float cy, float r, float w, uint32_t c) {
    constexpr int N = 40;
    std::vector<float> pts;
    pts.reserve(N * 2);
    for (int i = 0; i < N; i++) {
        float a = i * 6.2831853f / N;
        pts.push_back(cx + std::cos(a) * r);
        pts.push_back(cy + std::sin(a) * r);
    }
    add_stroke(pts, true, w, c, 0.9f);
}
float text_w_up(const std::string& s, float cap) {
    return ui_text_width_font(s, cap, 1);
}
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
    const uint32_t kAmber = rgba(224, 146, 0), kAmberHi = rgba(255, 186, 32), kRule = rgba(216, 216, 216),
                   kSilver = rgba(186, 186, 186), kMaroon = rgba(74, 20, 12, 245);
    add(UiItem::RECT, 0, 0, (float)W, (float)H, 0, rgba(0, 0, 0, 185), rgba(0, 0, 0, 185));
    const int count = orig_count();
    float pw = 840 * u, ph = (510 + (count - 4) * 58) * u;
    float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
    add(UiItem::RECT, px, py, px + pw, py + ph, 0, rgba(0, 0, 0, 252), rgba(0, 0, 0, 252));
    add_box(px, py, px + pw, py + ph, 2.2f * u, kAmber);
    text("GRAN TURISMO", px + 44 * u, py + 38 * u, 16 * u, kAmber, kAmber, -1);
    text(g_cfg.preservation_plus ? "PRESERVATION+" : "PRESERVATION MODE", px + 44 * u, py + 72 * u, 32 * u,
         rgba(255, 255, 255), rgba(255, 255, 255), -1);
    text(g_cfg.preservation_plus ? "The original game, races in HD, a few options. The game is paused."
                                 : "Every enhancement is off. The game is paused.",
         px + 44 * u, py + 108 * u, 18 * u, kSilver, kSilver, -1);
    add(UiItem::LINE, px + 36 * u, py + 132 * u, px + pw - 36 * u, py + 132 * u, 1.8f * u, kRule, kRule);
    for (int i = 0; i < count; i++) {
        float y = py + 174 * u + i * 58 * u;
        bool sel = i == orig.cur;
        if (sel) {
            add(UiItem::RECT, px + 36 * u, y - 24 * u, px + pw - 36 * u, y + 24 * u, 0, kMaroon, kMaroon);
            add_box(px + 36 * u, y - 24 * u, px + pw - 36 * u, y + 24 * u, 1.8f * u, kAmberHi);
            add(UiItem::RECT, px + 36 * u, y - 24 * u, px + 44 * u, y + 24 * u, 0, kAmberHi, kAmberHi);
        } else {
            add(UiItem::LINE, px + 36 * u, y + 27 * u, px + pw - 36 * u, y + 27 * u, 1.0f * u, rgba(58, 58, 58), rgba(58, 58, 58));
        }
        uint32_t tc = sel ? kAmberHi : rgba(232, 232, 232);
        text(orig_item(orig_kind(i)), px + 62 * u, y, 24 * u, tc, tc, -1);
        if (const OrigToggle* t = orig_toggle(orig_kind(i))) {
            bool on = *t->flag;
            float vx = px + pw - 60 * u;
            uint32_t vc = on ? kAmberHi : kSilver;
            if (sel) text(">", vx, y, 22 * u, kAmberHi, kAmberHi, 1);
            float vr = vx - (sel ? 28 * u : 0);
            text(on ? t->on : t->off, vr, y, 23 * u, vc, vc, 1);
            if (sel) text("<", vr - text_w_up(on ? t->on : t->off, 23 * u) - 16 * u, y, 22 * u, kAmberHi, kAmberHi, 1);
        }
    }
    const std::string help = orig.note.empty() ? std::string(orig_help(orig_kind(orig.cur))) : orig.note;
    const float help_cap = 18 * u, help_w = pw - 88 * u, help_lh = 26 * u;
    std::vector<std::string> lines;
    std::string line;
    size_t pos = 0;
    while (pos < help.size()) {
        size_t sp = help.find(' ', pos);
        std::string word = help.substr(pos, sp == std::string::npos ? std::string::npos : sp - pos);
        pos = sp == std::string::npos ? help.size() : sp + 1;
        std::string trial = line.empty() ? word : line + " " + word;
        if (!line.empty() && text_w_up(trial, help_cap) > help_w) {
            lines.push_back(line);
            line = word;
        } else {
            line = trial;
        }
    }
    if (!line.empty()) lines.push_back(line);
    add(UiItem::LINE, px + 36 * u, py + ph - 114 * u, px + pw - 36 * u, py + ph - 114 * u, 1.5f * u, rgba(90, 90, 90), rgba(90, 90, 90));
    float hy = py + ph - 82 * u - (float)(lines.empty() ? 0 : lines.size() - 1) * help_lh;
    for (const std::string& l : lines) {
        uint32_t hc = orig.note.empty() ? kSilver : rgba(240, 90, 80);
        text(l, px + 44 * u, hy, help_cap, hc, hc, -1);
        hy += help_lh;
    }
    float gx = px + pw - 44 * u, gy = py + ph - 32 * u, r = 14 * u;
    auto prompt = [&](int which, const char* label) {
        std::string up = label;
        for (char& ch : up) if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        float tw = text_w_up(up, 17 * u);
        gx -= tw;
        text(up, gx, gy, 17 * u, kSilver, kSilver, -1);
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
    const uint32_t kAmber = rgba(224, 146, 0), kAmberHi = rgba(255, 186, 32), kInk = rgba(216, 216, 216), kGrey = rgba(126, 126, 126);
    add(UiItem::DISC, cx, cy, 0, 0, r, rgba(0, 0, 0), rgba(0, 0, 0));
    add_ring(cx, cy, r, std::max(1.5f, r * 0.14f), which == 0 ? kAmber : kGrey);
    if (style == 1) {
        uint32_t tc = which == 0 ? kAmberHi : kInk;
        text(which == 0 ? "A" : "B", cx, cy, r * 0.92f, tc, tc, 0);
    } else {
        if (which == 0) {
            float d = r * 0.38f;
            add(UiItem::LINE, cx - d, cy - d, cx + d, cy + d, r * 0.19f, kAmberHi, kAmberHi);
            add(UiItem::LINE, cx - d, cy + d, cx + d, cy - d, r * 0.19f, kAmberHi, kAmberHi);
        } else {
            add_ring(cx, cy, r * 0.44f, std::max(1.3f, r * 0.15f), kInk);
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
        float tw = text_w_up(toast.text, 21 * u) + 56 * u, th = 52 * u;
        float tx = W - tw - 40 * u, ty = H - th - 40 * u;
        toast_top = std::min(toast_top, ty - 16 * u);
        add(UiItem::RECT, tx, ty, tx + tw, ty + th, 0, rgba(0, 0, 0, (int)(242 * a)), rgba(0, 0, 0, (int)(242 * a)));
        add_box(tx, ty, tx + tw, ty + th, 1.8f * u, rgba(224, 146, 0, (int)(255 * a)));
        add(UiItem::RECT, tx, ty, tx + 6 * u, ty + th, 0, rgba(224, 146, 0, (int)(255 * a)), rgba(224, 146, 0, (int)(255 * a)));
        text(toast.text, tx + 26 * u, ty + th * 0.5f, 21 * u, rgba(255, 255, 255, (int)(255 * a)), rgba(232, 232, 232, (int)(255 * a)), -1);
    }
    if (save_popup.frames > 0) {
        int age = kSavePopupFrames - save_popup.frames;
        float in = std::min(1.0f, age / 14.0f);
        in = 1 - (1 - in) * (1 - in) * (1 - in);
        float a = std::min(1.0f, save_popup.frames / 30.0f);
        auto al = [&](int v) { return (int)(v * a); };
        float pw = std::max(text_w_up(save_popup.title, 23 * u), text_w_up(save_popup.detail, 17 * u)) + 128 * u;
        float ph = 88 * u;
        float px = W - 40 * u - pw + (1 - in) * (pw + 60 * u), py = toast_top - ph;
        add(UiItem::RECT, px, py, px + pw, py + ph, 0, rgba(0, 0, 0, al(248)), rgba(0, 0, 0, al(248)));
        add_box(px, py, px + pw, py + ph, 1.8f * u, rgba(224, 146, 0, al(255)));
        add(UiItem::RECT, px, py, px + 6 * u, py + ph, 0, rgba(224, 146, 0, al(255)), rgba(224, 146, 0, al(255)));
        float cx = px + 46 * u, cy = py + ph * 0.5f, r = 22 * u;
        add_ring(cx, cy, r, 2.2f * u, rgba(224, 146, 0, al(255)));
        float t = std::clamp((age - 10) / 12.0f, 0.0f, 1.0f);
        float ax = cx - 9 * u, ay = cy + 1 * u, bx = cx - 2 * u, by = cy + 8 * u, ex = cx + 10 * u, ey = cy - 7 * u;
        auto line = [&](float x0, float y0, float x1, float y1) {
            add(UiItem::LINE, x0, y0, x1, y1, 3.6f * u, rgba(255, 186, 32, al(255)), rgba(255, 186, 32, al(255)));
        };
        if (t > 0) {
            float t1 = std::min(1.0f, t / 0.35f);
            line(ax, ay, ax + (bx - ax) * t1, ay + (by - ay) * t1);
            if (t > 0.35f) {
                float t2 = (t - 0.35f) / 0.65f;
                line(bx, by, bx + (ex - bx) * t2, by + (ey - by) * t2);
            }
        }
        text(save_popup.title, px + 84 * u, py + 31 * u, 23 * u, rgba(255, 255, 255, al(255)), rgba(255, 255, 255, al(255)), -1);
        text(save_popup.detail, px + 84 * u, py + 60 * u, 17 * u, rgba(186, 186, 186, al(255)), rgba(186, 186, 186, al(255)), -1);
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
