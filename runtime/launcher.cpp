// The startup window, shown only when it is needed: the first run (or a disc
// image that cannot be used) to pick the disc, and when a newer release is
// out. Every other setting is on the game's own Options screen
// (options_pages.cpp). A custom-drawn Direct2D window: header with the
// game's status and version, the disc card, the update card (or a pointer to
// the Options screen), a status line and the Play button. Mouse, keyboard
// (arrows, Tab, Enter, Esc) and controller (D-pad / stick, A, B, Start) all
// work; a .cue or .chd file dropped on the window is taken as the disc image.
// Ported from the Destruction Derby 2 Enhanced launcher.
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
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "rt.h"
#include "gtversion.h"
#include "updater.h"
#include "jukebox.h"

std::string config_str(const char* key, const char* def);
int config_int(const char* key, int def);
bool config_set(const std::string& path, const std::string& section, const std::string& key, const std::string& value);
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

constexpr float W = 720;
float H = 580;   // taller while an update is offered (set_height)
constexpr float HEADER_H = 108, PAGE_Y = 126;
constexpr float CARD_X = 24, CARD_R = W - 24, LABEL_X = 48, CTRL_R = W - 48;
float PILL_T, PILL_B, PLAY_T, PLAY_B;
void set_height(float h) { H = h, PILL_T = H - 116, PILL_B = H - 82, PLAY_T = H - 64, PLAY_B = H - 16; }

enum Id { ID_NONE, ID_BROWSE, ID_FIND, ID_UPDATE, ID_SKIP, ID_ABOUT, ID_PLAY, ID_EU_ADD, ID_EU_DEL, ID_JP_ADD, ID_JP_DEL };
enum Kind { K_BUTTON, K_PLAY, K_LINK };

struct Widget {
    Kind kind;
    int id;
    D2D1_RECT_F r;
    std::wstring text;
    bool enabled = true;
};
struct Card { D2D1_RECT_F r; std::wstring title; };

// ------------------------------------------------------------------ state
std::string g_ini;
HWND wnd;
bool play, quit_for_update;
float scale = 1;
std::vector<Widget> ws;
std::vector<Card> cards;
int hover = -1, pressed = -1, focus = -1;
bool kb_nav;   // focus ring shown only after keyboard / controller use

std::string disc;
enum DiscState { DISC_OK, DISC_NONE, DISC_BAD } disc_state;
std::wstring disc_msg, disc_detail;
D2D1_RECT_F disc_box, update_box;

// The extra music discs (Europe, Japan): optional, for the Jukebox (jukebox.cpp).
// Saved to the ini as soon as they are chosen or removed.
bool in_game;            // opened from the game's Options (Music Discs): the game disc stays as it is
struct Extra { int region; std::string path; DiscState state = DISC_NONE; std::wstring msg; D2D1_RECT_F box{}; };
Extra extra[2] = {{MR_EUROPE}, {MR_JAPAN}};
constexpr float EXTRA_H = 176;

UpdateInfo uinfo;        // a newer release, when the check found one
// the update being fetched on a thread: download, then unpack (zip) or run the installer
enum UpPhase { UP_IDLE, UP_DOWNLOAD, UP_UNPACK, UP_DONE, UP_FAILED };
std::atomic<int> up_phase{UP_IDLE};
std::atomic<uint64_t> up_done{0}, up_total{0};
std::atomic<bool> up_cancel{false};
std::string up_err;      // written before up_phase becomes UP_FAILED
std::thread up_thread;
std::wstring flash;      // one-off status message
UINT32 flash_tone;

// ------------------------------------------------------------------ Direct2D
ID2D1Factory* d2f;
IDWriteFactory* dwf;
IWICImagingFactory* wic;
ID2D1RenderTarget* rt;   // the window's, or a bitmap's for GT_LAUNCHER_SHOT
ID2D1SolidColorBrush* br;
ID2D1Bitmap* icon_bmp;
IDWriteTextFormat *f_title, *f_sub, *f_state, *f_ver, *f_card, *f_body, *f_bodyb, *f_hint, *f_btn, *f_play, *f_link;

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
          float alpha = 1, bool clip = true) {
    f->SetTextAlignment(a == LEFT ? DWRITE_TEXT_ALIGNMENT_LEADING
                        : a == CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
    f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, B(c, alpha), clip ? D2D1_DRAW_TEXT_OPTIONS_CLIP : D2D1_DRAW_TEXT_OPTIONS_NONE);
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
void redraw() { InvalidateRect(wnd, nullptr, FALSE); }

bool exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// A complete image: is it Gran Turismo at all? (Another game's .cue / .chd.)
void check_contents() {
    if (disc_state == DISC_OK && !disc_is_gran_turismo(disc)) {
        disc_state = DISC_BAD;
        disc_msg = L"This is not Gran Turismo (USA, SCUS-94194).";
    }
}

// The .cue must exist and every file it lists must be beside it (a .chd is one file).
void check_disc() {
    disc_detail = widen(disc);
    if (disc.empty()) {
        disc_state = DISC_NONE;
        disc_msg = L"Choose your disc image to begin.";
        disc_detail = L"The .cue or .chd file of Gran Turismo (USA, Rev 1), or drop it on this window.";
        return;
    }
    if (disc == config_str("launcher.disc_rejected", "")) {
        disc_state = DISC_BAD;
        disc_msg = L"This is not Gran Turismo (USA, SCUS-94194).";
        return;
    }
    FILE* f = fopen(disc.c_str(), "rb");
    if (!f) {
        disc_state = DISC_BAD;
        disc_msg = L"The disc image is not where it was.";
        return;
    }
    if (disc_is_chd(disc)) {
        fclose(f);
        disc_state = DISC_OK;
        disc_msg = L"Your disc image is ready. No disc is needed in the drive.";
        check_contents();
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
        disc_msg = L"This file is not a disc image's .cue sheet or a .chd.";
    } else if (!missing.empty()) {
        disc_state = DISC_BAD;
        disc_msg = L"Part of the disc image is missing: " + widen(missing);
    } else {
        disc_state = DISC_OK;
        disc_msg = L"Your disc image is ready. No disc is needed in the drive.";
        check_contents();
    }
}

void set_disc(const std::string& p) {
    disc = p;
    check_disc();
    if (Widget* w = find(ID_PLAY)) w->enabled = disc_state == DISC_OK;
    redraw();
}

void check_extra(Extra& e) {
    if (e.path.empty()) {
        e.state = DISC_NONE;
        e.msg = L"Not added.";
        return;
    }
    std::string why;
    int r = music_disc_region(e.path, &why);
    if (r == e.region) {
        e.state = DISC_OK;
        e.msg = widen(e.path.substr(e.path.find_last_of("\\/") + 1));
    } else {
        e.state = DISC_BAD;
        e.msg = r < 0 ? widen(why) : L"This is the " + widen(music_region_name(r)) + L" disc, not the " + widen(music_region_name(e.region)) + L" one.";
    }
}

void save_extra(Extra& e) { config_set(g_ini, "game", music_disc_key(e.region), e.path); }

// A chosen image: into the slot of its region (a Japanese disc picked for
// Europe goes to Japan). Returns false if it is no extra disc at all.
bool set_extra(int slot, const std::string& p) {
    std::string why;
    int r = music_disc_region(p, &why);
    if (r == MR_USA) {
        flash = L"That is the USA disc: it is already your game disc.", flash_tone = C::WARN_WASH;
        return false;
    }
    if (r < 0) {
        flash = widen(why) + L" Choose the European or Japanese Gran Turismo disc.", flash_tone = C::BAD_WASH;
        return false;
    }
    Extra& e = extra[r == MR_JAPAN ? 1 : 0];
    e.path = p;
    check_extra(e);
    save_extra(e);
    flash = widen(music_region_name(r)) + L" disc added: its race music is in the Jukebox.", flash_tone = C::GOOD_WASH;
    if (slot >= 0 && &e != &extra[slot]) flash = L"That is the " + widen(music_region_name(r)) + L" disc: added there.";
    if (Widget* w = find(r == MR_JAPAN ? ID_JP_DEL : ID_EU_DEL)) w->enabled = true;
    redraw();
    return true;
}

void browse_extra(int slot) {
    Extra& e = extra[slot];
    char path[MAX_PATH] = {};
    snprintf(path, sizeof path, "%s", (e.path.empty() ? disc : e.path).c_str());
    OPENFILENAMEA o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = wnd;
    o.lpstrFilter = "Disc image (*.cue, *.chd)\0*.cue;*.chd\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    std::string title = std::string("Choose your Gran Turismo (") + music_region_name(e.region) + ") disc image";
    o.lpstrTitle = title.c_str();
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&o)) set_extra(slot, path);
}

void remove_extra(int slot) {
    Extra& e = extra[slot];
    e.path.clear();
    check_extra(e);
    save_extra(e);
    flash = widen(music_region_name(e.region)) + L" disc removed.", flash_tone = 0;
    if (Widget* w = find(slot ? ID_JP_DEL : ID_EU_DEL)) w->enabled = false;
}

void browse() {
    char path[MAX_PATH] = {};
    snprintf(path, sizeof path, "%s", disc.c_str());
    OPENFILENAMEA o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = wnd;
    o.lpstrFilter = "Disc image (*.cue, *.chd)\0*.cue;*.chd\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = "Choose your Gran Turismo (USA) disc image";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&o)) set_disc(path);
}


// ------------------------------------------------------------------ layout
Widget& add(Kind k, int id, D2D1_RECT_F r, const std::wstring& t) {
    ws.push_back({k, id, r, t});
    return ws.back();
}

void build() {
    disc = config_str("game.disc", "");
    if (disc.size() >= 2 && disc.front() == '"' && disc.back() == '"') disc = disc.substr(1, disc.size() - 2);
    if (disc.empty()) disc = find_disc();
    check_disc();

    float y = PAGE_Y;
    cards.push_back({Rf(CARD_X, y, CARD_R, y + 150), L"YOUR GAME DISC"});
    disc_box = Rf(LABEL_X, y + 46, CTRL_R, y + 138);
    add(K_BUTTON, ID_BROWSE, Rf(CTRL_R - 180, y + 56, CTRL_R - 14, y + 88), L"Choose image...").enabled = !in_game;
    add(K_BUTTON, ID_FIND, Rf(CTRL_R - 180, y + 96, CTRL_R - 14, y + 128), L"Search again").enabled = !in_game;
    y += 150 + 16;
    // the extra music discs
    cards.push_back({Rf(CARD_X, y, CARD_R, y + EXTRA_H), L"EXTRA MUSIC DISCS  (OPTIONAL)"});
    for (int i = 0; i < 2; i++) {
        Extra& e = extra[i];
        e.path = config_str((std::string("game.") + music_disc_key(e.region)).c_str(), "");
        if (e.path.size() >= 2 && e.path.front() == '"' && e.path.back() == '"') e.path = e.path.substr(1, e.path.size() - 2);
        check_extra(e);
        float t = y + 66 + 52 * i;
        e.box = Rf(LABEL_X, t, CTRL_R, t + 44);
        add(K_BUTTON, i ? ID_JP_ADD : ID_EU_ADD, Rf(CTRL_R - 204, t + 7, CTRL_R - 104, t + 37), L"Choose...");
        add(K_BUTTON, i ? ID_JP_DEL : ID_EU_DEL, Rf(CTRL_R - 96, t + 7, CTRL_R - 10, t + 37), L"Remove").enabled = !e.path.empty();
    }
    y += EXTRA_H + 16;
    float bottom = PILL_T - 24;
    if (in_game) {
    } else if (uinfo.newer) {
        cards.push_back({Rf(CARD_X, y, CARD_R, bottom), L"UPDATE AVAILABLE"});
        update_box = Rf(LABEL_X, y + 46, CTRL_R, bottom - 12);
        add(K_BUTTON, ID_UPDATE, Rf(CTRL_R - 180, bottom - 50, CTRL_R - 14, bottom - 18),
            uinfo.asset_url.empty() ? L"Get the update" : L"Install update");
        add(K_BUTTON, ID_SKIP, Rf(CTRL_R - 360, bottom - 50, CTRL_R - 194, bottom - 18), L"Skip this version");
    } else {
        cards.push_back({Rf(CARD_X, y, CARD_R, bottom), L"SETTINGS"});
        update_box = Rf(LABEL_X, y + 46, CTRL_R, bottom - 12);
    }
    add(K_LINK, ID_ABOUT, Rf(CARD_X + 14, PLAY_T + 8, CARD_X + 14 + text_width(L"About", f_link) + 4, PLAY_B - 8), L"About");
    add(K_PLAY, ID_PLAY, Rf(W - 24 - 232, PLAY_T, W - 24, PLAY_B), in_game ? L"Back to Game" : L"Play");
    find(ID_PLAY)->enabled = in_game || disc_state == DISC_OK;
    focus = (int)(find(in_game ? (extra[0].state == DISC_OK ? ID_JP_ADD : ID_EU_ADD)
                       : disc_state == DISC_OK ? (uinfo.newer ? ID_UPDATE : ID_PLAY) : ID_BROWSE) - ws.data());
}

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

    std::wstring st = in_game ? L"MUSIC DISCS" : disc_state != DISC_OK ? L"DISC NEEDED" : uinfo.newer ? L"UPDATE OUT" : L"READY TO RACE";
    text(st, f_state, Rf(sx - 20, 18, W - 24, 50), disc_state == DISC_OK && !uinfo.newer ? C::LIT : C::ACCENT, RIGHT, false, 1,
         false);   // the italic's overhang is not cut off
    text(L"version " + widen(GT_VERSION), f_ver, Rf(sx - 20, 50, W - 24, 68), C::DIM, RIGHT);
}

void paint_card(const Card& c) {
    round_rect(c.r, 8, C::CARD, C::CARD_EDGE);
    text(c.title, f_card, Rf(c.r.left + 24, c.r.top + 12, c.r.right - 24, c.r.top + 40), C::TEXT);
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

void paint_extra_boxes() {
    const Card* card = nullptr;
    for (const Card& c : cards)
        if (c.title.rfind(L"EXTRA", 0) == 0) card = &c;
    if (!card) return;
    text(L"Their own race music, for the Jukebox on the game's Options screen. Add either, both or neither.",
         f_hint, Rf(LABEL_X, card->r.top + 38, CTRL_R, card->r.top + 58), C::DIM);
    for (const Extra& e : extra) {
        const D2D1_RECT_F& b = e.box;
        UINT32 wash = e.state == DISC_OK ? C::GOOD_WASH : e.state == DISC_NONE ? C::PANEL : C::BAD_WASH;
        UINT32 edge = e.state == DISC_OK ? C::GOOD_EDGE : e.state == DISC_NONE ? C::CTRL_EDGE : C::BAD_EDGE;
        round_rect(b, 6, wash, edge);
        if (e.state == DISC_OK) check_mark(b.left + 14, b.top + 13, 16, C::GOOD);
        else if (e.state == DISC_BAD) cross_mark(b.left + 16, b.top + 16, 12, C::BAD);
        else rt->DrawEllipse(D2D1::Ellipse({b.left + 22, b.top + 22}, 7, 7), B(C::DIM), 1.6f);
        float tx = b.left + 44, tr = b.right - 214;
        text(widen(music_region_name(e.region)) + (e.region == MR_JAPAN ? L"  (SCPS-10045)" : L"  (SCES-00984)"), f_bodyb,
             Rf(tx, b.top + 3, tr, b.top + 23), C::LIT);
        text(e.msg, f_hint, Rf(tx, b.top + 22, tr, b.top + 41), e.state == DISC_BAD ? C::BAD : e.state == DISC_OK ? C::TEXT : C::DIM);
    }
}

// First lines of the release notes, Markdown marks dropped.
std::wstring notes_excerpt(const std::string& md, int max_lines) {
    std::wstring out;
    int n = 0;
    size_t p = 0;
    while (p < md.size() && n < max_lines) {
        size_t e = md.find('\n', p);
        std::string l = md.substr(p, e == std::string::npos ? std::string::npos : e - p);
        p = e == std::string::npos ? md.size() : e + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        size_t s = l.find_first_not_of(" \t#>*-");
        if (s == std::string::npos) continue;
        l = l.substr(s);
        std::string c;
        for (char ch : l)
            if (ch != '*' && ch != '`' && ch != '_') c += ch;
        out += (out.empty() ? L"" : L"\n") + std::wstring(L"\x2022  ") + widen(c, CP_UTF8);
        n++;
    }
    return out;
}

void paint_update_box() {
    const D2D1_RECT_F& b = update_box;
    if (in_game) return;
    if (!uinfo.newer) {
        // where the settings went
        text(L"Every setting is on the game's Options screen.", f_bodyb, Rf(b.left, b.top, b.right, b.top + 22), C::LIT);
        text(L"On the title screen choose Options, then press Left or Right past the game's own pages: Game "
             L"Settings, Display, Picture Quality, Driving Controls, Menu Controls, Racing Wheel, Jukebox and Music Discs follow them.",
             f_body, Rf(b.left, b.top + 28, b.right, b.top + 80), C::TEXT, LEFT, true);
        text(L"This window only comes back to choose another disc image or to offer an update.",
             f_hint, Rf(b.left, b.top + 84, b.right, b.bottom + 8), C::DIM, LEFT, true);
        return;
    }
    std::wstring head = L"Version " + widen(uinfo.version) + L" is out. You have " + widen(GT_VERSION) + L".";
    text(head, f_bodyb, Rf(b.left, b.top, b.right, b.top + 22), C::LIT);
    if (!uinfo.title.empty() && uinfo.title != uinfo.version && uinfo.title != "v" + uinfo.version)
        text(widen(uinfo.title, CP_UTF8), f_body, Rf(b.left, b.top + 24, b.right, b.top + 44), C::ACCENT);
    float ny = b.top + 28;
    if (!uinfo.title.empty() && uinfo.title != uinfo.version && uinfo.title != "v" + uinfo.version) ny += 22;
    text(notes_excerpt(uinfo.notes, 4), f_hint, Rf(b.left, ny + 4, b.right, b.bottom - 44), C::TEXT, LEFT, true);
    int ph = up_phase;
    if (ph == UP_DOWNLOAD || ph == UP_UNPACK || ph == UP_DONE) {
        // progress bar left of the buttons
        uint64_t d = up_done, t = up_total;
        float f = t ? std::min(1.0f, (float)((double)d / (double)t)) : 0;
        D2D1_RECT_F bar = Rf(b.left, b.bottom - 34, CTRL_R - 380, b.bottom - 24);
        round_rect(bar, 4, C::PANEL, C::CTRL_EDGE);
        if (f > 0) {
            ID2D1LinearGradientBrush* g = gradient({bar.left, 0}, {bar.right, 0}, C::PRIME_HI, C::ACCENT);
            rt->FillRoundedRectangle({Rf(bar.left + 1, bar.top + 1, bar.left + 1 + (bar.right - bar.left - 2) * f, bar.bottom - 1), 3, 3}, g);
            g->Release();
        }
    }
}

void paint_widget(int i) {
    const Widget& w = ws[i];
    bool hv = i == hover && w.enabled, pr = i == pressed && hv, en = w.enabled;
    switch (w.kind) {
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
    }
}

void paint_focus() {
    if (!kb_nav || focus < 0 || focus >= (int)ws.size() || !ws[focus].enabled) return;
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
    if (in_game) return L"Discs are saved as you choose them. Back to Game when you are done.";
    if (disc_state != DISC_OK) {
        tone = disc_state == DISC_BAD ? C::BAD_WASH : 0;
        return disc_state == DISC_NONE ? L"Choose your disc image to begin." : L"Choose another disc image.";
    }
    return uinfo.newer ? L"Install the update, or press Play to race with this version." : L"Ready. Press Play to start the game.";
}

void paint_footer() {
    float l = CARD_X + 8, r = CARD_R - 8, t = PILL_T - 14, b = PILL_T - 6;
    fill_poly({{l + 8, t}, {r + 8, t}, {r, b}, {l, b}}, B(C::CTRL));
    if (disc_state == DISC_OK) {
        ID2D1LinearGradientBrush* g = gradient({l, 0}, {r, 0}, 0x4a5568, C::ACCENT);
        fill_poly({{l + 8, t}, {r + 8, t}, {r, b}, {l, b}}, g);
        g->Release();
    }
    UINT32 tone;
    std::wstring s = status_line(tone);
    float pw = std::max(420.0f, text_width(s, f_body) + 48);
    D2D1_RECT_F pill = Rf(W / 2 - pw / 2, PILL_T + 4, W / 2 + pw / 2, PILL_B + 4);
    UINT32 edge = tone == C::BAD_WASH ? C::BAD_EDGE : tone == C::GOOD_WASH ? C::GOOD_EDGE : tone == C::WARN_WASH ? C::WARN_EDGE : 0;
    round_rect(pill, 6, tone ? tone : C::PANEL, edge);
    text(s, f_body, pill, tone ? C::LIT : C::TEXT, CENTER);
}

void paint() {
    if (!make_target()) return;
    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->Clear(col(C::BG));
    paint_header();
    for (const Card& c : cards) paint_card(c);
    paint_disc_box();
    paint_extra_boxes();
    paint_update_box();
    for (int i = 0; i < (int)ws.size(); i++) paint_widget(i);
    paint_footer();
    paint_focus();
    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) drop_target();
}

// ------------------------------------------------------------------ behaviour
void about() {
    std::wstring s =
        L"Gran Turismo - Recompiled\nversion " + widen(GT_VERSION) +
        L"\n\nAn unofficial static recompilation of Gran Turismo (PlayStation, 1998) for Windows.\n\n"
        L"A fan project. It is not made, endorsed or supported by Sony Interactive Entertainment or "
        L"Polyphony Digital and has no connection with them. Gran Turismo is a trademark of its owners.\n\n"
        L"Bring your own disc: this program contains no game data. It reads the data from your own copy of the "
        L"North American disc (SCUS-94194, Rev 1), as a .cue/.bin or .chd image.";
    MessageBoxW(wnd, s.c_str(), L"About", MB_OK | MB_ICONINFORMATION);
}

void launch_play() {
    if (in_game) { play = true; DestroyWindow(wnd); return; }
    if (disc_state != DISC_OK) {
        flash = L"Choose your disc image first.", flash_tone = C::BAD_WASH;
        redraw();
        return;
    }
    config_set(g_ini, "game", "disc", disc);
    play = true;
    DestroyWindow(wnd);
}

bool updating() { int p = up_phase; return p == UP_DOWNLOAD || p == UP_UNPACK || p == UP_DONE; }

// Buttons that would get in the way are off while the update is fetched.
void enable_for_update() {
    bool busy = updating();
    for (int id : {ID_BROWSE, ID_FIND, ID_UPDATE, ID_SKIP, ID_PLAY})
        if (Widget* w = find(id)) w->enabled = !busy && (id != ID_PLAY || disc_state == DISC_OK);
}

std::wstring megabytes(uint64_t b) {
    wchar_t s[32];
    swprintf(s, 32, L"%.0f MB", b / 1048576.0);
    return s;
}

// The update: the release's zip (a portable copy) or installer (an installed
// one) is downloaded and put in place on a thread; with neither, its page opens.
void get_update() {
    if (!uinfo.asset_url.empty()) {
        if (up_thread.joinable()) up_thread.join();
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        std::wstring dir = std::wstring(tmp) + L"GTEnhanced";
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring name = widen(uinfo.asset_name);
        for (wchar_t& c : name)
            if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
        std::wstring dest = dir + L"\\" + name;
        up_done = 0, up_total = uinfo.asset_size, up_cancel = false, up_err.clear();
        up_phase = UP_DOWNLOAD;
        enable_for_update();
        flash = L"Downloading the update...", flash_tone = 0;
        UpdateInfo u = uinfo;
        up_thread = std::thread([u, dest] {
            std::string err;
            bool ok = update_download(u, dest, [](uint64_t d, uint64_t t) {
                up_done = d, up_total = t;
                return !up_cancel.load();
            }, err);
            if (ok && u.asset_is_zip) {
                up_done = 0, up_total = 1, up_phase = UP_UNPACK;
                ok = update_apply_zip(dest, [](uint64_t d, uint64_t t) { up_done = d, up_total = t; }, err);
                if (ok && !update_restart()) ok = false, err = "The update is in place, but the game could not be started again. Start it yourself.";
            } else if (ok && !update_run_installer(dest)) {
                ok = false, err = "The installer could not be started.";
            }
            up_err = err;
            up_phase = ok ? UP_DONE : UP_FAILED;
        });
        redraw();
        return;
    }
    if (!uinfo.page_url.empty())
        ShellExecuteW(wnd, L"open", widen(uinfo.page_url, CP_UTF8).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    flash = L"The release page is open in your browser.", flash_tone = C::GOOD_WASH;
    redraw();
}

void command(int id) {
    flash.clear();
    switch (id) {
    case ID_BROWSE: browse(); break;
    case ID_FIND: {
        std::string d = find_disc();
        if (d.empty()) flash = L"No disc image found next to the program. Choose it instead.", flash_tone = C::BAD_WASH;
        else set_disc(d), flash = L"Found " + widen(d.substr(d.find_last_of("\\/") + 1)), flash_tone = C::GOOD_WASH;
        break;
    }
    case ID_UPDATE: get_update(); return;
    case ID_SKIP:
        config_set(g_ini, "update", "skip", uinfo.version);
        flash = L"Version " + widen(uinfo.version) + L" will not be offered again.", flash_tone = C::GOOD_WASH;
        if (Widget* w = find(ID_SKIP)) w->enabled = false;
        break;
    case ID_ABOUT: about(); break;
    case ID_EU_ADD: browse_extra(0); break;
    case ID_JP_ADD: browse_extra(1); break;
    case ID_EU_DEL: remove_extra(0); break;
    case ID_JP_DEL: remove_extra(1); break;
    case ID_PLAY: launch_play(); return;
    }
    redraw();
}

void activate(int i) {
    if (i < 0 || i >= (int)ws.size() || !ws[i].enabled) return;
    focus = i;
    command(ws[i].id);
}

void move_focus(int d) {
    std::vector<int> o;
    for (int i = 0; i < (int)ws.size(); i++)
        if (ws[i].enabled) o.push_back(i);
    if (o.empty()) return;
    auto it = std::find(o.begin(), o.end(), focus);
    int k = it == o.end() ? (d > 0 ? -1 : 0) : (int)(it - o.begin());
    k = (k + d + (int)o.size()) % (int)o.size();
    focus = o[k];
    redraw();
}

enum { KEY_START = 0x10000 };

void key(int k, bool shift = false) {
    kb_nav = true;
    switch (k) {
    case VK_TAB: move_focus(shift ? -1 : 1); break;
    case VK_UP: case VK_LEFT: move_focus(-1); break;
    case VK_DOWN: case VK_RIGHT: move_focus(1); break;
    case VK_RETURN: case VK_SPACE: activate(focus); return;
    case KEY_START: launch_play(); return;
    case VK_ESCAPE:
        if (up_phase == UP_DOWNLOAD) { up_cancel = true; return; }   // Esc stops the download
        if (up_phase != UP_UNPACK) DestroyWindow(wnd);
        return;
    }
    redraw();
}

// Controller: D-pad / left stick move, A select, Start plays.
WORD pad_prev = 0xFFFF;   // buttons held when the window opened are not presses
void poll_pad() {
    WORD& prev = pad_prev;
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
    if (GetForegroundWindow() != wnd) { prev = b; return; }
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
    if (IsWindow(wnd) && (down & XINPUT_GAMEPAD_START)) key(KEY_START);
}

int hit(float x, float y) {
    for (int i = (int)ws.size() - 1; i >= 0; i--)
        if (inside(ws[i].r, x, y)) return i;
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
        int nh = hit(mx, my);
        if (nh != hover) hover = nh, redraw();
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hover != -1) hover = -1, redraw();
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursor(nullptr, hover >= 0 && ws[hover].enabled ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
        kb_nav = false;
        pressed = hit(mx, my);
        SetCapture(h);
        redraw();
        return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        int p = pressed;
        pressed = -1;
        if (p >= 0 && p == hit(mx, my)) activate(p);
        if (IsWindow(h)) redraw();
        return 0;
    }
    case WM_KEYDOWN:
        key((int)wp, GetKeyState(VK_SHIFT) < 0);
        return 0;
    case WM_DROPFILES: {
        char p[MAX_PATH];
        if (DragQueryFileA((HDROP)wp, 0, p, MAX_PATH)) {
            std::string s = p;
            const char* ext = s.size() > 4 ? s.c_str() + s.size() - 4 : "";
            int region = (_stricmp(ext, ".cue") == 0 || _stricmp(ext, ".chd") == 0) ? music_disc_region(s, nullptr) : -2;
            if (region == MR_EUROPE || region == MR_JAPAN) set_extra(-1, s);
            else if (region != -2 && in_game) flash = L"Drop the European or Japanese disc's .cue or .chd here.", flash_tone = C::BAD_WASH;
            else if (region != -2) set_disc(s), flash.clear();
            else flash = L"That is not a .cue or .chd file. Drop the .cue or .chd of your disc image.", flash_tone = C::BAD_WASH;
        }
        DragFinish((HDROP)wp);
        redraw();
        return 0;
    }
    case WM_TIMER: {
        int ph = up_phase;
        if (ph == UP_DOWNLOAD) {
            uint64_t d = up_done, t = up_total;
            flash = L"Downloading the update... " + megabytes(d) + (t ? L" of " + megabytes(t) : L""), flash_tone = 0;
            redraw();
        } else if (ph == UP_UNPACK) {
            flash = L"Installing the update...", flash_tone = 0;
            redraw();
        } else if (ph == UP_DONE) {
            up_phase = UP_IDLE;
            quit_for_update = true;   // the new version is already starting
            DestroyWindow(h);
            return 0;
        } else if (ph == UP_FAILED) {
            up_phase = UP_IDLE;
            if (up_thread.joinable()) up_thread.join();
            flash = widen(up_err.empty() ? std::string("The update could not be installed.") : up_err, CP_UTF8),
            flash_tone = up_err == "Cancelled." ? 0 : C::BAD_WASH;
            enable_for_update();
            redraw();
        }
        if (!updating()) poll_pad();
        return 0;
    }
    case WM_CLOSE:
        if (up_phase == UP_UNPACK) return 0;   // files are being replaced: wait for it
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (HWND o = GetWindow(h, GW_OWNER)) EnableWindow(o, TRUE);   // before it goes, so the game gets the focus back
        KillTimer(h, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// Debug: the window drawn into a PNG (GT_LAUNCHER_SHOT).
void shot(const char* path_utf8) {
    if (!wic) return;
    drop_target();
    IWICBitmap* bmp = nullptr;
    wic->CreateBitmap((UINT)W, (UINT)H, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp);
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties();
    p.dpiX = p.dpiY = 96.0f;
    if (!bmp || FAILED(d2f->CreateWicBitmapRenderTarget(bmp, p, &rt))) { release(bmp); return; }
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->CreateSolidColorBrush(col(C::TEXT), &br);
    make_icon_bitmap();
    paint();
    std::wstring path = widen(path_utf8);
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
    drop_target();
    release(bmp);
}

}  // namespace

// Can the game start without the window: a disc image that looks usable (a
// .cue whose files are all there or a .chd, not one the game turned down)?
bool launcher_disc_ready() {
    disc = config_str("game.disc", "");
    if (disc.size() >= 2 && disc.front() == '"' && disc.back() == '"') disc = disc.substr(1, disc.size() - 2);
    // the first run: the window comes up (with any image found beside the
    // program already filled in), and Play saves the choice
    if (disc.empty()) return false;
    check_disc();
    return disc_state == DISC_OK;
}

// The game turned the disc image down (not Gran Turismo USA): the window shows next time.
void launcher_disc_rejected(const std::string& path) { config_set("gtrecomp.ini", "launcher", "disc_rejected", path); }

// Returns false if the user closed the window instead of starting the game
// (or an update is being installed). `update`: a newer release to offer, or null.
static bool run_window(const std::string& ini_path, const UpdateInfo* update, HWND owner);
bool run_launcher(const std::string& ini_path, const UpdateInfo* update) {
    in_game = dev_env("GT_LAUNCHER_MUSIC") != nullptr;   // debug: the Music Discs window, as from the game
    return run_window(ini_path, update, nullptr);
}
// From the game's Options (Music Discs): the extra discs only, over the game's
// window, which waits. Returns when it closes; the discs are in the ini.
void run_music_discs_launcher(const std::string& ini_path, void* owner) {
    in_game = true;
    if (owner) EnableWindow((HWND)owner, FALSE);
    run_window(ini_path, nullptr, (HWND)owner);
    if (owner) {
        EnableWindow((HWND)owner, TRUE);
        SetForegroundWindow((HWND)owner);
    }
    in_game = false;
}

static bool run_window(const std::string& ini_path, const UpdateInfo* update, HWND owner) {
    g_ini = ini_path;
    pad_prev = 0xFFFF;
    play = quit_for_update = false;
    ws.clear(), cards.clear();
    hover = pressed = focus = -1;
    uinfo = update ? *update : UpdateInfo{};
    flash.clear();
    set_height(in_game ? 618 : uinfo.newer ? 650 + EXTRA_H + 16 : 580 + EXTRA_H + 16);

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
                        wh, owner, nullptr, wc.hInstance, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    COLORREF caption = RGB(0x1e, 0x26, 0x35);
    DwmSetWindowAttribute(wnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
    DragAcceptFiles(wnd, TRUE);

    build();
    // Debug: GT_LAUNCHER_SHOT=<file.png> draws the window into it and quits.
    if (const char* s = dev_env("GT_LAUNCHER_SHOT")) {
        shot(s);
        DestroyWindow(wnd);
        wnd = nullptr;
        return false;
    }
    ShowWindow(wnd, SW_SHOW);
    SetTimer(wnd, 1, 33, nullptr);

    MSG m;
    while (GetMessage(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessage(&m);
    }
    up_cancel = true;   // the window closed while downloading
    if (up_thread.joinable()) up_thread.join();
    up_phase = UP_IDLE;
    drop_target();
    for (IDWriteTextFormat** f : {&f_title, &f_sub, &f_state, &f_ver, &f_card, &f_body, &f_bodyb, &f_hint, &f_btn, &f_play, &f_link})
        release(*f);
    release(wic);
    release(dwf);
    release(d2f);
    UnregisterClassW(L"GTRecompLauncher", GetModuleHandle(nullptr));
    if (SUCCEEDED(co)) CoUninitialize();
    return play && !quit_for_update;
}
