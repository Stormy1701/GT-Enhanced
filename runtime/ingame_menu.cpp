// Runtime overlay drawn over the game's picture: toasts, the autosave card,
// and the controller button glyphs other screens use. (The settings pop-up
// that used to open with Select / Esc is gone: every setting is on the
// game's Options screen, options_pages.cpp.)
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include "rt.h"
#include "ui.h"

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

}  // namespace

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
