// Startup launcher: pick the disc image and the main settings (written back to
// gtrecomp.ini), then boot. A custom-drawn Direct2D window: header with the
// game's status and version, a tab strip (Game / Video / System), card
// sections, a status line and the Play button. Mouse, keyboard (arrows, Tab,
// Enter, Esc, Ctrl+Tab) and controller (D-pad / stick, A, B, LB / RB, Start)
// all work; a .cue file dropped on the window is taken as the disc image.
// Ported from the Destruction Derby 2 Enhanced launcher (without its updater).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <wincodec.h>
#include <xinput.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "rt.h"
#include "gtversion.h"
#include "pad_hid.h"
#include "wheel.h"

std::string config_str(const char* key, const char* def);
int config_int(const char* key, int def);
bool config_set(const std::string& path, const std::string& section, const std::string& key, const std::string& value);
std::string config_default(const std::string& key);
void config_set_mem(const std::string& key, const std::string& value);
std::string input_key_name(int vk);
std::string find_disc();

namespace {

// ------------------------------------------------------------------ theme
namespace C {
const UINT32 BG = 0x0f131a, HEAD_A = 0x1e2635, HEAD_B = 0x141a24, HEAD_R = 0x0d1118, CARD = 0x161c26,
             CARD_EDGE = 0x2a3446, RULE = 0x232b39, TEXT = 0xd5dbe5, DIM = 0x8892a5, LIT = 0xffffff, OFF = 0x566074,
             EDGE = 0x7cb6ec, ACCENT = 0xf87800, PRIME = 0x1d5fc4, PRIME_HI = 0x2f74dc, PRIME_LO = 0x174c9c,
             GOOD = 0x6cc04f, GOOD_WASH = 0x1a271c, GOOD_EDGE = 0x4b8f33, BAD = 0xe8645a, BAD_WASH = 0x2c1a1d,
             BAD_EDGE = 0x8f3b33, WARN = 0xe8b04a, WARN_WASH = 0x2b2516, WARN_EDGE = 0x8a6a28, CTRL = 0x1f2735,
             CTRL_HOVER = 0x28334a, CTRL_EDGE = 0x36425a, CTRL_PRESS = 0x18202c, PANEL = 0x151a23;
}

constexpr float W = 800, H = 850;
constexpr float HEADER_H = 108, TABS_Y = 116, TABS_H = 38, PAGE_Y = 168;
constexpr float CARD_X = 24, CARD_R = W - 24, LABEL_X = 48, CTRL_X = 404, CTRL_R = W - 48, ROW_H = 41;
constexpr float BAR_Y = H - 120, PILL_T = H - 102, PILL_B = H - 68, PLAY_T = H - 58, PLAY_B = H - 12;
constexpr float BIND_ROW = 22.5f;   // Controls page: action rows and their three cells
constexpr float BIND_X[3] = {196, 388, 572}, BIND_W[3] = {184, 176, 180};

enum Id {
    ID_NONE, ID_TAB0, ID_TAB1, ID_TAB2, ID_TAB3, ID_TAB4, ID_BROWSE, ID_FIND, ID_CONTROLLER, ID_SHOW, ID_EDIT_CONTROLS,
    ID_RES, ID_DISPLAY, ID_WIDESCREEN, ID_HUD, ID_DRAW, ID_PGXP, ID_FILTER, ID_HUD_STYLE, ID_CAR_DETAIL, ID_MENU_AA,
    ID_UNLOCK_TRACKS, ID_EXTRA_COURSES, ID_SMART_AI, ID_STABLE_BRAKING, ID_OPEN_PITS, ID_OPEN_FOLDER, ID_OPEN_INI, ID_ABOUT, ID_PLAY,
    ID_RESET_BINDS, ID_STEER_LOCK, ID_PEDALS, ID_PUSH_L, ID_PUSH_R, ID_FFB_DIR,
    ID_SLIDER = 500,   // + slider index
    ID_BIND = 1000,    // + action * 3 + column
};
enum Page { PG_GAME, PG_VIDEO, PG_CONTROLS, PG_WHEEL, PG_SYSTEM, PG_COUNT, PG_ALL = -1 };
enum Kind { K_TAB, K_BUTTON, K_PLAY, K_TOGGLE, K_CHOICE, K_LINK, K_BIND, K_SLIDER };

struct Widget {
    Kind kind;
    int id;
    int page;
    D2D1_RECT_F r;
    std::wstring text;
    std::vector<std::wstring> opts;
    int val = 0;
    bool enabled = true;
    int vmax = 100;   // K_SLIDER: 0..vmax in steps of 5
};
struct Card { int page; D2D1_RECT_F r; std::wstring title; };
struct Row { int page; float y; std::wstring label, hint; int id; };

struct Res { const wchar_t* name; int w, h; };
const Res kRes[] = {
    {L"Native (320 x 240)", 320, 240},   {L"2x (640 x 480)", 640, 480},       {L"720p (1280 x 720)", 1280, 720},
    {L"1080p (1920 x 1080)", 1920, 1080}, {L"1440p (2560 x 1440)", 2560, 1440}, {L"4K (3840 x 2160)", 3840, 2160},
};

// ------------------------------------------------------------------ state
std::string g_ini;
HWND wnd;
bool play;
float scale = 1;
int page = PG_GAME;
std::vector<Widget> ws;
std::vector<Card> cards;
std::vector<Row> rows;
int hover = -1, pressed = -1, focus = -1;
bool kb_nav;   // focus ring shown only after keyboard / controller use
struct { int w = -1, hl = 0; D2D1_RECT_F r{}; } dd;  // open choice list

std::string disc;
enum DiscState { DISC_OK, DISC_NONE, DISC_BAD } disc_state;
std::wstring disc_msg, disc_detail;
D2D1_RECT_F disc_box;
D2D1_RECT_F wheel_box;   // the Wheel page's live status
int slider_drag = -1;    // widget index being dragged

std::wstring flash;     // one-off status message
UINT32 flash_tone;

// ------------------------------------------------------------------ Direct2D
ID2D1Factory* d2f;
IDWriteFactory* dwf;
IWICImagingFactory* wic;
ID2D1RenderTarget* rt;   // the window's, or a bitmap's for GT_LAUNCHER_SHOT
ID2D1SolidColorBrush* br;
ID2D1Bitmap* icon_bmp;
IDWriteTextFormat *f_title, *f_sub, *f_state, *f_ver, *f_tab, *f_card, *f_body, *f_bodyb, *f_hint, *f_btn, *f_play,
    *f_link;

template <class T> void release(T*& p) { if (p) p->Release(), p = nullptr; }

std::wstring widen(const std::string& s, UINT cp = CP_ACP) {
    std::wstring w(MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}

D2D1_COLOR_F col(UINT32 c, float a = 1) { return D2D1::ColorF(c, a); }
ID2D1SolidColorBrush* B(UINT32 c, float a = 1) { br->SetColor(col(c, a)); return br; }
D2D1_RECT_F Rf(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }
bool inside(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

IDWriteTextFormat* make_font(const wchar_t* fam, float size, DWRITE_FONT_WEIGHT w, bool italic) {
    IDWriteTextFormat* f = nullptr;
    dwf->CreateTextFormat(fam, nullptr, w, italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                          DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f);
    IDWriteInlineObject* ell = nullptr;
    dwf->CreateEllipsisTrimmingSign(f, &ell);
    DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    f->SetTrimming(&tr, ell);
    if (ell) ell->Release();
    return f;
}

enum Align { LEFT, CENTER, RIGHT };
void text(const std::wstring& s, IDWriteTextFormat* f, D2D1_RECT_F r, UINT32 c, Align a = LEFT, bool wrap = false,
          float alpha = 1) {
    f->SetTextAlignment(a == LEFT ? DWRITE_TEXT_ALIGNMENT_LEADING
                        : a == CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
    f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, B(c, alpha), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
float text_width(const std::wstring& s, IDWriteTextFormat* f) {
    IDWriteTextLayout* l = nullptr;
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (FAILED(dwf->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, 4000, 100, &l))) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.widthIncludingTrailingWhitespace;
}

void round_rect(D2D1_RECT_F r, float rad, UINT32 fill, UINT32 edge = 0, float ew = 1, float fa = 1) {
    D2D1_ROUNDED_RECT rr{r, rad, rad};
    rt->FillRoundedRectangle(rr, B(fill, fa));
    if (edge) {
        D2D1_ROUNDED_RECT e{Rf(r.left + ew / 2, r.top + ew / 2, r.right - ew / 2, r.bottom - ew / 2), rad, rad};
        rt->DrawRoundedRectangle(e, B(edge), ew);
    }
}
ID2D1PathGeometry* poly(const D2D1_POINT_2F* p, int n) {
    ID2D1PathGeometry* g = nullptr;
    ID2D1GeometrySink* s = nullptr;
    d2f->CreatePathGeometry(&g);
    g->Open(&s);
    s->BeginFigure(p[0], D2D1_FIGURE_BEGIN_FILLED);
    s->AddLines(p + 1, n - 1);
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    s->Release();
    return g;
}
void fill_poly(std::initializer_list<D2D1_POINT_2F> pts, ID2D1Brush* b) {
    ID2D1PathGeometry* g = poly(pts.begin(), (int)pts.size());
    rt->FillGeometry(g, b);
    g->Release();
}
ID2D1LinearGradientBrush* gradient(D2D1_POINT_2F a, D2D1_POINT_2F b, UINT32 c0, UINT32 c1, float a0 = 1, float a1 = 1) {
    D2D1_GRADIENT_STOP st[2] = {{0, col(c0, a0)}, {1, col(c1, a1)}};
    ID2D1GradientStopCollection* sc = nullptr;
    rt->CreateGradientStopCollection(st, 2, &sc);
    ID2D1LinearGradientBrush* g = nullptr;
    rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(a, b), sc, &g);
    sc->Release();
    return g;
}
void check_mark(float x, float y, float s, UINT32 c, float w = 2.4f) {
    rt->DrawLine({x, y + s * 0.55f}, {x + s * 0.38f, y + s * 0.9f}, B(c), w);
    rt->DrawLine({x + s * 0.38f, y + s * 0.9f}, {x + s, y + s * 0.12f}, B(c), w);
}
void cross_mark(float x, float y, float s, UINT32 c) {
    rt->DrawLine({x, y}, {x + s, y + s}, B(c), 2.4f);
    rt->DrawLine({x + s, y}, {x, y + s}, B(c), 2.4f);
}
void chevron(float x, float y, float s, UINT32 c, bool up = false) {
    float d = up ? -1 : 1, cy = y + (up ? s * 0.25f : -s * 0.25f);
    rt->DrawLine({x - s, cy}, {x, cy + d * s * 0.5f}, B(c), 1.8f);
    rt->DrawLine({x, cy + d * s * 0.5f}, {x + s, cy}, B(c), 1.8f);
}

void make_icon_bitmap() {
    if (icon_bmp || !wic) return;
    HICON hi = (HICON)LoadImageW(GetModuleHandle(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, 0);
    if (!hi) return;
    IWICBitmap* wb = nullptr;
    IWICFormatConverter* cv = nullptr;
    if (SUCCEEDED(wic->CreateBitmapFromHICON(hi, &wb)) && SUCCEEDED(wic->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(wb, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                 WICBitmapPaletteTypeCustom)))
        rt->CreateBitmapFromWicBitmap(cv, nullptr, &icon_bmp);
    release(cv);
    release(wb);
    DestroyIcon(hi);
}

bool make_target() {
    if (rt) return true;
    RECT rc;
    GetClientRect(wnd, &rc);
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties();
    p.dpiX = p.dpiY = 96.0f * scale;
    ID2D1HwndRenderTarget* h = nullptr;
    if (FAILED(d2f->CreateHwndRenderTarget(p, D2D1::HwndRenderTargetProperties(wnd, D2D1::SizeU(rc.right, rc.bottom)), &h)))
        return false;
    rt = h;
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->CreateSolidColorBrush(col(C::TEXT), &br);
    make_icon_bitmap();
    return true;
}
void drop_target() {
    release(icon_bmp);
    release(br);
    release(rt);
}

// ------------------------------------------------------------------ model
Widget* find(int id) {
    for (Widget& w : ws)
        if (w.id == id) return &w;
    return nullptr;
}
int val(int id) { Widget* w = find(id); return w ? w->val : 0; }
bool visible(const Widget& w) { return w.page == PG_ALL || w.page == page; }
bool usable(const Widget& w) { return visible(w) && w.enabled; }
void redraw() { InvalidateRect(wnd, nullptr, FALSE); }

bool exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// The .cue must exist and every file it lists must be beside it.
void check_disc() {
    disc_detail = widen(disc);
    if (disc.empty()) {
        disc_state = DISC_NONE;
        disc_msg = L"Choose your disc image to begin.";
        disc_detail = L"The .cue file of Gran Turismo (USA, Rev 1), or drop it on this window.";
        return;
    }
    FILE* f = fopen(disc.c_str(), "rb");
    if (!f) {
        disc_state = DISC_BAD;
        disc_msg = L"The disc image is not where it was.";
        return;
    }
    std::string dir = disc.substr(0, disc.find_last_of("\\/") + 1), missing;
    int files = 0;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t' || *p == '\xEF' || *p == '\xBB' || *p == '\xBF') p++;
        if (_strnicmp(p, "FILE", 4) || (p[4] != ' ' && p[4] != '\t')) continue;
        p += 5;
        while (*p == ' ' || *p == '\t') p++;
        std::string name;
        if (*p == '"') {
            char* e = strchr(p + 1, '"');
            if (!e) continue;
            name.assign(p + 1, e);
        } else {
            char* e = p;
            while (*e && *e != ' ' && *e != '\t' && *e != '\r' && *e != '\n') e++;
            name.assign(p, e);
        }
        files++;
        std::string full = (name.size() > 1 && name[1] == ':') ? name : dir + name;
        if (missing.empty() && !exists(full)) missing = name;
    }
    fclose(f);
    if (!files) {
        disc_state = DISC_BAD;
        disc_msg = L"This file is not a disc image's .cue sheet.";
    } else if (!missing.empty()) {
        disc_state = DISC_BAD;
        disc_msg = L"Part of the disc image is missing: " + widen(missing);
    } else {
        disc_state = DISC_OK;
        disc_msg = L"Your disc image is ready. No disc is needed in the drive.";
    }
}

void set_disc(const std::string& p) {
    disc = p;
    check_disc();
    if (Widget* w = find(ID_PLAY)) w->enabled = disc_state == DISC_OK;
    redraw();
}

void browse() {
    char path[MAX_PATH] = {};
    snprintf(path, sizeof path, "%s", disc.c_str());
    OPENFILENAMEA o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = wnd;
    o.lpstrFilter = "Disc image (*.cue)\0*.cue\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = "Choose your Gran Turismo (USA) disc image";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&o)) set_disc(path);
}

// ------------------------------------------------------------------ controls model
//
// Each action keeps its [input] binding ("pad.a|key.Z|wheel.b0"); the
// Controls page shows its alternatives in three columns by source and a
// capture replaces one column's. The analogue actions' wheel column is the
// [wheel] axis instead (steering and pedals are read with their own
// calibration).
enum ActKind { ACT_BUTTON, ACT_STEER, ACT_GAS, ACT_BRAKE };
struct Act { const char* key; const wchar_t* label; ActKind kind; };
const Act kActs[] = {
    {"steer", L"Steering", ACT_STEER},     {"gas", L"Gas", ACT_GAS},             {"brake", L"Brake", ACT_BRAKE},
    {"d_cross", L"Cross", ACT_BUTTON},     {"d_square", L"Square", ACT_BUTTON},  {"d_circle", L"Circle", ACT_BUTTON},
    {"d_triangle", L"Triangle", ACT_BUTTON}, {"d_l1", L"L1", ACT_BUTTON},        {"d_r1", L"R1", ACT_BUTTON},
    {"d_l2", L"L2", ACT_BUTTON},           {"d_r2", L"R2", ACT_BUTTON},          {"d_l3", L"L3", ACT_BUTTON},
    {"d_r3", L"R3", ACT_BUTTON},           {"d_up", L"Up", ACT_BUTTON},          {"d_down", L"Down", ACT_BUTTON},
    {"d_left", L"Left", ACT_BUTTON},       {"d_right", L"Right", ACT_BUTTON},    {"d_start", L"Start", ACT_BUTTON},
    {"d_select", L"Select", ACT_BUTTON},
};
constexpr int NACT = (int)(sizeof kActs / sizeof kActs[0]);
const char* const kAxisKey[4] = {nullptr, "wheel.steer_axis", "wheel.gas_axis", "wheel.brake_axis"};
std::string bind_spec[NACT];
std::string wheel_axis[4];
bool binds_dirty;

struct FfbSlider { const char* key; const wchar_t* label; int def, max; };
const FfbSlider kSliders[] = {
    {"wheel.ffb", L"Overall", 100, 200},           {"wheel.self_align", L"Tyre pull", 100, 200},
    {"wheel.collisions", L"Collisions", 100, 200}, {"wheel.road_feel", L"Road feel", 100, 200},
    {"wheel.spring", L"Centring", 100, 200},       {"wheel.damper", L"Damping", 100, 200},
    {"wheel.friction", L"Friction", 100, 200},     {"wheel.min_force", L"Minimum force", 0, 50},
};
constexpr int NSLIDER = 8;
const int kLocks[] = {0, 180, 270, 360, 450, 540, 720};

WheelState wstate;   // live, polled on the timer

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

std::wstring source_label(const std::string& a) {
    static const struct { const char* n; const wchar_t* l; } pad[] = {
        {"a", L"A"}, {"b", L"B"}, {"x", L"X"}, {"y", L"Y"}, {"lb", L"LB"}, {"rb", L"RB"}, {"lt", L"LT"}, {"rt", L"RT"},
        {"back", L"View"}, {"start", L"Menu"}, {"ls", L"L-stick click"}, {"rs", L"R-stick click"},
        {"dpup", L"D-pad ↑"}, {"dpdown", L"D-pad ↓"}, {"dpleft", L"D-pad ←"}, {"dpright", L"D-pad →"},
        {"lx", L"L stick ↔"}, {"ly", L"L stick ↕"}, {"rx", L"R stick ↔"}, {"ry", L"R stick ↕"},
        {"lx-", L"L stick ←"}, {"lx+", L"L stick →"}, {"ly+", L"L stick ↑"}, {"ly-", L"L stick ↓"},
        {"rx-", L"R stick ←"}, {"rx+", L"R stick →"}, {"ry+", L"R stick ↑"}, {"ry-", L"R stick ↓"}};
    if (a.rfind("pad.", 0) == 0) {
        for (auto& p : pad)
            if (a.compare(4, std::string::npos, p.n) == 0) return p.l;
        return widen(a.substr(4));
    }
    if (a.rfind("key.", 0) == 0) {
        std::string k = a.substr(4);
        if (k == "UP") return L"↑";
        if (k == "DOWN") return L"↓";
        if (k == "LEFT") return L"←";
        if (k == "RIGHT") return L"→";
        if (k.rfind("NUM", 0) == 0 && k.size() > 3) return L"Num " + widen(k.substr(3));
        std::wstring w = widen(k);
        for (size_t i = 1; i < w.size(); i++) w[i] = (wchar_t)towlower(w[i]);
        return w;
    }
    if (a.rfind("wheel.", 0) == 0) {
        std::string n = a.substr(6);
        if (n.size() > 1 && n[0] == 'b' && isdigit((unsigned char)n[1])) return L"Button " + std::to_wstring(atoi(n.c_str() + 1) + 1);
        if (n == "hat_up") return L"Hat ↑";
        if (n == "hat_down") return L"Hat ↓";
        if (n == "hat_left") return L"Hat ←";
        if (n == "hat_right") return L"Hat →";
        std::wstring s = widen(n);
        wchar_t sign = 0;
        if (!s.empty() && (s.back() == L'+' || s.back() == L'-')) sign = s.back(), s.pop_back();
        if (s == L"s0" || s == L"s1") s = L"Slider " + std::wstring(1, s[1] + 1);
        else { for (auto& ch : s) ch = (wchar_t)towupper(ch); s += L" axis"; }
        if (sign) s += L" " + std::wstring(1, sign);
        return s;
    }
    return widen(a);
}

std::wstring wheel_axis_label(const std::string& ax) {
    if (ax.empty() || ax == "none") return L"";
    return source_label("wheel." + ax);
}

// The text of one cell ("" = not set).
std::wstring bind_text(int act, int col) {
    if (col == 2 && kActs[act].kind != ACT_BUTTON) return wheel_axis_label(wheel_axis[kActs[act].kind]);
    std::wstring s;
    for (const std::string& a : split_alts(bind_spec[act]))
        if (alt_column(a) == col) s += (s.empty() ? L"" : L" / ") + source_label(a);
    return s;
}

bool bind_cell_used(int act, int col) { return !(col == 1 && kActs[act].kind == ACT_STEER); }

void load_binds() {
    for (int i = 0; i < NACT; i++) bind_spec[i] = config_str((std::string("input.") + kActs[i].key).c_str(), "");
    wheel_axis[ACT_STEER] = config_str("wheel.steer_axis", "x");
    wheel_axis[ACT_GAS] = config_str("wheel.gas_axis", "y");
    wheel_axis[ACT_BRAKE] = config_str("wheel.brake_axis", "rz");
    // Older files bound wheel buttons to pad buttons ([wheel] button_<n> = a):
    // they become wheel.b<n> on whatever uses that pad button.
    binds_dirty = false;
    for (int n = 0; n < 64; n++) {
        std::string v = config_str(("wheel.button_" + std::to_string(n)).c_str(), "");
        if (v.empty()) continue;
        binds_dirty = true;
        std::string w = "wheel.b" + std::to_string(n);
        for (int i = 0; i < NACT; i++) {
            if (kActs[i].kind != ACT_BUTTON) continue;
            auto alts = split_alts(bind_spec[i]);
            if (std::find(alts.begin(), alts.end(), "pad." + v) != alts.end() &&
                std::find(alts.begin(), alts.end(), w) == alts.end()) {
                alts.push_back(w);
                bind_spec[i] = join_alts(alts);
            }
        }
    }
    // the hat moved the d-pad before it had bindings of its own
    if (binds_dirty)
        for (const char* d : {"up", "down", "left", "right"})
            for (int i = 0; i < NACT; i++)
                if (bind_spec[i].find(std::string("pad.dp") + d) != std::string::npos &&
                    bind_spec[i].find(std::string("wheel.hat_") + d) == std::string::npos)
                    bind_spec[i] += std::string("|wheel.hat_") + d;
}

void save_binds() {
    if (!binds_dirty) return;
    for (int i = 0; i < NACT; i++) config_set(g_ini, "input", kActs[i].key, bind_spec[i]);
    config_set(g_ini, "wheel", "steer_axis", wheel_axis[ACT_STEER]);
    config_set(g_ini, "wheel", "gas_axis", wheel_axis[ACT_GAS]);
    config_set(g_ini, "wheel", "brake_axis", wheel_axis[ACT_BRAKE]);
    for (int n = 0; n < 64; n++)
        if (!config_str(("wheel.button_" + std::to_string(n)).c_str(), "").empty())
            config_set(g_ini, "wheel", "button_" + std::to_string(n), "");
    binds_dirty = false;
}

void reset_binds() {
    for (int i = 0; i < NACT; i++) bind_spec[i] = config_default(std::string("input.") + kActs[i].key);
    for (int k = 1; k < 4; k++) wheel_axis[k] = config_default(kAxisKey[k]);
    for (int n = 0; n < 64; n++)   // legacy wheel buttons are cleared on save
        if (!config_str(("wheel.button_" + std::to_string(n)).c_str(), "").empty())
            config_set_mem("wheel.button_" + std::to_string(n), "");
    binds_dirty = true;
}

void clear_bind(int act, int col) {
    if (col == 2 && kActs[act].kind != ACT_BUTTON) {
        wheel_axis[kActs[act].kind] = "none";
    } else {
        auto alts = split_alts(bind_spec[act]);
        alts.erase(std::remove_if(alts.begin(), alts.end(), [&](const std::string& a) { return alt_column(a) == col; }),
                   alts.end());
        bind_spec[act] = join_alts(alts);
    }
    binds_dirty = true;
}

// A new source for one cell. Buttons move: the source leaves any other
// button action that had it. Returns the label of the action it left.
std::wstring set_bind(int act, int col, const std::string& src) {
    std::wstring moved;
    if (col == 2 && kActs[act].kind != ACT_BUTTON) {
        wheel_axis[kActs[act].kind] = src.substr(6);   // "wheel.<axis>"
        if (kActs[act].kind != ACT_STEER) {   // the pedal's rest end is found again
            config_set_mem(kActs[act].kind == ACT_GAS ? "wheel.gas_pedal" : "wheel.brake_pedal", "");
        }
    } else {
        auto alts = split_alts(bind_spec[act]);
        alts.erase(std::remove_if(alts.begin(), alts.end(), [&](const std::string& a) { return alt_column(a) == col; }),
                   alts.end());
        alts.push_back(src);
        bind_spec[act] = join_alts(alts);
        if (kActs[act].kind == ACT_BUTTON)
            for (int i = 0; i < NACT; i++) {
                if (i == act || kActs[i].kind != ACT_BUTTON) continue;
                auto o = split_alts(bind_spec[i]);
                auto it = std::find(o.begin(), o.end(), src);
                if (it == o.end()) continue;
                o.erase(it);
                bind_spec[i] = join_alts(o);
                moved = kActs[i].label;
            }
    }
    binds_dirty = true;
    return moved;
}

// ------------------------------------------------------------------ capture
struct Capture {
    int act = -1, col = 0;
    DWORD t0 = 0;
    WORD xprev[4] = {};
    BYTE ltprev[4] = {}, rtprev[4] = {};
    bool xok[4] = {};
    uint32_t hprev = 0;
    float hlt = 0, hrt = 0;
    uint64_t wprev = 0;
    int povprev = -1;
    float wbase[8] = {};
} cap;
constexpr DWORD CAPTURE_MS = 6000;

void start_capture(int act, int col);
void finish_capture(const std::string& src);
void poll_capture();

void save() {
    auto set = [](const char* sec, const char* key, const std::string& v) { config_set(g_ini, sec, key, v); };
    auto b = [](int v) { return std::string(v ? "1" : "0"); };
    save_binds();
    for (int i = 0; i < NSLIDER; i++)
        if (Widget* w = find(ID_SLIDER + i)) {
            std::string k = kSliders[i].key;
            set("wheel", k.substr(6).c_str(), std::to_string(w->val));
        }
    if (Widget* w = find(ID_STEER_LOCK)) set("wheel", "steer_lock", std::to_string(kLocks[std::clamp(w->val, 0, 6)]));
    if (Widget* w = find(ID_PEDALS)) set("wheel", "pedals", w->val == 1 ? "inverted" : w->val == 2 ? "normal" : "auto");
    if (Widget* w = find(ID_FFB_DIR)) set("wheel", "ffb_invert", b(w->val));
    set("game", "disc", disc);
    const Res& r = kRes[std::clamp(val(ID_RES), 0, 5)];
    set("video", "render_width", std::to_string(r.w));
    set("video", "render_height", std::to_string(r.h));
    set("video", "fullscreen", b(val(ID_DISPLAY) == 1));
    set("video", "widescreen", b(val(ID_WIDESCREEN)));
    set("video", "hud", std::to_string(val(ID_HUD)));
    set("video", "hud_style", std::to_string(val(ID_HUD_STYLE)));
    set("video", "pgxp", b(val(ID_PGXP)));
    set("video", "texture_filter", b(val(ID_FILTER)));
    {   // on keeps a factor set in the ini (3, 4); off = 0
        int cur = config_int("video.menu_ssaa", 2);
        set("video", "menu_ssaa", std::to_string(val(ID_MENU_AA) ? (cur > 0 ? cur : 2) : 0));
    }
    set("video", "full_track", b(val(ID_DRAW)));
    set("video", "full_detail_cars", b(val(ID_CAR_DETAIL)));
    set("input", "controller", val(ID_CONTROLLER) == 1 ? "digital" : "dualshock");
    set("launcher", "show", b(val(ID_SHOW)));
    set("game", "unlock_all", b(val(ID_UNLOCK_TRACKS)));
    set("dev", "unlock_all_tracks", "0");
    set("game", "arcade_extra_courses", b(val(ID_EXTRA_COURSES)));
    set("game", "smart_ai", b(val(ID_SMART_AI)));
    set("game", "stable_braking", b(val(ID_STABLE_BRAKING)));
    set("game", "open_pits", b(val(ID_OPEN_PITS)));
}

// ------------------------------------------------------------------ layout
Widget& add(Kind k, int id, int pg, D2D1_RECT_F r, const std::wstring& t, int v = 0) {
    ws.push_back({k, id, pg, r, t, {}, v});
    return ws.back();
}
float card(int pg, float y, const wchar_t* title) {
    cards.push_back({pg, Rf(CARD_X, y, CARD_R, y), title});
    return y + 46;
}
float card_end(float y) {
    cards.back().r.bottom = y + 10;
    return y + 22;
}
float row_toggle(int pg, float y, int id, const wchar_t* label, const wchar_t* hint, bool on) {
    rows.push_back({pg, y, label, hint ? hint : L"", id});
    add(K_TOGGLE, id, pg, Rf(CARD_X + 10, y + 2, CARD_R - 10, y + ROW_H - 2), label, on);
    return y + ROW_H;
}
float row_choice(int pg, float y, int id, const wchar_t* label, const wchar_t* hint,
                 std::initializer_list<const wchar_t*> opts, int v) {
    rows.push_back({pg, y, label, hint ? hint : L"", id});
    Widget& w = add(K_CHOICE, id, pg, Rf(CTRL_X, y + 5, CTRL_R, y + ROW_H - 5), L"", v);
    for (auto o : opts) w.opts.push_back(o);
    w.val = std::clamp(v, 0, (int)w.opts.size() - 1);
    return y + ROW_H;
}
float row_button(int pg, float y, int id, const wchar_t* label, const wchar_t* hint, const wchar_t* btn) {
    rows.push_back({pg, y, label, hint ? hint : L"", id});
    add(K_BUTTON, id, pg, Rf(CTRL_X, y + 5, CTRL_X + 210, y + ROW_H - 5), btn);
    return y + ROW_H;
}

void build() {
    // current settings
    disc = config_str("game.disc", "");
    if (disc.size() >= 2 && disc.front() == '"' && disc.back() == '"') disc = disc.substr(1, disc.size() - 2);
    if (disc.empty()) disc = find_disc();
    check_disc();
    int rw = config_int("video.render_width", 2560), rh = config_int("video.render_height", 1440), res = 4;
    for (int i = 0; i < 6; i++)
        if (kRes[i].w == rw && kRes[i].h == rh) res = i;

    // tabs
    const wchar_t* tabs[] = {L"GAME", L"VIDEO", L"CONTROLS", L"WHEEL", L"SYSTEM"};
    float tx = CARD_X;
    for (int i = 0; i < PG_COUNT; i++) {
        float tw = text_width(tabs[i], f_tab) + 36;
        add(K_TAB, ID_TAB0 + i, PG_ALL, Rf(tx, TABS_Y, tx + tw, TABS_Y + TABS_H), tabs[i]);
        tx += tw + 4;
    }

    // ---- Game
    float y = card(PG_GAME, PAGE_Y, L"YOUR GAME DISC");
    disc_box = Rf(LABEL_X, y, CTRL_R, y + 92);
    add(K_BUTTON, ID_BROWSE, PG_GAME, Rf(CTRL_R - 180, y + 10, CTRL_R - 14, y + 42), L"Choose image...");
    add(K_BUTTON, ID_FIND, PG_GAME, Rf(CTRL_R - 180, y + 50, CTRL_R - 14, y + 82), L"Search again");
    y = card_end(y + 92);
    y = card(PG_GAME, y, L"GAME");
    y = row_choice(PG_GAME, y, ID_CONTROLLER, L"Controller", L"What the game is told is plugged in",
                   {L"DualShock (analog sticks)", L"Digital pad"}, config_str("input.controller", "dualshock") == "digital");
    y = row_toggle(PG_GAME, y, ID_SHOW, L"Show this window at startup",
                   L"Off: the game starts at once (--launcher shows it)", config_int("launcher.show", 1) != 0);
    y = row_toggle(PG_GAME, y, ID_UNLOCK_TRACKS, L"Everything unlocked in Arcade",
                   L"Every course and maker; your save is not changed",
                   config_int("game.unlock_all", 1) != 0 || config_int("dev.unlock_all_tracks", 0) != 0);
    y = row_toggle(PG_GAME, y, ID_EXTRA_COURSES, L"Extra Arcade courses",
                   L"SSR11, Autumn Ring Mini and Sunset Coast Road", config_int("game.arcade_extra_courses", 1) != 0);
    y = row_toggle(PG_GAME, y, ID_SMART_AI, L"Smarter opponents",
                   L"Varied lines, safer braking, they race you", config_int("game.smart_ai", 1) != 0);
    y = row_toggle(PG_GAME, y, ID_STABLE_BRAKING, L"Stable braking",
                   L"No snap when braking with the wheel turned", config_int("game.stable_braking", 1) != 0);
    y = row_toggle(PG_GAME, y, ID_OPEN_PITS, L"Open pit lanes",
                   L"Drive into the pits; Custom Race stops for tyres and fuel", config_int("game.open_pits", 1) != 0);
    y = row_button(PG_GAME, y, ID_EDIT_CONTROLS, L"Controls", L"Controller, keyboard and racing wheel",
                   L"Map controls...");
    card_end(y);

    // ---- Controls: one row per action, a cell per kind of input
    load_binds();
    y = card(PG_CONTROLS, PAGE_Y, L"BUTTON MAPPING") - 2;
    for (int i = 0; i < NACT; i++, y += BIND_ROW)
        for (int c = 0; c < 3; c++) {
            Widget& w = add(K_BIND, ID_BIND + i * 3 + c, PG_CONTROLS,
                            Rf(BIND_X[c], y + 2, BIND_X[c] + BIND_W[c], y + BIND_ROW - 2), L"");
            w.enabled = bind_cell_used(i, c);
        }
    add(K_BUTTON, ID_RESET_BINDS, PG_CONTROLS, Rf(CTRL_R - 160, y + 6, CTRL_R, y + 36), L"Reset to defaults");
    card_end(y + 38);

    // ---- Wheel
    y = card(PG_WHEEL, PAGE_Y, L"RACING WHEEL");
    wheel_box = Rf(LABEL_X, y, CTRL_R, y + 62);
    y += 68;
    int lock = config_int("wheel.steer_lock", 0), lock_i = 0;
    for (int i = 0; i < 7; i++)
        if (kLocks[i] == lock) lock_i = i;
    y = row_choice(PG_WHEEL, y, ID_STEER_LOCK, L"Steering lock", L"Rim turn for full lock; the wheel stops there",
                   {L"Whole wheel", L"180°", L"270°", L"360°", L"450°", L"540°", L"720°"}, lock_i);
    std::string pm = config_str("wheel.pedals", "auto");
    y = row_choice(PG_WHEEL, y, ID_PEDALS, L"Pedals", L"Auto finds each pedal's rest end",
                   {L"Auto", L"Inverted (released = axis max)", L"Normal"}, pm == "inverted" ? 1 : pm == "normal" ? 2 : 0);
    y = card_end(y);
    y = card(PG_WHEEL, y, L"FORCE FEEDBACK");
    for (int i = 0; i < NSLIDER; i++) {
        float cx = i % 2 ? (CARD_X + CARD_R) / 2 + 12 : LABEL_X, cy = y + (i / 2) * 40;
        Widget& w = add(K_SLIDER, ID_SLIDER + i, PG_WHEEL, Rf(cx, cy + 4, cx + 336, cy + 36), kSliders[i].label,
                        std::clamp(config_int(kSliders[i].key, kSliders[i].def), 0, kSliders[i].max));
        w.vmax = kSliders[i].max;
    }
    y += 4 * 40 + 4;
    rows.push_back({PG_WHEEL, y, L"Test", L"Each push should turn the rim that way", ID_PUSH_L});
    add(K_BUTTON, ID_PUSH_L, PG_WHEEL, Rf(CTRL_X - 30, y + 5, CTRL_X + 66, y + ROW_H - 5), L"◀  Left");
    add(K_BUTTON, ID_PUSH_R, PG_WHEEL, Rf(CTRL_X + 74, y + 5, CTRL_X + 170, y + ROW_H - 5), L"Right  ▶");
    Widget& dir = add(K_CHOICE, ID_FFB_DIR, PG_WHEEL, Rf(CTRL_X + 178, y + 5, CTRL_R, y + ROW_H - 5), L"",
                      config_int("wheel.ffb_invert", 0) ? 1 : 0);
    dir.opts = {L"Forces: normal", L"Forces: inverted"};
    card_end(y + ROW_H);

    // ---- Video
    y = card(PG_VIDEO, PAGE_Y, L"DISPLAY");
    y = row_choice(PG_VIDEO, y, ID_RES, L"Internal resolution", nullptr,
                   {kRes[0].name, kRes[1].name, kRes[2].name, kRes[3].name, kRes[4].name, kRes[5].name}, res);
    y = row_choice(PG_VIDEO, y, ID_DISPLAY, L"Display mode", L"F11 switches while playing",
                   {L"Window", L"Borderless fullscreen"}, config_int("video.fullscreen", 0) ? 1 : 0);
    y = row_toggle(PG_VIDEO, y, ID_WIDESCREEN, L"Widescreen (16:9)", L"Races and replays; menus stay 4:3",
                   config_int("video.widescreen", 1) != 0);
    y = row_choice(PG_VIDEO, y, ID_HUD, L"Widescreen HUD", nullptr,
                   {L"Stretched", L"4:3, centred", L"4:3, pulled to the screen edges"},
                   std::clamp(config_int("video.hud", 2), 0, 2));
    y = card_end(y);
    y = card(PG_VIDEO, y, L"PICTURE");
    y = row_choice(PG_VIDEO, y, ID_DRAW, L"Draw distance", nullptr,
                   {L"Original (PS1)", L"Whole track (no pop-in)"}, config_int("video.full_track", 1) ? 1 : 0);
    y = row_toggle(PG_VIDEO, y, ID_CAR_DETAIL, L"Full-detail cars", L"Opponents keep their near model at any distance",
                   config_int("video.full_detail_cars", 1) != 0);
    y = row_toggle(PG_VIDEO, y, ID_PGXP, L"Geometry correction", L"Sub-pixel vertices, perspective-correct textures",
                   config_int("video.pgxp", 1) != 0);
    y = row_toggle(PG_VIDEO, y, ID_FILTER, L"Smooth textures", L"Bilinear filtering of the 3D scenery",
                   config_int("video.texture_filter", 1) != 0);
    y = row_toggle(PG_VIDEO, y, ID_MENU_AA, L"Menu anti-aliasing", L"Supersampled car models in the menus",
                   config_int("video.menu_ssaa", 2) != 0);
    y = row_choice(PG_VIDEO, y, ID_HUD_STYLE, L"Race HUD", nullptr,
                   {L"Original PS1 artwork", L"HD (redrawn at full resolution)"},
                   std::clamp(config_int("video.hud_style", 1), 0, 1));
    card_end(y);

    // ---- System
    y = card(PG_SYSTEM, PAGE_Y, L"FILES");
    y = row_button(PG_SYSTEM, y, ID_OPEN_FOLDER, L"Program folder", L"Saves and screenshots", L"Open folder");
    y = row_button(PG_SYSTEM, y, ID_OPEN_INI, L"Settings file", L"Every option, also those not shown here",
                   L"Open gtrecomp.ini");
    card_end(y);

    // ---- footer
    add(K_LINK, ID_ABOUT, PG_ALL, Rf(CARD_X + 14, PLAY_T + 8, CARD_X + 14 + text_width(L"About", f_link) + 4, PLAY_B - 8),
        L"About");
    add(K_PLAY, ID_PLAY, PG_ALL, Rf(W - 24 - 232, PLAY_T, W - 24, PLAY_B), L"Play");

    find(ID_PLAY)->enabled = disc_state == DISC_OK;
    find(ID_HUD)->enabled = val(ID_WIDESCREEN);
    focus = (int)(find(disc_state == DISC_OK ? ID_PLAY : ID_BROWSE) - ws.data());
}

void refresh_enabled() { find(ID_HUD)->enabled = val(ID_WIDESCREEN); }

// ------------------------------------------------------------------ painting
void paint_header() {
    ID2D1LinearGradientBrush* g = gradient({0, 0}, {W, 0}, C::HEAD_A, C::HEAD_B);
    rt->FillRectangle(Rf(0, 0, W, HEADER_H - 8), g);
    g->Release();
    // the darker right panel behind the status, cut on a slant
    const float sx = W - 236;
    fill_poly({{sx, 0}, {W, 0}, {W, HEADER_H - 8}, {sx - 30, HEADER_H - 8}}, B(C::HEAD_R, 0.85f));
    rt->DrawLine({sx, 0}, {sx - 30, HEADER_H - 8}, B(C::ACCENT), 2.0f);
    // a chequered strip along the bottom edge
    rt->FillRectangle(Rf(0, HEADER_H - 8, W, HEADER_H), B(0x15181e));
    for (int i = 0; i * 4 < W; i++)
        for (int j = 0; j < 2; j++)
            if ((i + j) & 1) rt->FillRectangle(Rf(i * 4.0f, HEADER_H - 8 + j * 4, i * 4.0f + 4, HEADER_H - 4 + j * 4), B(C::LIT, 0.75f));

    float tx = 24;
    if (icon_bmp) rt->DrawBitmap(icon_bmp, Rf(22, 14, 94, 86), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR), tx = 108;
    text(L"Gran Turismo", f_title, Rf(tx, 14, sx - 30, 58), C::LIT);
    text(L"Recompiled for Windows. The game's data comes from your own disc.", f_sub, Rf(tx + 2, 56, sx - 44, 80), C::DIM);

    std::wstring st = disc_state == DISC_OK ? L"READY TO RACE" : L"DISC NEEDED";
    text(st, f_state, Rf(sx - 20, 18, W - 24, 50), disc_state == DISC_OK ? C::LIT : C::ACCENT, RIGHT);
    text(L"version " + widen(GT_VERSION), f_ver, Rf(sx - 20, 50, W - 24, 68), C::DIM, RIGHT);
}

void paint_tabs() {
    rt->FillRectangle(Rf(CARD_X, TABS_Y + TABS_H, CARD_R, TABS_Y + TABS_H + 1), B(C::RULE));
    for (int i = 0; i < (int)ws.size(); i++) {
        const Widget& w = ws[i];
        if (w.kind != K_TAB) continue;
        int pg = w.id - ID_TAB0;
        bool on = pg == page, hv = i == hover;
        if (hv && !on) round_rect(Rf(w.r.left, w.r.top + 2, w.r.right, w.r.bottom - 2), 5, C::CTRL, 0, 1, 0.6f);
        text(w.text, f_tab, w.r, on ? C::LIT : hv ? C::TEXT : C::DIM, CENTER);
        if (on) fill_poly({{w.r.left + 10, w.r.bottom - 3}, {w.r.right - 6, w.r.bottom - 3}, {w.r.right - 10, w.r.bottom + 1},
                           {w.r.left + 6, w.r.bottom + 1}}, B(C::ACCENT));
    }
}

void paint_card(const Card& c) {
    round_rect(c.r, 8, C::CARD, C::CARD_EDGE);
    text(c.title, f_card, Rf(c.r.left + 24, c.r.top + 12, c.r.right - 24, c.r.top + 40), C::TEXT);
}

void paint_rows() {
    for (const Row& r : rows) {
        if (r.page != page) continue;
        const Widget* w = find(r.id);
        bool en = w && w->enabled;
        UINT32 lc = en ? C::TEXT : C::OFF;
        float right = CTRL_X - 16;
        if (r.hint.empty()) {
            text(r.label, f_body, Rf(LABEL_X, r.y, right, r.y + ROW_H), lc);
        } else {
            text(r.label, f_body, Rf(LABEL_X, r.y + 3, right, r.y + 22), lc);
            text(r.hint, f_hint, Rf(LABEL_X, r.y + 21, right, r.y + 38), en ? C::DIM : C::OFF);
        }
    }
}

void paint_disc_box() {
    const D2D1_RECT_F& b = disc_box;
    UINT32 wash = disc_state == DISC_OK ? C::GOOD_WASH : disc_state == DISC_NONE ? C::PANEL : C::BAD_WASH;
    UINT32 edge = disc_state == DISC_OK ? C::GOOD_EDGE : disc_state == DISC_NONE ? C::CTRL_EDGE : C::BAD_EDGE;
    round_rect(b, 6, wash, edge);
    float tx = b.left + 48, tr = b.right - 196;
    if (disc_state == DISC_OK) check_mark(b.left + 18, b.top + 15, 16, C::GOOD);
    else if (disc_state == DISC_BAD) cross_mark(b.left + 20, b.top + 18, 12, C::BAD);
    else {
        // a disc
        rt->DrawEllipse(D2D1::Ellipse({b.left + 26, b.top + 24}, 9, 9), B(C::DIM), 1.8f);
        rt->FillEllipse(D2D1::Ellipse({b.left + 26, b.top + 24}, 2.5f, 2.5f), B(C::DIM));
    }
    std::wstring head = disc_state == DISC_OK ? L"Gran Turismo (USA) found."
                        : disc_state == DISC_NONE ? L"No disc image chosen."
                                                  : L"This disc image cannot be used.";
    text(head, f_bodyb, Rf(tx, b.top + 12, tr, b.top + 34), C::LIT);
    text(disc_msg, f_body, Rf(tx, b.top + 34, tr, b.top + 54), disc_state == DISC_BAD ? C::BAD : C::TEXT);
    text(disc_detail, f_hint, Rf(tx, b.top + 58, tr, b.top + 78), C::DIM);
}

// Controls page: column heads, action names, zebra rows, help line.
void paint_controls() {
    const Card* c = nullptr;
    for (const Card& k : cards)
        if (k.page == PG_CONTROLS) c = &k;
    if (!c) return;
    const wchar_t* heads[3] = {L"CONTROLLER", L"KEYBOARD", L"WHEEL"};
    for (int k = 0; k < 3; k++)
        text(heads[k], f_hint, Rf(BIND_X[k] + 2, c->r.top + 16, BIND_X[k] + BIND_W[k], c->r.top + 36), C::DIM);
    const Widget* first = find(ID_BIND);
    float y0 = first->r.top - 2;
    for (int i = 0; i < NACT; i++) {
        float y = y0 + i * BIND_ROW;
        if (i % 2) rt->FillRectangle(Rf(LABEL_X - 10, y, CTRL_R + 4, y + BIND_ROW), B(C::LIT, 0.025f));
        if (i == 3) rt->FillRectangle(Rf(LABEL_X - 10, y, CTRL_R + 4, y + 1), B(C::RULE));   // analogue | buttons
        text(kActs[i].label, f_body, Rf(LABEL_X, y, BIND_X[0] - 8, y + BIND_ROW), C::TEXT);
    }
    float hy = y0 + NACT * BIND_ROW + 4;
    text(L"Click a box, then press the button, key or pedal. Right-click or Delete clears it.", f_hint,
         Rf(LABEL_X, hy, CTRL_R - 172, hy + 17), C::DIM);
    text(L"PlayStation pads: A = Cross, B = Circle, X = Square, Y = Triangle.", f_hint,
         Rf(LABEL_X, hy + 17, CTRL_R - 172, hy + 34), C::DIM);
}

// Wheel page: the device, its steering and pedals live.
void paint_wheel_status() {
    const D2D1_RECT_F& b = wheel_box;
    bool on = wstate.connected;
    round_rect(b, 6, on ? C::GOOD_WASH : C::PANEL, on ? C::GOOD_EDGE : C::CTRL_EDGE);
    if (!on) {
        text(L"No racing wheel found.", f_bodyb, Rf(b.left + 16, b.top + 8, b.right - 16, b.top + 30), C::LIT);
        text(L"Plug one in: it is picked up at once. Settings here are kept for when you do.", f_hint,
             Rf(b.left + 16, b.top + 32, b.right - 16, b.top + 52), C::DIM);
        return;
    }
    std::wstring held;
    for (int i = 0; i < 64; i++)
        if (wstate.buttons >> i & 1) held += (held.empty() ? L"" : L" ") + std::to_wstring(i + 1);
    if (wstate.pov >= 0) held += (held.empty() ? L"Hat " : L"  Hat ") + std::to_wstring(wstate.pov) + L"°";
    float nw = std::min(text_width(widen(wstate.name, CP_UTF8), f_bodyb) + 4, 330.0f);
    text(widen(wstate.name, CP_UTF8), f_bodyb, Rf(b.left + 16, b.top + 6, b.left + 16 + nw, b.top + 28), C::LIT);
    if (!held.empty())
        text(L"Button " + held, f_hint, Rf(b.left + 32 + nw, b.top + 6, b.right - 140, b.top + 28), C::ACCENT);
    text(wstate.ffb ? L"Force feedback" : L"No force feedback", f_hint, Rf(b.right - 140, b.top + 6, b.right - 16, b.top + 28),
         wstate.ffb ? C::GOOD : C::WARN, RIGHT);
    // steering: a centred bar
    float y = b.top + 38, h = 10;
    float sx = b.left + 16, sw = 250;
    text(L"Steering", f_hint, Rf(sx, y - 6, sx + 60, y + h + 6), C::DIM);
    D2D1_RECT_F sb = Rf(sx + 62, y, sx + sw, y + h);
    round_rect(sb, 3, C::CTRL, C::CTRL_EDGE);
    float mid = (sb.left + sb.right) / 2, half = (sb.right - sb.left) / 2;
    float st = std::clamp(wstate.steer, -1.0f, 1.0f);
    rt->FillRectangle(Rf(std::min(mid, mid + st * half), y + 2, std::max(mid, mid + st * half), y + h - 2), B(C::ACCENT));
    rt->FillRectangle(Rf(mid - 0.5f, y - 2, mid + 0.5f, y + h + 2), B(C::TEXT, 0.6f));
    // pedals
    struct { const wchar_t* n; float v; } ped[3] = {{L"Gas", wstate.gas}, {L"Brake", wstate.brake}, {L"Clutch", wstate.clutch}};
    float px = sx + sw + 24;
    for (auto& p : ped) {
        text(p.n, f_hint, Rf(px, y - 6, px + 44, y + h + 6), C::DIM);
        D2D1_RECT_F pb = Rf(px + 44, y, px + 120, y + h);
        round_rect(pb, 3, C::CTRL, C::CTRL_EDGE);
        rt->FillRectangle(Rf(pb.left + 1, y + 2, pb.left + 1 + (pb.right - pb.left - 2) * std::clamp(p.v, 0.0f, 1.0f), y + h - 2),
                          B(C::PRIME_HI));
        px += 132;
    }
}

void paint_capture() {
    if (cap.act < 0) return;
    rt->FillRectangle(Rf(0, 0, W, H), B(0x05070a, 0.62f));
    D2D1_RECT_F b = Rf(W / 2 - 250, H / 2 - 92, W / 2 + 250, H / 2 + 92);
    round_rect(b, 10, 0x1a2130, C::EDGE, 1.5f);
    const wchar_t* cols[3] = {L"controller", L"keyboard", L"wheel"};
    text(std::wstring(kActs[cap.act].label) + L"  ·  " + cols[cap.col], f_card, Rf(b.left + 24, b.top + 16, b.right - 24, b.top + 44),
         C::LIT);
    ActKind k = kActs[cap.act].kind;
    std::wstring what;
    if (cap.col == 1) what = L"Press a key.";
    else if (cap.col == 0)
        what = k == ACT_STEER ? L"Move a stick left or right." : k == ACT_BUTTON ? L"Press a button, a trigger, or push a stick."
                                                                              : L"Press a trigger or button, or push a stick.";
    else
        what = k == ACT_STEER ? L"Turn the wheel."
             : k == ACT_GAS   ? L"Press the gas pedal all the way."
             : k == ACT_BRAKE ? L"Press the brake pedal all the way."
                              : L"Press a wheel button, the hat, or a pedal / lever.";
    if (cap.col == 2 && !wstate.connected) what = L"No racing wheel is connected.";
    text(what, f_body, Rf(b.left + 24, b.top + 54, b.right - 24, b.top + 80), C::TEXT);
    text(L"Esc or a click cancels.", f_hint, Rf(b.left + 24, b.top + 84, b.right - 24, b.top + 104), C::DIM);
    float left = 1.0f - std::clamp((GetTickCount() - cap.t0) / (float)CAPTURE_MS, 0.0f, 1.0f);
    D2D1_RECT_F bar = Rf(b.left + 24, b.bottom - 34, b.right - 24, b.bottom - 26);
    round_rect(bar, 4, C::CTRL);
    rt->FillRoundedRectangle({Rf(bar.left, bar.top, bar.left + (bar.right - bar.left) * left, bar.bottom), 4, 4}, B(C::ACCENT));
}

void paint_widget(int i) {
    const Widget& w = ws[i];
    bool hv = i == hover && w.enabled, pr = i == pressed && hv, en = w.enabled;
    switch (w.kind) {
    case K_TAB: break;
    case K_BIND: {
        if (!en) break;
        int act = (w.id - ID_BIND) / 3, col = (w.id - ID_BIND) % 3;
        bool capturing = cap.act == act && cap.col == col;
        std::wstring t = bind_text(act, col);
        round_rect(w.r, 4, capturing ? C::CTRL_PRESS : hv ? C::CTRL_HOVER : C::CTRL,
                   capturing ? C::ACCENT : hv ? C::EDGE : C::CTRL_EDGE);
        text(t.empty() ? L"—" : t, f_hint, Rf(w.r.left + 9, w.r.top, w.r.right - 6, w.r.bottom),
             t.empty() ? C::OFF : C::TEXT);
        break;
    }
    case K_SLIDER: {
        text(w.text, f_body, Rf(w.r.left, w.r.top, w.r.left + 112, w.r.bottom), en ? C::TEXT : C::OFF);
        float l = w.r.left + 118, r = w.r.right - 54, cy = (w.r.top + w.r.bottom) / 2;
        round_rect(Rf(l, cy - 3, r, cy + 3), 3, C::CTRL, hv ? C::EDGE : C::CTRL_EDGE);
        float f = (float)w.val / (float)std::max(1, w.vmax);
        rt->FillRoundedRectangle({Rf(l, cy - 3, l + (r - l) * f, cy + 3), 3, 3}, B(w.val ? C::ACCENT : C::CTRL));
        if (w.vmax == 200) rt->FillRectangle(Rf((l + r) / 2 - 0.5f, cy - 7, (l + r) / 2 + 0.5f, cy + 7), B(C::DIM, 0.7f));
        rt->FillEllipse(D2D1::Ellipse({l + (r - l) * f, cy}, 8, 8), B(hv || i == slider_drag ? C::LIT : C::TEXT));
        text(w.val == 0 ? std::wstring(L"Off") : std::to_wstring(w.val) + L"%", f_body,
             Rf(r + 8, w.r.top, w.r.right, w.r.bottom), w.val ? C::LIT : C::DIM, RIGHT);
        break;
    }
    case K_BUTTON:
        round_rect(w.r, 6, !en ? C::PANEL : pr ? C::CTRL_PRESS : hv ? C::CTRL_HOVER : C::CTRL,
                   !en ? C::RULE : hv ? C::EDGE : C::CTRL_EDGE);
        text(w.text, f_btn, w.r, en ? C::TEXT : C::OFF, CENTER);
        break;
    case K_PLAY: {
        round_rect(w.r, 7, !en ? C::PANEL : pr ? C::PRIME_LO : hv ? C::PRIME_HI : C::PRIME, !en ? C::RULE : C::PRIME_HI);
        if (en) {  // a faint sheen on the upper half
            ID2D1LinearGradientBrush* g = gradient({0, w.r.top}, {0, w.r.bottom}, C::LIT, C::LIT, 0.12f, 0.0f);
            rt->FillRoundedRectangle({w.r, 7, 7}, g);
            g->Release();
        }
        text(w.text, f_play, w.r, en ? C::LIT : C::OFF, CENTER);
        break;
    }
    case K_LINK:
        text(w.text, f_link, w.r, hv ? C::TEXT : C::DIM);
        if (hv) rt->FillRectangle(Rf(w.r.left, w.r.bottom - 8, w.r.right - 4, w.r.bottom - 7), B(C::TEXT, 0.6f));
        break;
    case K_TOGGLE: {
        if (hv) round_rect(w.r, 6, C::CTRL, 0, 1, 0.55f);
        D2D1_RECT_F s = Rf(CTRL_X, (w.r.top + w.r.bottom) / 2 - 12, CTRL_X + 46, (w.r.top + w.r.bottom) / 2 + 12);
        UINT32 fill = !en ? C::PANEL : w.val ? C::ACCENT : C::CTRL;
        round_rect(s, 12, fill, w.val && en ? C::ACCENT : hv ? C::EDGE : C::CTRL_EDGE);
        float kx = w.val ? s.right - 12 : s.left + 12;
        rt->FillEllipse(D2D1::Ellipse({kx, (s.top + s.bottom) / 2}, 8, 8), B(!en ? C::OFF : w.val ? 0x1a1206 : C::TEXT));
        text(w.val ? L"On" : L"Off", f_body, Rf(s.right + 12, w.r.top, s.right + 80, w.r.bottom),
             !en ? C::OFF : w.val ? C::LIT : C::DIM);
        break;
    }
    case K_CHOICE: {
        bool open = dd.w == i;
        round_rect(w.r, 6, !en ? C::PANEL : hv || open ? C::CTRL_HOVER : C::CTRL,
                   !en ? C::RULE : hv || open ? C::EDGE : C::CTRL_EDGE);
        text(w.opts[w.val], f_body, Rf(w.r.left + 14, w.r.top, w.r.right - 36, w.r.bottom), en ? C::TEXT : C::OFF);
        chevron(w.r.right - 20, (w.r.top + w.r.bottom) / 2, 5, en ? C::DIM : C::OFF, open);
        break;
    }
    }
}

void paint_focus() {
    if (!kb_nav || focus < 0 || focus >= (int)ws.size() || !usable(ws[focus]) || dd.w >= 0) return;
    const Widget& w = ws[focus];
    D2D1_RECT_F r = w.r;
    float rad = 7, wd = 2;
    if (w.kind == K_PLAY) wd = 3, r = Rf(r.left - 3, r.top - 3, r.right + 3, r.bottom + 3), rad = 9;
    else if (w.kind == K_LINK) r = Rf(r.left - 6, r.top + 2, r.right + 2, r.bottom - 2);
    else r = Rf(r.left - 2, r.top - 2, r.right + 2, r.bottom + 2);
    rt->DrawRoundedRectangle({r, rad, rad}, B(w.kind == K_PLAY ? 0xe8eef8 : C::EDGE), wd);
}

std::wstring status_line(UINT32& tone) {
    tone = 0;
    if (!flash.empty()) { tone = flash_tone; return flash; }
    if (disc_state != DISC_OK) {
        tone = disc_state == DISC_BAD ? C::BAD_WASH : 0;
        return disc_state == DISC_NONE ? L"Choose your disc image to begin." : L"Choose another disc image.";
    }
    return L"Ready. Press Play to start the game.";
}

void paint_footer() {
    // readiness bar, slanted at both ends
    float l = CARD_X + 8, r = CARD_R - 8, t = BAR_Y, b = BAR_Y + 8;
    fill_poly({{l + 8, t}, {r + 8, t}, {r, b}, {l, b}}, B(C::CTRL));
    if (disc_state == DISC_OK) {
        ID2D1LinearGradientBrush* g = gradient({l, 0}, {r, 0}, 0x4a5568, C::ACCENT);
        fill_poly({{l + 8, t}, {r + 8, t}, {r, b}, {l, b}}, g);
        g->Release();
    }
    UINT32 tone;
    std::wstring s = status_line(tone);
    float pw = std::max(420.0f, text_width(s, f_body) + 48);
    D2D1_RECT_F pill = Rf(W / 2 - pw / 2, PILL_T, W / 2 + pw / 2, PILL_B);
    UINT32 edge = tone == C::BAD_WASH ? C::BAD_EDGE : tone == C::GOOD_WASH ? C::GOOD_EDGE : tone == C::WARN_WASH ? C::WARN_EDGE : 0;
    round_rect(pill, 6, tone ? tone : C::PANEL, edge);
    text(s, f_body, pill, tone ? C::LIT : C::TEXT, CENTER);
}

void paint_dropdown() {
    if (dd.w < 0) return;
    const Widget& w = ws[dd.w];
    D2D1_RECT_F r = dd.r;
    for (int k = 4; k >= 1; k--)
        rt->FillRoundedRectangle({Rf(r.left - k, r.top - k + 4, r.right + k, r.bottom + k + 4), 8, 8}, B(0, 0.08f));
    round_rect(r, 6, 0x1a2130, C::EDGE);
    for (int k = 0; k < (int)w.opts.size(); k++) {
        D2D1_RECT_F ir = Rf(r.left + 4, r.top + 4 + k * 32, r.right - 4, r.top + 4 + (k + 1) * 32);
        if (k == dd.hl) round_rect(ir, 4, C::CTRL_HOVER);
        if (k == w.val) check_mark(ir.left + 10, ir.top + 9, 12, C::ACCENT, 2);
        text(w.opts[k], k == w.val ? f_bodyb : f_body, Rf(ir.left + 32, ir.top, ir.right - 8, ir.bottom),
             k == dd.hl ? C::LIT : C::TEXT);
    }
}

void paint() {
    if (!make_target()) return;
    refresh_enabled();
    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->Clear(col(C::BG));
    paint_header();
    paint_tabs();
    for (const Card& c : cards)
        if (c.page == page) paint_card(c);
    if (page == PG_GAME) paint_disc_box();
    if (page == PG_CONTROLS) paint_controls();
    if (page == PG_WHEEL) paint_wheel_status();
    paint_rows();
    for (int i = 0; i < (int)ws.size(); i++)
        if (visible(ws[i])) paint_widget(i);
    paint_footer();
    paint_focus();
    paint_dropdown();
    paint_capture();
    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) drop_target();
}

// ------------------------------------------------------------------ behaviour
void set_page(int p) {
    page = (p + PG_COUNT) % PG_COUNT;
    dd.w = -1;
    if (focus >= 0 && !visible(ws[focus])) focus = (int)(find(ID_TAB0 + page) - ws.data());
    redraw();
}

void open_dropdown(int i) {
    const Widget& w = ws[i];
    float h = (float)w.opts.size() * 32 + 8;
    float top = w.r.bottom + 4;
    if (top + h > H - 8) top = w.r.top - 4 - h;
    dd.w = i;
    dd.hl = w.val;
    dd.r = Rf(w.r.left, top, w.r.right, top + h);
    redraw();
}

void about() {
    std::wstring s =
        L"Gran Turismo - Recompiled\nversion " + widen(GT_VERSION) +
        L"\n\nAn unofficial static recompilation of Gran Turismo (PlayStation, 1998) for Windows.\n\n"
        L"A fan project. It is not made, endorsed or supported by Sony Interactive Entertainment or "
        L"Polyphony Digital and has no connection with them. Gran Turismo is a trademark of its owners.\n\n"
        L"Bring your own disc: this program contains no game data. It reads the data from your own copy of the "
        L"North American disc (SCUS-94194, Rev 1), as a .cue/.bin image.";
    MessageBoxW(wnd, s.c_str(), L"About", MB_OK | MB_ICONINFORMATION);
}

void launch_play() {
    if (disc_state != DISC_OK) {
        set_page(PG_GAME);
        flash = L"Choose your disc image first.", flash_tone = C::BAD_WASH;
        return;
    }
    save();
    play = true;
    DestroyWindow(wnd);
}

// ------------------------------------------------------------------ capture
void start_capture(int act, int col) {
    cap = Capture{};
    cap.act = act;
    cap.col = col;
    cap.t0 = GetTickCount();
    for (DWORD i = 0; i < 4; i++) {
        XINPUT_STATE s{};
        cap.xok[i] = XInputGetState(i, &s) == ERROR_SUCCESS;
        cap.xprev[i] = s.Gamepad.wButtons;
        cap.ltprev[i] = s.Gamepad.bLeftTrigger;
        cap.rtprev[i] = s.Gamepad.bRightTrigger;
    }
    HidPadState h;
    hidpad_poll(h);
    cap.hprev = h.buttons, cap.hlt = h.lt, cap.hrt = h.rt;
    cap.wprev = wstate.buttons;
    cap.povprev = wstate.pov;
    for (int i = 0; i < 8; i++) cap.wbase[i] = wstate.axes[i];
    flash.clear();
    redraw();
}

void cancel_capture(const wchar_t* why) {
    cap.act = -1;
    if (why) flash = why, flash_tone = 0;
    redraw();
}

void finish_capture(const std::string& src) {
    int act = cap.act;
    std::wstring moved = set_bind(act, cap.col, src);
    cap.act = -1;
    flash = std::wstring(kActs[act].label) + L": " + source_label(src);
    if (!moved.empty()) flash += L"  (no longer on " + moved + L")";
    flash_tone = C::GOOD_WASH;
    redraw();
}

std::string hat_name(int deg) {
    if (deg >= 315 || deg < 45) return "wheel.hat_up";
    if (deg < 135) return "wheel.hat_right";
    if (deg < 225) return "wheel.hat_down";
    return "wheel.hat_left";
}

// Controller column: the first new button, trigger or stick push.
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
        if (got.empty()) {
            const char* names[4] = {"lx", "ly", "rx", "ry"};
            SHORT v[4] = {g.sThumbLX, g.sThumbLY, g.sThumbRX, g.sThumbRY};
            for (int a = 0; a < 4 && got.empty(); a++) {
                if (k == ACT_STEER && (a == 1 || a == 3)) continue;
                got = stick(names[a], v[a] / 32767.0f);
            }
        }
        cap.xprev[i] = g.wButtons, cap.ltprev[i] = g.bLeftTrigger, cap.rtprev[i] = g.bRightTrigger;
    }
    if (got.empty()) {
        HidPadState h;
        hidpad_poll(h);
        if (h.connected) {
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
            cap.hprev = h.buttons, cap.hlt = h.lt, cap.hrt = h.rt;
        }
    }
    return got;
}

// Wheel column: an axis for steering and pedals, else a button, the hat or a moved axis.
std::string capture_wheel() {
    if (!wstate.connected) return "";
    ActKind k = kActs[cap.act].kind;
    int best = -1;
    float bd = 0;
    for (int i = 0; i < 8; i++) {
        float d = wstate.axes[i] - cap.wbase[i];
        if (std::fabs(d) > std::fabs(bd)) bd = d, best = i;
    }
    if (k != ACT_BUTTON) {
        if (best >= 0 && std::fabs(bd) > (k == ACT_STEER ? 0.25f : 0.5f)) return std::string("wheel.") + kWheelAxisNames[best];
        return "";
    }
    uint64_t down = wstate.buttons & ~cap.wprev;
    cap.wprev = wstate.buttons;
    for (int i = 0; i < 64; i++)
        if (down >> i & 1) return "wheel.b" + std::to_string(i);
    if (wstate.pov >= 0 && cap.povprev < 0) return hat_name(wstate.pov);
    cap.povprev = wstate.pov;
    if (best >= 0 && std::fabs(bd) > 0.6f) {
        // a pedal or lever: the half of the axis it moved into
        float v = wstate.axes[best];
        return std::string("wheel.") + kWheelAxisNames[best] + (v > cap.wbase[best] ? "+" : "-");
    }
    return "";
}

void poll_capture() {
    if (cap.act < 0) return;
    if (GetTickCount() - cap.t0 > CAPTURE_MS) { cancel_capture(L"Nothing was pressed: unchanged."); return; }
    std::string got = cap.col == 0 ? capture_pad() : cap.col == 2 ? capture_wheel() : "";
    if (!got.empty()) finish_capture(got);
}

// The Wheel page's settings apply to this run at once (the live preview and test pushes).
void sync_wheel_mem() {
    for (int i = 0; i < NSLIDER; i++)
        if (Widget* w = find(ID_SLIDER + i)) config_set_mem(kSliders[i].key, std::to_string(w->val));
    config_set_mem("wheel.steer_lock", std::to_string(kLocks[std::clamp(val(ID_STEER_LOCK), 0, 6)]));
    config_set_mem("wheel.ffb_invert", val(ID_FFB_DIR) ? "1" : "0");
    config_set_mem("wheel.steer_axis", wheel_axis[ACT_STEER]);
    config_set_mem("wheel.gas_axis", wheel_axis[ACT_GAS]);
    config_set_mem("wheel.brake_axis", wheel_axis[ACT_BRAKE]);
}

void tick_wheel() {
    sync_wheel_mem();
    wheel_poll(wstate);
    wheel_ffb(WheelFfb{});   // a light centring spring, and the test pushes
    poll_capture();
    if (page == PG_WHEEL || cap.act >= 0) redraw();
}

void set_slider(int i, float mx) {
    Widget& w = ws[i];
    float l = w.r.left + 118, r = w.r.right - 54;
    float f = std::clamp((mx - l) / (r - l), 0.0f, 1.0f);
    int v = (int)std::lround(f * w.vmax / 5.0f) * 5;
    if (v != w.val) w.val = v, redraw();
}

void command(int id) {
    flash.clear();
    switch (id) {
    case ID_TAB0: case ID_TAB1: case ID_TAB2: case ID_TAB3: case ID_TAB4: set_page(id - ID_TAB0); break;
    case ID_RESET_BINDS:
        reset_binds();
        flash = L"Controls reset to the defaults.", flash_tone = C::GOOD_WASH;
        break;
    case ID_PUSH_L:
    case ID_PUSH_R:
        if (!wstate.connected) flash = L"No racing wheel is connected.", flash_tone = C::WARN_WASH;
        else if (!wstate.ffb) flash = L"This wheel has no force feedback.", flash_tone = C::WARN_WASH;
        else wheel_test_pulse(id == ID_PUSH_L ? -1 : 1);
        break;
    case ID_BROWSE: browse(); break;
    case ID_FIND: {
        std::string d = find_disc();
        if (d.empty()) flash = L"No disc image found next to the program. Choose it instead.", flash_tone = C::BAD_WASH;
        else set_disc(d), flash = L"Found " + widen(d.substr(d.find_last_of("\\/") + 1)), flash_tone = C::GOOD_WASH;
        break;
    }
    case ID_EDIT_CONTROLS: set_page(PG_CONTROLS); break;
    case ID_OPEN_INI:
        save();
        ShellExecuteA(wnd, "open", g_ini.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case ID_OPEN_FOLDER: {
        char cwd[MAX_PATH];
        GetCurrentDirectoryA(MAX_PATH, cwd);
        ShellExecuteA(wnd, "explore", cwd, nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case ID_ABOUT: about(); break;
    case ID_PLAY: launch_play(); return;
    }
    redraw();
}

void activate(int i) {
    if (i < 0 || i >= (int)ws.size() || !usable(ws[i])) return;
    Widget& w = ws[i];
    focus = i;
    if (w.kind == K_TOGGLE) {
        w.val ^= 1;
        flash.clear();
        redraw();
        return;
    }
    if (w.kind == K_CHOICE) {
        open_dropdown(i);
        return;
    }
    if (w.kind == K_BIND) {
        start_capture((w.id - ID_BIND) / 3, (w.id - ID_BIND) % 3);
        return;
    }
    if (w.kind == K_SLIDER) return;
    command(w.id);
}

std::vector<int> focus_order() {
    std::vector<int> o;
    for (int i = 0; i < (int)ws.size(); i++)
        if (usable(ws[i]) && ws[i].kind != K_TAB && ws[i].page != PG_ALL) o.push_back(i);
    for (int i = 0; i < (int)ws.size(); i++)
        if (usable(ws[i]) && ws[i].page == PG_ALL && ws[i].kind != K_TAB) o.push_back(i);
    o.insert(o.begin(), (int)(find(ID_TAB0 + page) - ws.data()));  // the strip is one stop
    return o;
}

void move_focus(int d) {
    std::vector<int> o = focus_order();
    auto it = std::find(o.begin(), o.end(), focus);
    int k = it == o.end() ? (d > 0 ? -1 : 0) : (int)(it - o.begin());
    k = (k + d + (int)o.size()) % (int)o.size();
    focus = o[k];
    redraw();
}

enum { KEY_BACK = 0x10000, KEY_TAB_PREV, KEY_TAB_NEXT, KEY_START };

void key(int k, bool shift = false) {
    kb_nav = true;
    if (dd.w >= 0) {
        Widget& w = ws[dd.w];
        int n = (int)w.opts.size();
        switch (k) {
        case VK_UP: dd.hl = (dd.hl + n - 1) % n; break;
        case VK_DOWN: dd.hl = (dd.hl + 1) % n; break;
        case VK_RETURN: case VK_SPACE: w.val = dd.hl; dd.w = -1; break;
        case VK_ESCAPE: case KEY_BACK: dd.w = -1; break;
        }
        redraw();
        return;
    }
    Widget* f = focus >= 0 && focus < (int)ws.size() ? &ws[focus] : nullptr;
    // the mapping grid: arrows move by row and column, Delete clears
    if (f && f->kind == K_BIND && f->enabled) {
        int act = (f->id - ID_BIND) / 3, col = (f->id - ID_BIND) % 3;
        auto go = [&](int a, int c) {
            for (; a >= 0 && a < NACT && c >= 0 && c < 3;) {
                Widget* t = find(ID_BIND + a * 3 + c);
                if (t && t->enabled) { focus = (int)(t - ws.data()); return true; }
                if (k == VK_UP) a--; else if (k == VK_DOWN) a++; else break;
            }
            return false;
        };
        bool done = true;
        switch (k) {
        case VK_UP: if (!go(act - 1, col)) move_focus(-1); break;
        case VK_DOWN: if (!go(act + 1, col)) move_focus(1); break;
        case VK_LEFT: if (!go(act, col - 1)) move_focus(-1); break;
        case VK_RIGHT: if (!go(act, col + 1)) move_focus(1); break;
        case VK_DELETE: case VK_BACK: clear_bind(act, col); flash.clear(); break;
        default: done = false;
        }
        if (done) { redraw(); return; }
    }
    if (f && f->kind == K_SLIDER && (k == VK_LEFT || k == VK_RIGHT)) {
        f->val = std::clamp(f->val + (k == VK_LEFT ? -5 : 5), 0, f->vmax);
        redraw();
        return;
    }
    switch (k) {
    case VK_TAB: move_focus(shift ? -1 : 1); break;
    case VK_UP: move_focus(-1); break;
    case VK_DOWN: move_focus(1); break;
    case VK_LEFT:
    case VK_RIGHT: {
        int d = k == VK_LEFT ? -1 : 1;
        if (f && f->kind == K_TAB) { set_page(page + d); focus = (int)(find(ID_TAB0 + page) - ws.data()); }
        else if (f && f->kind == K_CHOICE && f->enabled) f->val = std::clamp(f->val + d, 0, (int)f->opts.size() - 1);
        else if (f && f->kind == K_TOGGLE && f->enabled) f->val = d > 0;
        else move_focus(d);
        break;
    }
    case VK_RETURN:
    case VK_SPACE:
        if (f) activate(focus);
        break;
    case KEY_TAB_PREV: set_page(page - 1); break;
    case KEY_TAB_NEXT: set_page(page + 1); break;
    case KEY_START: launch_play(); return;
    case VK_ESCAPE: DestroyWindow(wnd); return;
    }
    redraw();
}

// Controller: D-pad / left stick move, A select, B back, LB / RB tabs, Start plays.
void poll_pad() {
    static WORD prev;
    static DWORD held_since, last_repeat;
    XINPUT_STATE s{};
    WORD b = 0;
    for (DWORD i = 0; i < 4; i++) {
        if (XInputGetState(i, &s) != ERROR_SUCCESS) continue;
        b = s.Gamepad.wButtons;
        const SHORT dz = 16000;
        if (s.Gamepad.sThumbLY > dz) b |= XINPUT_GAMEPAD_DPAD_UP;
        if (s.Gamepad.sThumbLY < -dz) b |= XINPUT_GAMEPAD_DPAD_DOWN;
        if (s.Gamepad.sThumbLX < -dz) b |= XINPUT_GAMEPAD_DPAD_LEFT;
        if (s.Gamepad.sThumbLX > dz) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
        if (b) break;
    }
    if (GetForegroundWindow() != wnd || cap.act >= 0) { prev = b; return; }   // a capture takes the pad
    WORD down = b & ~prev;
    DWORD now = GetTickCount();
    const WORD dirs = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT;
    if (down & dirs) held_since = last_repeat = now;
    else if ((b & dirs) && now - held_since > 400 && now - last_repeat > 110) { down |= b & dirs; last_repeat = now; }
    prev = b;
    if (down & XINPUT_GAMEPAD_DPAD_UP) key(VK_UP);
    if (down & XINPUT_GAMEPAD_DPAD_DOWN) key(VK_DOWN);
    if (down & XINPUT_GAMEPAD_DPAD_LEFT) key(VK_LEFT);
    if (down & XINPUT_GAMEPAD_DPAD_RIGHT) key(VK_RIGHT);
    if (down & XINPUT_GAMEPAD_A) key(VK_RETURN);
    if (down & XINPUT_GAMEPAD_B) key(KEY_BACK);
    if (down & XINPUT_GAMEPAD_X) key(VK_DELETE);
    if (down & XINPUT_GAMEPAD_LEFT_SHOULDER) key(KEY_TAB_PREV);
    if (down & XINPUT_GAMEPAD_RIGHT_SHOULDER) key(KEY_TAB_NEXT);
    if (IsWindow(wnd) && (down & XINPUT_GAMEPAD_START)) key(KEY_START);
}

int hit(float x, float y) {
    for (int i = (int)ws.size() - 1; i >= 0; i--)
        if (visible(ws[i]) && inside(ws[i].r, x, y)) return i;
    return -1;
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    float mx = GET_X_LPARAM(lp) / scale, my = GET_Y_LPARAM(lp) / scale;
    switch (msg) {
    case WM_PAINT:
        paint();
        ValidateRect(h, nullptr);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        if (dd.w >= 0) {
            int k = inside(dd.r, mx, my) ? (int)((my - dd.r.top - 4) / 32) : -1;
            if (k >= 0 && k < (int)ws[dd.w].opts.size() && k != dd.hl) dd.hl = k, redraw();
            return 0;
        }
        if (slider_drag >= 0) { set_slider(slider_drag, mx); return 0; }
        int nh = hit(mx, my);
        if (nh != hover) hover = nh, redraw();
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hover != -1) hover = -1, redraw();
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            bool hand = dd.w >= 0 || (hover >= 0 && ws[hover].enabled);
            SetCursor(LoadCursor(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        kb_nav = false;
        if (cap.act >= 0) { cancel_capture(nullptr); return 0; }
        if (msg == WM_RBUTTONDOWN) {   // right-click clears a mapping
            int i = hit(mx, my);
            if (i >= 0 && ws[i].kind == K_BIND && ws[i].enabled) {
                clear_bind((ws[i].id - ID_BIND) / 3, (ws[i].id - ID_BIND) % 3);
                flash.clear();
                redraw();
            }
            return 0;
        }
        if (dd.w < 0) {
            int i = hit(mx, my);
            if (i >= 0 && ws[i].kind == K_SLIDER) {
                slider_drag = focus = i;
                set_slider(i, mx);
                SetCapture(h);
                redraw();
                return 0;
            }
        }
        if (dd.w >= 0) {
            if (inside(dd.r, mx, my)) {
                int k = (int)((my - dd.r.top - 4) / 32);
                if (k >= 0 && k < (int)ws[dd.w].opts.size()) ws[dd.w].val = k;
            }
            dd.w = -1;
            redraw();
            return 0;
        }
        pressed = hit(mx, my);
        SetCapture(h);
        redraw();
        return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        if (slider_drag >= 0) { slider_drag = -1; redraw(); return 0; }
        int p = pressed;
        pressed = -1;
        if (p >= 0 && p == hit(mx, my)) activate(p);
        redraw();
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (dd.w < 0 && hover >= 0 && ws[hover].kind == K_CHOICE && ws[hover].enabled) {
            Widget& w = ws[hover];
            w.val = std::clamp(w.val + (GET_WHEEL_DELTA_WPARAM(wp) < 0 ? 1 : -1), 0, (int)w.opts.size() - 1);
            redraw();
        } else if (dd.w < 0 && hover >= 0 && ws[hover].kind == K_SLIDER) {
            Widget& w = ws[hover];
            w.val = std::clamp(w.val + (GET_WHEEL_DELTA_WPARAM(wp) < 0 ? -5 : 5), 0, w.vmax);
            redraw();
        }
        return 0;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN: {
        if (cap.act >= 0) {   // a capture takes the keyboard
            if (lp & (1 << 30)) return 0;   // auto-repeat of the key that started it
            if (wp == VK_ESCAPE) cancel_capture(L"Unchanged.");
            else if (cap.col == 1) {
                std::string n = input_key_name((int)wp);
                if (n.empty()) flash = L"That key cannot be bound; try another.", flash_tone = C::WARN_WASH, redraw();
                else finish_capture("key." + n);
            }
            return 0;
        }
        if (msg == WM_SYSKEYDOWN) break;
        bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (ctrl && wp == VK_TAB) key(shift ? KEY_TAB_PREV : KEY_TAB_NEXT);
        else if (ctrl && (wp == VK_NEXT || wp == VK_PRIOR)) key(wp == VK_PRIOR ? KEY_TAB_PREV : KEY_TAB_NEXT);
        else key((int)wp, shift);
        return 0;
    }
    case WM_DROPFILES: {
        char p[MAX_PATH];
        if (DragQueryFileA((HDROP)wp, 0, p, MAX_PATH)) {
            std::string s = p;
            set_page(PG_GAME);
            if (s.size() > 4 && _stricmp(s.c_str() + s.size() - 4, ".cue") == 0) set_disc(s);
            else flash = L"That is not a .cue file. Drop the .cue of your disc image.", flash_tone = C::BAD_WASH;
        }
        DragFinish((HDROP)wp);
        redraw();
        return 0;
    }
    case WM_TIMER:
        tick_wheel();
        poll_pad();
        return 0;
    case WM_DEVICECHANGE:
        wheel_devices_changed();
        hidpad_devices_changed();
        break;
    case WM_ACTIVATE: wheel_set_focus(LOWORD(wp) != WA_INACTIVE); break;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
        KillTimer(h, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void shot_pages(const char* prefix) {
    if (!wic) return;
    drop_target();
    const UINT pw = (UINT)W, ph = (UINT)H;
    IWICBitmap* bmp = nullptr;
    wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp);
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties();
    p.dpiX = p.dpiY = 96.0f;
    if (!bmp || FAILED(d2f->CreateWicBitmapRenderTarget(bmp, p, &rt))) { release(bmp); return; }
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->CreateSolidColorBrush(col(C::TEXT), &br);
    wstate.connected = wstate.ffb = true;   // a stand-in wheel for the Wheel page
    wstate.name = "Racing Wheel (sample)";
    wstate.steer = 0.3f, wstate.gas = 0.7f, wstate.brake = 0.2f, wstate.buttons = 1ull << 4;
    for (int n = 0; n <= PG_COUNT; n++) {
        page = n < PG_COUNT ? n : PG_CONTROLS;
        if (n == PG_COUNT) start_capture(3, 2);   // the prompt over the Controls page
        paint();
        cap.act = -1;
        std::wstring path = widen(prefix) + L"_" + std::to_wstring(n) + L".png";
        IWICStream* st = nullptr;
        IWICBitmapEncoder* enc = nullptr;
        IWICBitmapFrameEncode* fr = nullptr;
        if (SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
            SUCCEEDED(fr->Initialize(nullptr))) {
            fr->WriteSource(bmp, nullptr);
            fr->Commit();
            enc->Commit();
        }
        release(fr);
        release(enc);
        release(st);
    }
    drop_target();
    release(bmp);
}

}  // namespace

// Returns false if the user closed the launcher instead of starting the game.
bool run_launcher(const std::string& ini_path) {
    g_ini = ini_path;
    play = false;
    ws.clear(), cards.clear(), rows.clear();
    hover = pressed = focus = -1;
    page = PG_GAME;

    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2f)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dwf))) {
        MessageBoxA(nullptr, "Direct2D is not available on this system.", "Gran Turismo", MB_ICONERROR);
        return false;
    }
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));

    const wchar_t* disp = L"Bahnschrift";
    const wchar_t* ui = L"Segoe UI";
    f_title = make_font(disp, 31, DWRITE_FONT_WEIGHT_BOLD, true);
    f_sub = make_font(ui, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    f_state = make_font(disp, 21, DWRITE_FONT_WEIGHT_BOLD, true);
    f_ver = make_font(ui, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    f_tab = make_font(disp, 15, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
    f_card = make_font(disp, 15, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
    f_body = make_font(ui, 13, DWRITE_FONT_WEIGHT_NORMAL, false);
    f_bodyb = make_font(ui, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
    f_hint = make_font(ui, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    f_btn = make_font(ui, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
    f_play = make_font(disp, 22, DWRITE_FONT_WEIGHT_BOLD, true);
    f_link = make_font(disp, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);

    // size: the DPI scale, shrunk if the screen is too short for it
    HDC sdc = GetDC(nullptr);
    scale = GetDeviceCaps(sdc, LOGPIXELSY) / 96.0f;
    ReleaseDC(nullptr, sdc);
    RECT work;
    SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT fr{0, 0, 100, 100};
    AdjustWindowRect(&fr, style, FALSE);
    float avail = (float)(work.bottom - work.top - (fr.bottom - fr.top - 100) - 8);
    if (H * scale > avail) scale = std::max(0.6f, avail / H);

    WNDCLASSW wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(wc.hInstance, MAKEINTRESOURCE(1));
    wc.lpszClassName = L"GTRecompLauncher";
    RegisterClassW(&wc);

    RECT r{0, 0, (LONG)std::ceil(W * scale), (LONG)std::ceil(H * scale)};
    AdjustWindowRect(&r, style, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    wnd = CreateWindowW(L"GTRecompLauncher", L"Gran Turismo - Recompiled", style,
                        work.left + (work.right - work.left - ww) / 2, work.top + (work.bottom - work.top - wh) / 2, ww,
                        wh, nullptr, nullptr, wc.hInstance, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    COLORREF caption = RGB(0x1e, 0x26, 0x35);
    DwmSetWindowAttribute(wnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
    DragAcceptFiles(wnd, TRUE);

    build();
    // Debug: GT_LAUNCHER_SHOT=<prefix> writes every page (and a capture prompt) to <prefix>_<n>.png and quits.
    if (const char* shot = getenv("GT_LAUNCHER_SHOT")) {
        shot_pages(shot);
        DestroyWindow(wnd);
        wnd = nullptr;
        drop_target();
        return false;
    }
    ShowWindow(wnd, SW_SHOW);
    wheel_init(wnd);   // live wheel status, mapping and force feedback tests
    SetTimer(wnd, 1, 33, nullptr);

    MSG m;
    while (GetMessage(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessage(&m);
    }
    wheel_shutdown();   // the game opens it again on its own window
    cap = Capture{};
    slider_drag = -1;
    drop_target();
    for (IDWriteTextFormat** f : {&f_title, &f_sub, &f_state, &f_ver, &f_tab, &f_card, &f_body, &f_bodyb, &f_hint, &f_btn,
                                  &f_play, &f_link})
        release(*f);
    release(wic);
    release(dwf);
    release(d2f);
    UnregisterClassW(L"GTRecompLauncher", GetModuleHandle(nullptr));
    if (SUCCEEDED(co)) CoUninitialize();
    return play;
}
