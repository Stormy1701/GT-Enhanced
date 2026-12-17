// Hybrid renderer: the software rasterizer keeps authoritative native VRAM
// (readbacks, render-to-texture, 24-bit FMV frames), while every primitive is
// also drawn by D3D11 into a high-resolution VRAM-shaped render target that is
// presented at the configured output resolution and aspect ratio.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <vector>
#include "gameplay.h"
bool hd_write_png(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h);
bool write_jpeg_scaled(const std::string& path, const uint8_t* bgra, int w, int h, int pitch, int ow, int oh, float quality);
#include "preview_video.h"
#include "hd_assets.h"
#include "hud_hd.h"
#include "gt_sky.h"
#include "gt_controls.h"
#include "gt_hud.h"
#include "pgxp.h"
#include "render.h"
#include "rt.h"
#include "ui.h"
#include "front_end.h"
#include "news.h"


int config_int(const char* key, int def);
void gte_stats_dump();
void soft_dump_bmp(const char* path, bool whole_vram);
extern bool g_capture_next;
extern std::string g_capture_path;
extern std::string g_gameshot_path;   // custom_race.cpp (GT_CARSHOTS)
extern float g_gameshot_rect[4];

// Debug (GT_HOSTLOG): host time per bucket (cpu.cpp prof_*)
struct ProfScope {
    int k; uint64_t t0;
    explicit ProfScope(int k_) : k(k_), t0(prof_now()) {}
    ~ProfScope() { prof_add(k, t0); }
};

namespace {
volatile bool g_settings_changed = false;   // render_settings_changed (Options screen)

const char* kShaderSrc = R"HLSL(
cbuffer Present : register(b0) {
    float4 src_rect;     // RT uv: x0, y0, x1, y1
    int4   disp;         // display x, y, w, h (native VRAM units) for 24-bit
    float4 scale;        // sx, sy, mode (0 rt, 1 24bit), unused
};
// The VRAM window the target covers: the full 1024x512 for the VRAM-shaped
// target, the frame buffers alone for the supersampled front-end layer.
cbuffer Window : register(b1) {
    float4 vwin;         // VRAM x, y, w, h
};
Texture2D<uint> vram : register(t0);
Texture2D<float4> rt : register(t1);
Texture2D<float> font : register(t2);     // HD text: vector font coverage atlas
Texture2D<float4> hdtex : register(t3);   // HD replacement artwork (premultiplied)
SamplerState lin : register(s0);

struct VSIn {
    float2 pos : POSITION;
    float  w   : TEXCOORD1;
    float4 col : COLOR;
    float2 uv  : TEXCOORD0;
    uint   tex : TEXCOORD2;
    uint   win : TEXCOORD3;
    uint   box : TEXCOORD4;
};
struct PSIn {
    float4 pos : SV_Position;
    float4 col : COLOR;
    float2 uv  : TEXCOORD0;
    nointerpolation uint tex : TEXCOORD2;
    nointerpolation uint win : TEXCOORD3;
    nointerpolation uint box : TEXCOORD4;
    float skyz : TEXCOORD5;   // HD sky: z of the view direction (x, y in uv)
};
// Positions go to the rasterizer exactly as given (w = 1) and perspective-
// correct interpolation is done by hand: attributes divided by w here, and
// multiplied back per pixel. Passing w in SV_Position made the GPU compute
// x * w / w, which lands a corner a few 1e-5 px apart in two triangles with
// different w (or one affine, one perspective) - enough to drop single
// pixels along the shared edge (dotted black seams across the road).
struct PSRaw {
    float4 pos : SV_Position;
    float4 col : COLOR;
    float2 uv  : TEXCOORD0;
    nointerpolation uint tex : TEXCOORD2;
    nointerpolation uint win : TEXCOORD3;
    nointerpolation uint box : TEXCOORD4;
    float skyz : TEXCOORD5;
    float q    : TEXCOORD6;   // 1 / w
};

PSRaw vs_main(VSIn i) {
    PSRaw o;
    float x = (i.pos.x - vwin.x) / vwin.z * 2.0 - 1.0;
    float y = 1.0 - (i.pos.y - vwin.y) / vwin.w * 2.0;
    float q = 1.0 / i.w;
    o.pos = float4(x, y, 0.0, 1.0);
    o.col = i.col * q;
    o.uv = i.uv * q;
    o.tex = i.tex;
    o.win = i.win;
    o.box = i.box;
    o.skyz = asfloat(i.box) * q;
    o.q = q;
    return o;
}

uint V(int2 p) { return vram.Load(int3(p.x & 1023, p.y & 511, 0)); }
float3 c15(uint c) { return float3(c & 31, (c >> 5) & 31, (c >> 10) & 31) / 31.0; }

// One texel of the primitive's texture (window, page and CLUT applied).
uint fetch(int2 uv, uint t, uint w) {
    uv &= 255;
    int mx = (w & 31) * 8, my = ((w >> 5) & 31) * 8, ox = ((w >> 10) & 31) * 8, oy = ((w >> 15) & 31) * 8;
    uv.x = (uv.x & ~mx) | (ox & mx);
    uv.y = (uv.y & ~my) | (oy & my);
    int tpx = (t & 15) * 64, tpy = ((t >> 4) & 1) * 256;
    uint depth = (t >> 5) & 3;
    int cx = ((t >> 7) & 63) * 16, cy = (t >> 13) & 511;
    if (depth == 0) {
        uint wd = V(int2(tpx + (uv.x >> 2), tpy + uv.y));
        return V(int2(cx + ((wd >> ((uv.x & 3) * 4)) & 15), cy));
    } else if (depth == 1) {
        uint wd = V(int2(tpx + (uv.x >> 1), tpy + uv.y));
        return V(int2(cx + ((wd >> ((uv.x & 1) * 8)) & 255), cy));
    }
    return V(int2(tpx + uv.x, tpy + uv.y));
}

// 3D primitives keep their texel inside their own uv rectangle: with sub-pixel
// positions and perspective-correct interpolation the uv at an edge (and the
// footprint averaged for a distant polygon) can reach one texel past it, and
// the neighbouring texture on the page bled in (green lines along the seams
// of distant road on Black Sail Valley, from the grass beside the road
// texture).
int2 clamp_box(int2 uv, uint box, uint flags) {
    if (!(flags & 512)) return uv;
    return clamp(uv, int2(box & 255, (box >> 8) & 255), int2((box >> 16) & 255, box >> 24));
}

// Whether a texel is drawn in this pass (0 = transparent; semi-transparent
// primitives are split into an opaque and a blended pass by the STP bit).
bool drawn(uint texel, uint pmode) {
    if (texel == 0) return false;
    bool stp = (texel >> 15) & 1;
    return !((pmode == 1 && stp) || (pmode == 2 && !stp));
}

float4 ps_main(PSRaw r) : SV_Target {
    PSIn i;
    float w = 1.0 / r.q;
    i.pos = r.pos;
    i.col = r.col * w;
    i.uv = r.uv * w;
    i.tex = r.tex;
    i.win = r.win;
    i.box = r.box;
    i.skyz = r.skyz * w;
    // Texture footprint of this pixel, taken before any divergent branch.
    float2 dx = ddx(i.uv), dy = ddy(i.uv);
    uint t = i.tex;
    uint flags = t >> 22;
    if (flags & 128) {
        // HD text glyph, premultiplied: win = 0 opaque, 1..4 = PS1 blend
        // modes (0: B/2+F/2 also halves the coverage; 3: B+F/4).
        float a = font.SampleGrad(lin, i.uv, dx, dy) * i.col.a;
        float k = i.win == 1 ? 0.5 : i.win == 4 ? 0.25 : 1.0;
        return float4(i.col.rgb * a * k, a * k);
    }
    if ((flags & 256) && i.win == 8) {
        // HD sky: equirectangular panorama looked up by the world direction
        // of the pixel (the camera matrix maps view y-down to world y-up), zenith at the top.
        float3 d = normalize(float3(i.uv, i.skyz));
        // rows cover elevations 90 down to -10 degrees (tools/hd_sky.py EL_MIN)
        float2 e = float2(atan2(d.x, d.z) * 0.15915494 + 0.5, saturate(acos(clamp(d.y, -1.0, 1.0)) * 0.57295780));
        return float4(hdtex.SampleLevel(lin, e, 0).rgb, 1.0);
    }
    if (flags & 256) {
        // HD replacement artwork (premultiplied alpha): win = 0 opaque, 1..4
        // = PS1 blend modes as for HD text.
        float4 c = hdtex.SampleGrad(lin, i.uv, dx, dy);
        if (c.a < 1.0 / 255.0) discard;
        if (!(flags & 2)) c.rgb = min(c.rgb * i.col.rgb * (255.0 / 128.0), c.a);
        float k = i.win == 1 ? 0.5 : i.win == 4 ? 0.25 : 1.0;
        return c * k;
    }
    if (flags & 32) {                       // raw 15-bit blit (VRAM uploads)
        uint c = V(int2(floor(i.uv)));
        return float4(c15(c), 1.0);
    }
    // a redrawn front-end screen clears to transparent (front_end.h)
    if (!(flags & 1)) return float4(i.col.rgb, i.win == 0xFEC1EA00u ? 0.0 : 1.0);
    uint pmode = (flags >> 3) & 3;
    float3 rgb;
    // Distant polygons can squeeze many texels into one output pixel (a far
    // road strip spans a whole texture in under a pixel). A single sample
    // then picks an arbitrary texel row, which shows as streaks and shimmer
    // at high resolution: average a grid of texels over the footprint instead.
    float lx = length(dx), ly = length(dy);
    if (max(lx, ly) <= 1.5 && (flags & 64)) {
        // Bilinear filtering: PS1 textures are tiny, and at high resolution
        // nearest sampling turns every texel into a hard block. The four
        // texels are clamped to the primitive's own texture rectangle so
        // neighbouring textures on the page do not bleed in; transparent
        // texels carry no weight, and a pixel stays transparent where most
        // of its weight is.
        float2 p = i.uv - 0.5;
        float2 f = frac(p);
        int2 b0 = int2(floor(p));
        int2 lo = int2(i.box & 255, (i.box >> 8) & 255), hi = int2((i.box >> 16) & 255, i.box >> 24);
        float3 sum = 0;
        float wsum = 0;
        [unroll] for (int k = 0; k < 4; k++) {
            int2 o = int2(k & 1, k >> 1);
            float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y);
            uint texel = fetch(clamp(b0 + o, lo, hi), t, i.win);
            if (drawn(texel, pmode)) { sum += w * c15(texel); wsum += w; }
        }
        if (wsum < 0.5) discard;
        rgb = sum / wsum;
    } else if (max(lx, ly) <= 1.5) {
        uint texel = fetch(clamp_box(int2(floor(i.uv)), i.box, flags), t, i.win);
        if (!drawn(texel, pmode)) discard;
        rgb = c15(texel);
    } else {
        int nx = (int)clamp(ceil(lx), 1.0, 4.0), ny = (int)clamp(ceil(ly), 1.0, 4.0);
        float3 sum = 0;
        int hit = 0;
        for (int b = 0; b < ny; b++) {
            for (int a = 0; a < nx; a++) {
                float2 uv = i.uv + dx * ((a + 0.5) / nx - 0.5) + dy * ((b + 0.5) / ny - 0.5);
                uint texel = fetch(clamp_box(int2(floor(uv)), i.box, flags), t, i.win);
                if (drawn(texel, pmode)) { sum += c15(texel); hit++; }
            }
        }
        if (hit * 2 < nx * ny) discard;
        rgb = sum / hit;
    }
    if (!(flags & 2)) rgb = saturate(rgb * i.col.rgb * (255.0 / 128.0));
    return float4(rgb, 1.0);
}

struct FSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
FSOut fs_vs(uint id : SV_VertexID) {
    FSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = p;
    return o;
}
float4 fs_ps(FSOut i) : SV_Target {
    if (scale.z > 0.5) {
        // 24-bit display: decode packed RGB888 from native VRAM
        int px = (int)(i.uv.x * disp.z), py = (int)(i.uv.y * disp.w);
        int b = disp.x * 2 + px * 3;
        int y = disp.y + py;
        uint w0 = V(int2(b >> 1, y)), w1 = V(int2((b >> 1) + 1, y));
        uint r, g, bl;
        if ((b & 1) == 0) { r = w0 & 255; g = w0 >> 8; bl = w1 & 255; }
        else { r = w0 >> 8; g = w1 & 255; bl = w1 >> 8; }
        return float4(r / 255.0, g / 255.0, bl / 255.0, 1);
    }
    float2 uv = lerp(src_rect.xy, src_rect.zw, i.uv);
    if (scale.w > 0.5) {
        // front end: the 3D layer, premultiplied. Drawn from the supersampled
        // layer, several source texels fall in each output pixel: average a
        // grid of bilinear taps over the pixel's footprint (anti-aliasing).
        float tw, th;
        rt.GetDimensions(tw, th);
        float2 fu = abs(ddx(uv)) + abs(ddy(uv));
        float2 fp = fu * float2(tw, th);
        int nx = (int)clamp(ceil(fp.x), 1.0, 4.0), ny = (int)clamp(ceil(fp.y), 1.0, 4.0);
        float4 sum = 0;
        for (int b = 0; b < ny; b++)
            for (int a = 0; a < nx; a++)
                sum += rt.SampleLevel(lin, uv + fu * float2((a + 0.5) / nx - 0.5, (b + 0.5) / ny - 0.5), 0);
        return sum / (nx * ny);
    }
    return float4(rt.SampleLevel(lin, uv, 0).rgb, 1);
}
)HLSL";

struct HwVtx {
    float x, y, w;
    uint32_t color;
    float u, v;
    uint32_t tex;
    uint32_t win;
    uint32_t box = 0;   // u0 | v0 << 8 | u1 << 16 | v1 << 24 (bilinear clamp)
};

enum Flags : uint32_t {
    F_TEXTURED = 1, F_RAW = 2, F_PASS_OPAQUE = 1 << 3, F_PASS_SEMI = 2 << 3, F_BLIT = 32, F_FILTER = 64, F_FONT = 128, F_HD = 256, F_CLAMP = 512,
};
constexpr int BLEND_PREMUL = 5;   // HD text: ONE, INV_SRC_ALPHA

struct Batch {
    uint32_t start, count;
    int blend;               // 0 none, 1..4 = semi mode 0..3
    RECT scissor;
    ID3D11ShaderResourceView* hd;   // HD artwork texture (t3) or null
};

struct Rect { int x0, y0, x1, y1; };   // exclusive max

class D3D11Renderer final : public Renderer {
public:
    Renderer* soft;
    HWND hwnd;
    int sx = 8, sy = 6;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain1* swap = nullptr;
    ID3D11RenderTargetView* bb_rtv = nullptr;
    ID3D11Texture2D* rt_tex = nullptr;
    ID3D11RenderTargetView* rt_rtv = nullptr;
    ID3D11ShaderResourceView* rt_srv = nullptr;
    ID3D11Texture2D* tmp_tex = nullptr;
    ID3D11Buffer* win_full = nullptr;   // vwin = the whole VRAM (the VRAM-shaped target, front-end ops)
    ID3D11Buffer* win_ss = nullptr;     // vwin = the supersampled layer's window
    // Front-end screens: the game's frame buffers also drawn into their own
    // target at a higher scale than the VRAM-shaped one (video.menu_ssaa x the
    // largest enlargement of the redrawn screens), so the 3D layer (cars on
    // their turntables) is supersampled and filtered down when composed.
    ID3D11Texture2D* ss_tex = nullptr;
    ID3D11RenderTargetView* ss_rtv = nullptr;
    ID3D11ShaderResourceView* ss_srv = nullptr;
    ID3D11Texture2D* ss_tmp = nullptr;
    bool ss_on = false;
    int ss_wx = 0, ss_wy = 0, ss_ww = 0, ss_wh = 0;   // VRAM window
    int ss_tw = 0, ss_th = 0;                         // texture size
    float ss_kx = 1, ss_ky = 1;                       // target px per VRAM px
    int ss_ssaa = 2, ss_idle = 0;
    ID3D11Texture2D* vram_tex = nullptr;
    ID3D11ShaderResourceView* vram_srv = nullptr;
    ID3D11Buffer* vb = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11InputLayout* layout = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11VertexShader* fsvs = nullptr;
    ID3D11PixelShader* fsps = nullptr;
    ID3D11BlendState* blend[6] = {};
    ID3D11BlendState* blend_keep[6] = {};   // the same, keeping the target's alpha (redrawn front end)
    ID3D11RasterizerState* rs = nullptr;
    ID3D11SamplerState* samp = nullptr;
    static constexpr uint32_t VB_CAP = 1u << 18;

    std::vector<HwVtx> verts;
    std::vector<Batch> batches;
    // 3D polygons whose edges are checked for T-junctions at the flush
    // (weld_tjunctions): start index in verts of each such triangle.
    std::vector<uint32_t> weld_tris;
    bool weld_next = false;
    std::vector<Rect> dirty;
    int out_w, out_h;
    bool ok = false;
    // Widescreen HUD: frames containing GTE-projected geometry are "3D";
    // their 2D primitives are squeezed back to 4:3 proportions.
    int gte_prims = 0, all_prims = 0, flat_frames = 0;
    int frame_prims = 0;   // primitives the game drew for the frame being presented
    bool frame3d = false;
    // Horizontal squeeze of the 3D image on screen: 16:9 only for gameplay
    // (pgxp_ws_active, set from the track drawer), so menus and car select,
    // which draw 3D models too, stay 4:3. Latched at each 3D frame: a frozen
    // race image (pause) keeps its 16:9 presentation and 2D squeeze.
    float img_ws = 1.0f;
    float ws2d() const { return gte_prims > 30 ? (float)pgxp_ws_scale() : img_ws; }
    // A frame without 3D can still show the last 3D image: the race loading
    // screen and the pause menu only draw a few 2D primitives over the frozen
    // (widened) frame. Only a clear, a full-screen picture / copy or a
    // full-screen 2D background replaces it; until then the frame stays 16:9.
    bool wiped = false, wiped_now = false;
    // A full-screen picture uploaded this frame (loading screen): the 3D image
    // is gone for certain, so the 4:3 presentation starts at once.
    bool picture_now = false;
    // The last two display rectangles seen (the game's two frame buffers).
    struct DispRect { int x = 0, y = 0, w = 0, h = 0; };
    DispRect disp_rect[2];
    void note_display(const DisplayInfo& d) {
        DispRect r{(int)d.x, (int)d.y, (int)d.w, (int)d.h};
        if (!r.w || !r.h) return;
        DispRect& a = disp_rect[0];
        if (a.x == r.x && a.y == r.y && a.w == r.w && a.h == r.h) return;
        disp_rect[1] = a;
        a = r;
    }
    // Does a VRAM write of x,y,w,h replace most of a frame buffer?
    bool covers_display(int x, int y, int w, int h) const {
        for (const DispRect& r : disp_rect) {
            if (!r.w) continue;
            int ix = std::min(x + w, r.x + r.w) - std::max(x, r.x), iy = std::min(y + h, r.y + r.h) - std::max(y, r.y);
            if (ix * 4 >= r.w * 3 && iy * 4 >= r.h * 3) return true;
        }
        return false;
    }
    void wipe() { wiped = wiped_now = true; }
    int hud_mode = 2;            // 0 stretch, 1 4:3 centred, 2 race HUD at the screen edges
    // HD HUD: recognised HUD sprites are not drawn but collected per display
    // list and redrawn over the presented image at output resolution.
    bool hud_hd = false;
    bool hd_markers = false;     // DD2's HD position-marker art (no GT equivalent yet)
    std::vector<UiItem> gt_hud_items;
    bool menu_hd = false;        // menu / message text redrawn with the vector font
    HudOverlay overlay;
    bool overlay_ok = false;
    HudOverlay race_font;        // upright face for the race HUD (gt_hud.cpp)
    bool race_font_ok = false;
    HdAssets hd;                 // HD menu / loading screen artwork
    PreviewVideo previews;       // remade course preview videos (course screen)
    RECT hd_area{-1, -1, -1, -1};   // last drawing area checked against HD regions
    ID3D11ShaderResourceView* font_srv = nullptr;
    uint32_t last_glyph_pkt = 0, last_glyph_list = 0;
    // Per string object: offset of each glyph's HD ink centre from its
    // sprite's ink centre (screen px), so the string keeps the vector font's
    // own spacing, spread over the span the original string covers.
    struct TextLayout { uint32_t stamp = ~0u; int n = 0; std::string str; std::vector<float> dx; };
    TextLayout layouts[80];

    const std::vector<float>& text_layout(const TextGlyph& tg, float sxs, float cap_px) {
        TextLayout& L = layouts[tg.obj % 80];
        if (L.stamp == tg.stamp && L.n == tg.n && L.str.compare(0, std::string::npos, tg.str, tg.n) == 0) return L.dx;
        L.stamp = tg.stamp; L.n = tg.n; L.str.assign(tg.str, tg.n);
        L.dx.assign(tg.n, 0.0f);
        // natural HD layout (screen px), and the sprites' ink span
        std::vector<float> hc(tg.n, 0.0f);
        float pen = 0, hl = 0, hr = 0, ol = 0, orr = 0;
        int first = -1, last = -1;
        for (int j = 0; j < tg.n; j++) {
            FontGlyph fg;
            if (!overlay.glyph((unsigned char)tg.str[j], fg)) continue;
            bool ink = fg.ink && tg.ink_l[j] < tg.ink_r[j];
            float a = fg.adv * sxs;
            if (ink) {
                float pad = fg.pad;
                float l = pen + (fg.ink_l - pad) * sxs, r = pen + (fg.ink_r - pad) * sxs;
                hc[j] = (l + r) * 0.5f;
                if (first < 0) { first = j; hl = l; ol = tg.ink_l[j]; }
                last = j; hr = r; orr = tg.ink_r[j];
            }
            pen += a;
        }
        if (first < 0) return L.dx;
        // letter spacing that spreads the HD string over the original span
        float track = last > first ? ((orr - ol) - (hr - hl)) / (float)(last - first) : 0.0f;
        track = std::clamp(track, -0.06f * cap_px, 0.25f * cap_px);
        float shift = ((ol + orr) - (hl + hr + track * (last - first))) * 0.5f;
        for (int j = first; j <= last; j++)
            if (tg.ink_l[j] < tg.ink_r[j])
                L.dx[j] = hc[j] + track * (j - first) + shift - (tg.ink_l[j] + tg.ink_r[j]) * 0.5f;
        return L.dx;
    }
    std::vector<HudItem> hud_pending, hud_shown;
    float hud_area_w = 320, hud_area_h = 240;
    uint64_t presents = 0, hud_at = 0;

    D3D11Renderer(HWND h, int w, int hgt) : hwnd(h), out_w(w), out_h(hgt) {
        soft = make_soft_renderer();
        sx = std::clamp((int)std::lround(g_cfg.render_width / 320.0), 1, 16);
        sy = std::clamp((int)std::lround(g_cfg.render_height / 240.0), 1, 16);
        ok = init();
        hud_mode = config_int("video.hud", 2);
        bool want_hud = config_int("video.hud_style", 1) == 1, want_menu = config_int("video.menu_style", 0) == 1;
        // (Original Game: the Options screen's pages still need the font)
        bool font_ok = ok && (want_hud || want_menu || g_cfg.original_game) && overlay.init(dev);
        overlay_ok = font_ok;
        hud_hd = font_ok && want_hud;
        race_font_ok = hud_hd && race_font.init(dev, 1);
        g_gt_hud_on = hud_hd;   // the race HUD elements stop drawing their sprites (gt_hud.cpp)
        g_gt_hud_edges = g_cfg.widescreen && hud_mode == 2;   // ...and move out to the screen edges
        menu_hd = font_ok && want_menu;
        dirty.push_back({0, 0, 1024, 512});
        std::string hd_dir = "hd";   // the asset folder next to the exe
        char buf[MAX_PATH];
        if (GetModuleFileNameA(nullptr, buf, MAX_PATH)) {
            hd_dir = buf;
            hd_dir = hd_dir.substr(0, hd_dir.find_last_of("\\/") + 1) + "hd";
        }
        if (ok && config_int("video.menu_art", 1)) hd.init(dev, ctx, hd_dir);
        if (ok) previews.init(dev, ctx, hd_dir);
        if (ok) {   // 1x1 white: flat bars continued into the widescreen sides
            D3D11_TEXTURE2D_DESC td{};
            td.Width = td.Height = 1;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            uint32_t white = 0xFFFFFFFFu;
            D3D11_SUBRESOURCE_DATA sd{&white, 4, 4};
            ID3D11Texture2D* t = nullptr;
            if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &t))) {
                dev->CreateShaderResourceView(t, nullptr, &white_srv);
                t->Release();
            }
        }
        // HD race skies: only images named sky_*.png are used from this instance
        if (ok && (g_cfg.hd_sky || g_cfg.hd_hills)) skies_ok = skies.init(dev, ctx, hd_dir);
    }

    uint16_t* vram() override { return soft->vram(); }

    // The Windows version, for player reports (gtrecomp.log). RtlGetVersion
    // reports the real one; GetVersionEx lies without a manifest entry.
    static void log_windows_version() {
        typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW*);
        auto fn = (RtlGetVersionFn)(void*)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
        OSVERSIONINFOW v{};
        v.dwOSVersionInfoSize = sizeof v;
        if (fn && fn(&v) == 0)
            rt_log(LOG_GPU, "Windows %lu.%lu build %lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    }

    bool init() {
        log_windows_version();
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = (UINT)out_w;
        sd.Height = (UINT)out_h;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION,
                                     &dev, nullptr, &ctx))) {
            rt_log(LOG_GPU, "D3D11CreateDevice failed");
            return false;
        }
        IDXGIDevice* dxgi_dev = nullptr;
        IDXGIAdapter* adapter = nullptr;
        IDXGIFactory2* factory = nullptr;
        dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi_dev);
        dxgi_dev->GetAdapter(&adapter);
        // the GPU and its driver, for player reports (gtrecomp.log)
        DXGI_ADAPTER_DESC ad{};
        if (SUCCEEDED(adapter->GetDesc(&ad))) {
            char name[128];
            WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, name, sizeof name, nullptr, nullptr);
            LARGE_INTEGER umd{};
            char drv[48] = "unknown";
            if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
                snprintf(drv, sizeof drv, "%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart),
                         HIWORD(umd.LowPart), LOWORD(umd.LowPart));
            rt_log(LOG_GPU, "GPU: %s (%llu MB dedicated, vendor %04x, driver %s)", name,
                   (unsigned long long)(ad.DedicatedVideoMemory >> 20), ad.VendorId, drv);
        }
        adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory);
        if (!factory) {   // Windows 7 without the Platform Update
            adapter->Release(); dxgi_dev->Release();
            rt_log(LOG_GPU, "no IDXGIFactory2 (DXGI 1.2 missing)");
            return false;
        }
        // Flip-discard needs Windows 10, flip-sequential Windows 8; the classic
        // blit model works everywhere (a Windows 7/8.1 player got 887a0001).
        struct { DXGI_SWAP_EFFECT fx; UINT buffers; const char* name; } modes[] = {
            {DXGI_SWAP_EFFECT_FLIP_DISCARD, 2, "flip-discard"},
            {DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, 2, "flip-sequential"},
            {DXGI_SWAP_EFFECT_DISCARD, 1, "blit"},
        };
        HRESULT hr = E_FAIL;
        for (auto& m : modes) {
            sd.SwapEffect = m.fx;
            sd.BufferCount = m.buffers;
            hr = factory->CreateSwapChainForHwnd(dev, hwnd, &sd, nullptr, nullptr, &swap);
            if (SUCCEEDED(hr)) { rt_log(LOG_GPU, "swapchain: %s", m.name); break; }
            rt_log(LOG_GPU, "CreateSwapChain (%s) failed %08lx", m.name, hr);
        }
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        factory->Release(); adapter->Release(); dxgi_dev->Release();
        if (FAILED(hr)) return false;
        make_backbuffer();

        D3D11_TEXTURE2D_DESC td{};
        td.Width = 1024u * (UINT)sx;
        td.Height = 512u * (UINT)sy;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &rt_tex))) { rt_log(LOG_GPU, "RT alloc failed"); return false; }
        dev->CreateRenderTargetView(rt_tex, nullptr, &rt_rtv);
        dev->CreateShaderResourceView(rt_tex, nullptr, &rt_srv);
        dev->CreateTexture2D(&td, nullptr, &tmp_tex);
        float black[4] = {0, 0, 0, 1};
        ctx->ClearRenderTargetView(rt_rtv, black);

        D3D11_TEXTURE2D_DESC vd{};
        vd.Width = 1024; vd.Height = 512; vd.MipLevels = 1; vd.ArraySize = 1;
        vd.Format = DXGI_FORMAT_R16_UINT; vd.SampleDesc.Count = 1;
        vd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        dev->CreateTexture2D(&vd, nullptr, &vram_tex);
        dev->CreateShaderResourceView(vram_tex, nullptr, &vram_srv);

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = VB_CAP * sizeof(HwVtx);
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, nullptr, &vb);
        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = 48;
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&cbd, nullptr, &cb);
        {
            D3D11_BUFFER_DESC wd{};
            wd.ByteWidth = 16;
            wd.Usage = D3D11_USAGE_IMMUTABLE;
            wd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            float full[4] = {0, 0, 1024, 512};
            D3D11_SUBRESOURCE_DATA sd{full, 0, 0};
            dev->CreateBuffer(&wd, &sd, &win_full);
            wd.Usage = D3D11_USAGE_DYNAMIC;
            wd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            dev->CreateBuffer(&wd, nullptr, &win_ss);
            ctx->VSSetConstantBuffers(1, 1, &win_full);
        }
        ss_ssaa = std::clamp(config_int("video.menu_ssaa", 2), 0, 4);

        auto compile = [&](const char* entry, const char* target, ID3DBlob** out) {
            ID3DBlob* err = nullptr;
            HRESULT h = D3DCompile(kShaderSrc, strlen(kShaderSrc), "dd2", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
            if (FAILED(h)) {
                rt_log(LOG_GPU, "shader %s: %s", entry, err ? (const char*)err->GetBufferPointer() : "?");
                if (err) err->Release();
                return false;
            }
            return true;
        };
        ID3DBlob *vsb, *psb, *fvb, *fpb;
        if (!compile("vs_main", "vs_5_0", &vsb) || !compile("ps_main", "ps_5_0", &psb) ||
            !compile("fs_vs", "vs_5_0", &fvb) || !compile("fs_ps", "ps_5_0", &fpb))
            return false;
        dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
        dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
        dev->CreateVertexShader(fvb->GetBufferPointer(), fvb->GetBufferSize(), nullptr, &fsvs);
        dev->CreatePixelShader(fpb->GetBufferPointer(), fpb->GetBufferSize(), nullptr, &fsps);
        D3D11_INPUT_ELEMENT_DESC il[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32_UINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R32_UINT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 4, DXGI_FORMAT_R32_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev->CreateInputLayout(il, 7, vsb->GetBufferPointer(), vsb->GetBufferSize(), &layout);
        vsb->Release(); psb->Release(); fvb->Release(); fpb->Release();

        for (int i = 0; i < 6; i++) {
            D3D11_BLEND_DESC b{};
            auto& r = b.RenderTarget[0];
            r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            r.BlendEnable = i != 0;
            r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlendAlpha = D3D11_BLEND_ZERO; r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            switch (i) {
            case 1: r.SrcBlend = D3D11_BLEND_BLEND_FACTOR; r.DestBlend = D3D11_BLEND_BLEND_FACTOR; r.BlendOp = D3D11_BLEND_OP_ADD; break;
            case 2: r.SrcBlend = D3D11_BLEND_ONE; r.DestBlend = D3D11_BLEND_ONE; r.BlendOp = D3D11_BLEND_OP_ADD; break;
            case 3: r.SrcBlend = D3D11_BLEND_ONE; r.DestBlend = D3D11_BLEND_ONE; r.BlendOp = D3D11_BLEND_OP_REV_SUBTRACT; break;
            case 4: r.SrcBlend = D3D11_BLEND_BLEND_FACTOR; r.DestBlend = D3D11_BLEND_ONE; r.BlendOp = D3D11_BLEND_OP_ADD; break;
            case BLEND_PREMUL: r.SrcBlend = D3D11_BLEND_ONE; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD; break;
            default: r.SrcBlend = D3D11_BLEND_ONE; r.DestBlend = D3D11_BLEND_ZERO; r.BlendOp = D3D11_BLEND_OP_ADD; break;
            }
            dev->CreateBlendState(&b, &blend[i]);
            // Semi-transparent primitives on a redrawn front-end screen leave the
            // alpha alone: the car select's see-through floor must not turn the
            // transparent clear around the car into an opaque box. Additive
            // modes are weighted by the target's alpha as well.
            r.SrcBlendAlpha = D3D11_BLEND_ZERO; r.DestBlendAlpha = D3D11_BLEND_ONE;
            if (i == 2 || i == 4) r.SrcBlend = D3D11_BLEND_DEST_ALPHA;
            dev->CreateBlendState(&b, &blend_keep[i]);
        }
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.ScissorEnable = TRUE;
        rd.DepthClipEnable = FALSE;
        dev->CreateRasterizerState(&rd, &rs);
        D3D11_SAMPLER_DESC smp{};
        smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        smp.MaxLOD = D3D11_FLOAT32_MAX;
        dev->CreateSamplerState(&smp, &samp);
        rt_log(LOG_GPU, "D3D11 renderer: internal resolution %dx%d (render_width/render_height), VRAM target %dx%d (scale %dx%d), output %dx%d",
               g_cfg.render_width, g_cfg.render_height, 1024 * sx, 512 * sy, sx, sy, out_w, out_h);
        return true;
    }

    void make_backbuffer() {
        if (bb_rtv) { bb_rtv->Release(); bb_rtv = nullptr; }
        ID3D11Texture2D* bb = nullptr;
        swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        dev->CreateRenderTargetView(bb, nullptr, &bb_rtv);
        bb->Release();
    }

    void resize(int w, int h) {
        if (!ok || w <= 0 || h <= 0) return;
        out_w = w; out_h = h;
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        if (bb_rtv) { bb_rtv->Release(); bb_rtv = nullptr; }
        swap->ResizeBuffers(0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, 0);
        make_backbuffer();
    }

    // ---- dirty tracking of native VRAM ------------------------------------
    void mark_dirty(int x, int y, int w, int h) {
        Rect r{std::max(x, 0), std::max(y, 0), std::min(x + w, 1024), std::min(y + h, 512)};
        if (r.x0 >= r.x1 || r.y0 >= r.y1) return;
        for (auto& d : dirty) {
            if (r.x0 <= d.x1 && r.x1 >= d.x0 && r.y0 <= d.y1 && r.y1 >= d.y0) {
                d = {std::min(d.x0, r.x0), std::min(d.y0, r.y0), std::max(d.x1, r.x1), std::max(d.y1, r.y1)};
                return;
            }
        }
        if (dirty.size() >= 16) { dirty.clear(); dirty.push_back({0, 0, 1024, 512}); return; }
        dirty.push_back(r);
    }
    void upload_dirty() {
        const uint16_t* v = soft->vram();
        for (auto& d : dirty) {
            D3D11_BOX box{(UINT)d.x0, (UINT)d.y0, 0, (UINT)d.x1, (UINT)d.y1, 1};
            ctx->UpdateSubresource(vram_tex, 0, &box, v + d.y0 * 1024 + d.x0, 2048, 0);
        }
        dirty.clear();
    }

    // ---- batching ----------------------------------------------------------
    RECT scissor_for(const RState& s) const {
        RECT r;
        r.left = s.clip_x0 * sx; r.top = s.clip_y0 * sy;
        r.right = (s.clip_x1 + 1) * sx; r.bottom = (s.clip_y1 + 1) * sy;
        return r;
    }
    static uint32_t pack_tex(const RState& s, uint32_t flags) {
        return (s.tpx / 64) | ((s.tpy / 256) << 4) | (s.tex_depth << 5) | ((s.clut_x / 16) << 7) |
               (s.clut_y << 13) | (flags << 22);
    }
    static uint32_t pack_win(const RState& s) {
        return (s.tw_mask_x / 8) | ((s.tw_mask_y / 8) << 5) | ((s.tw_off_x / 8) << 10) | ((s.tw_off_y / 8) << 15);
    }
    void push(const HwVtx* v, int n, int blend_mode, const RECT& sc, ID3D11ShaderResourceView* hd_srv = nullptr) {
        if (verts.size() + n > VB_CAP) flush();
        if (weld_next && n == 3) weld_tris.push_back((uint32_t)verts.size());
        if (!batches.empty()) {
            Batch& b = batches.back();
            if (b.blend == blend_mode && b.hd == hd_srv && memcmp(&b.scissor, &sc, sizeof sc) == 0 &&
                b.start + b.count == verts.size()) {
                b.count += n;
                verts.insert(verts.end(), v, v + n);
                return;
            }
        }
        batches.push_back({(uint32_t)verts.size(), (uint32_t)n, blend_mode, sc, hd_srv});
        verts.insert(verts.end(), v, v + n);
    }
    // A textured primitive whose texels come from replaced artwork is drawn
    // from the HD image: uv becomes normalised image coordinates.
    struct BootFade { uint64_t at = ~0ull; int lvl = 0; } boot_fade[2];   // NOTICE, publisher card: last drawn, level
    bool s_raw_off = false;   // this prim's raw colour was replaced (boot fade)
    bool push_hd(HwVtx* v, int n, const RState& s, const RECT& sc) {
        HdAssets::Hit h;
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        for (int i = 1; i < n; i++) {
            x0 = std::min(x0, v[i].x); x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y); y1 = std::max(y1, v[i].y);
        }
        if (!hd.lookup(s, soft->vram(), h, x0, y0, x1, y1)) return false;
        s_raw_off = false;
        if ((h.key >> 32) == 0xc7ee5904ull) pad_screen_seen = true;   // "Controller" header icon
        // The boot EXE cross-fades the publisher card into NOTICE (NOTICE drawn
        // additively over it), so the card's text shows through the notice.
        // Made a dip through black instead: only the brighter of the two is
        // drawn, at the difference of their levels (card out, then NOTICE in).
        if (h.key == 0x83503b07943f1484ull || h.key == 0xbe7f19a5ad34b160ull) {
            int me = h.key == 0x83503b07943f1484ull ? 0 : 1;
            int lvl = 0;
            for (int k = 0; k < 3; k++) lvl = std::max(lvl, s.raw ? 128 : (int)((v[0].color >> (8 * k)) & 255));
            boot_fade[me] = {presents, lvl};
            const BootFade& o = boot_fade[1 - me];
            int other = o.at != ~0ull && presents - o.at <= 2 ? o.lvl : 0;
            if (other > 0) {
                if (lvl <= other) return true;
                float k = (float)(lvl - other) / (float)lvl;
                for (int i = 0; i < n; i++) {
                    uint32_t c = s.raw ? 0x808080u : v[i].color, out = 0xFF000000u;
                    for (int ch = 0; ch < 3; ch++) out |= (uint32_t)std::lround(((c >> (8 * ch)) & 255) * k) << (8 * ch);
                    v[i].color = out;
                }
                s_raw_off = s.raw;
            }
        }
        bool tinted = h.tint[0] != 1.0f || h.tint[1] != 1.0f || h.tint[2] != 1.0f;
        // a raw (unmodulated) sprite becomes modulated by its tint: 128 = 1.0
        uint32_t tex = pack_tex(s, F_HD | (s.raw && !tinted && !s_raw_off ? F_RAW : 0));
        uint32_t mode = s.semi ? 1 + s.semi_mode : 0;
        // The name-entry keyboard (tools/hd_art.py keyboard()) is drawn with
        // its own alpha: the PS1's B/2 + F/2 would leave it half see-through.
        if ((h.key >> 32) == 0xed42bbb4ull && mode == 1) mode = 0;
        for (int i = 0; i < n; i++) {
            if (tinted) {
                uint32_t c = s.raw && !s_raw_off ? 0x808080u : v[i].color;
                uint32_t out = 0xFF000000u;
                for (int k = 0; k < 3; k++) {
                    float ch = (float)((c >> (8 * k)) & 255) * h.tint[k];
                    out |= (uint32_t)std::clamp((int)(ch + 0.5f), 0, 255) << (8 * k);
                }
                v[i].color = out;
            }
            v[i].u = (v[i].u + h.ou) * h.ku;
            v[i].v = (v[i].v + h.ov) * h.kv;
            v[i].tex = tex;
            v[i].win = mode;
        }
        if (h.side[0] || h.side[1]) add_sides(v, n, s, h, x0, y0, x1, y1);
        if ((h.key >> 32) == 0x462e4ff6ull) {   // the race loading bar on the menu wall
            BarRect& b = bar_rect[y0 >= 256.0f ? 1 : 0];
            b = {x0, y0, x1, y1, v[0].u, v[0].u, v[0].v, v[0].v, h.srv, true};
            for (int i = 1; i < n; i++) {
                b.u0 = std::min(b.u0, v[i].u); b.u1 = std::max(b.u1, v[i].u);
                b.v0 = std::min(b.v0, v[i].v); b.v1 = std::max(b.v1, v[i].v);
            }
        }
        // The publisher card is drawn additively every frame over a frame that
        // is never cleared: harmless for the PS1's two-level picture, but the
        // HD text's soft edges add up frame after frame until they clip (hard,
        // over-bright text). It is drawn over black, so replace instead.
        int blend_id = mode <= 1 ? BLEND_PREMUL : mode == 3 ? 3 : 2;
        if (h.key == 0xbe7f19a5ad34b160ull) blend_id = 0;
        push(v, n, blend_id, sc, h.srv);
        return true;
    }

    // ---- race loading bar ----------------------------------------------------
    // The race loading screen zooms the menu wall into the track card, whose
    // bar is a texture (upload 462e4ff6, HD art). Then the game stops drawing
    // the wall and each frame draws the bar's progress straight into the
    // frozen image: two Gouraud quads 256 px wide (x 32..288), a grey-to-black
    // used part growing from the left and a dark-to-light blue rest. They are
    // wider than the zoomed bar they cover, the flat black reads as a hole and
    // the gradient restarts at the split. With the HD art the progress is drawn
    // over the zoomed bar's own rectangle instead: a dark groove for the used
    // part, the bar's HD image for the rest (cut, not restretched).
    struct BarRect { float x0, y0, x1, y1, u0, u1, v0, v1; ID3D11ShaderResourceView* srv; bool ok; };
    BarRect bar_rect[2] = {};
    float bar_left = 32, bar_right = 288;
    uint64_t bar_drawn_at = ~0ull;
    int bar_drawn_buf = -1;
    bool loading_bar(const HwVtx* v, const RState& draw) {
        if (draw.textured || draw.semi || g_in_race) return false;
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        bool used = true, rest = true;
        for (int i = 0; i < 3; i++) {
            x0 = std::min(x0, v[i].x); x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y); y1 = std::max(y1, v[i].y);
            uint32_t c = v[i].color & 0xFFFFFF;
            used &= c == 0x323232u || c == 0;
            rest &= c == 0x9B6636u || c == 0xDFC989u;
        }
        if ((!used && !rest) || y1 - y0 < 10 || y1 - y0 > 14 || x1 - x0 > 260) return false;
        int buf = y0 >= 256.0f ? 1 : 0;
        float pos = used ? x1 : x0;
        if (used) bar_left = x0; else bar_right = x1;
        if (bar_drawn_at == presents && bar_drawn_buf == buf) return true;   // the quad's other triangles
        BarRect r = bar_rect[buf];
        if (!r.ok && bar_rect[1 - buf].ok) {   // drawn into the other frame buffer only
            r = bar_rect[1 - buf];
            float dy = buf ? 256.0f : -256.0f;
            r.y0 += dy; r.y1 += dy;
        }
        if (!r.ok || !r.srv) return false;     // no HD bar seen: draw the game's quads
        bar_drawn_at = presents;
        bar_drawn_buf = buf;
        float w = std::max(1.0f, bar_right - bar_left);
        float t = std::clamp((pos - bar_left) / w, 0.0f, 1.0f);
        float xs = r.x0 + (r.x1 - r.x0) * t, us = r.u0 + (r.u1 - r.u0) * t;
        RECT sc = scissor_for(draw);
        auto quad = [](HwVtx* q, float qx0, float qy0, float qx1, float qy1, uint32_t ct, uint32_t cb,
                       float qu0, float qv0, float qu1, float qv1, uint32_t tex) {
            q[0] = {qx0, qy0, 1.0f, ct, qu0, qv0, tex, 0}; q[1] = {qx1, qy0, 1.0f, ct, qu1, qv0, tex, 0};
            q[2] = {qx0, qy1, 1.0f, cb, qu0, qv1, tex, 0}; q[3] = q[1];
            q[4] = {qx1, qy1, 1.0f, cb, qu1, qv1, tex, 0}; q[5] = q[2];
        };
        HwVtx q[6];
        if (t > 0) {   // used part: a recessed groove, shaded darker at the top
            quad(q, r.x0, r.y0, xs, r.y1, rgba(8, 11, 16), rgba(30, 36, 46), 0, 0, 0, 0, 0);
            push(q, 6, 0, sc);
        }
        if (t < 1) {
            quad(q, xs, r.y0, r.x1, r.y1, 0xFFFFFFFFu, 0xFFFFFFFFu, us, r.v0, r.u1, r.v1,
                 (uint32_t)(F_HD | F_RAW) << 22);
            push(q, 6, 0, sc, r.srv);
        }
        all_prims++;
        return true;
    }

    // ---- widescreen menus ----------------------------------------------------
    // 2D screens keep their 4:3 layout; the HD wall's edge tiles carry side
    // strips (the wall continued past the screen edge), drawn into the
    // pillarbox bars at present with the tile's colour and fade. The menu
    // wall is drawn through the GTE (it zooms in transitions), so a strip
    // follows its tile's projected box.
    struct SidePiece {
        ID3D11ShaderResourceView* srv;
        float x0, x1, y0, y1;    // draw-area pixels (may lie outside it)
        float v0, v1;            // rows of the strip (normalised)
        float area_w;
        uint32_t color;
        bool raw;
        bool flat;               // a 2D sprite (squeezed with the 2D layer), not GTE-projected
        bool right;              // right-hand strip (else left)
        bool operator==(const SidePiece& o) const {
            return srv == o.srv && x0 == o.x0 && x1 == o.x1 && y0 == o.y0 && y1 == o.y1;
        }
    };
    std::vector<SidePiece> side_pending, side_shown;
    ID3D11ShaderResourceView* white_srv = nullptr;

    // GTOS front-end text in the HD vector font. The front end prints with one
    // proportional font: a 4-bit sheet at VRAM (320, 0) and a glyph table at
    // GTOS 0x8005B704, 8 bytes per character code {u, v, w, h, x off, y off,
    // advance, ?} (y off from the top of the line; y off + h is the same line
    // bottom for every character). A sprite whose texel box is exactly a
    // glyph's is that character: the sprite is dropped and the character
    // drawn with the vector font (fill colours from the sheet under the
    // sprite's tint, black outline) over the composed frame.
    struct MenuGlyph { int ch; float cx, base, cap, ax, ay, aw, ah; uint32_t top, bot; };
    // (characters from the string printer hook, gt_hud.cpp)
    std::vector<MenuGlyph> mglyph_pending, mglyph_shown;
    bool gtos_glyph(const HwVtx* v, int n, const RState& s, const RState& clip) {
        static const bool glog = dev_env("GT_GLYPHLOG") != nullptr;
        if (glog && s.textured) {
            static int k;
            if (s.tpx == 320 && k++ < 400)
                rt_log(0, "glyph? pkt=%06x n=%d depth=%u tp=%u,%u uv=%d,%d-%d,%d xy=%.0f,%.0f-%.0f,%.0f", g_dma_packet & 0xFFFFFF, n, s.tex_depth, s.tpx, s.tpy, s.uv_u0,
                       s.uv_v0, s.uv_u1, s.uv_v1, v[0].x, v[0].y, v[n > 4 ? 4 : 1].x, v[n > 4 ? 4 : 2].y);
        }
        if (!hud_hd || !s.textured || n != 6 || !g_dma_packet) return false;
        char chr = 0;
        float base_rel = 0, cap = 0;
        if (!gt_front_glyph(g_dma_packet, chr, base_rel, cap)) return false;
        int u0 = s.uv_u0, v0 = s.uv_v0, w = s.uv_u1 - s.uv_u0, h = s.uv_v1 - s.uv_v0;
        if (w <= 0 || h <= 0) return false;
        int ch = (unsigned char)chr;
        GlyphInk ink;
        if (!glyph_ink(s, soft->vram(), u0, v0, u0 + w, v0 + h, ink)) return true;   // nothing visible
        uint32_t mod_c = v[0].color;
        auto tint = [&](uint32_t rgb) {
            int c3[3];
            for (int k = 0; k < 3; k++) {
                int t = (rgb >> (8 * k)) & 255, m = (mod_c >> (8 * k)) & 255;
                c3[k] = s.raw ? t : std::min(255, t * m / 128);
            }
            return rgba(c3[0], c3[1], c3[2]);
        };
        MenuGlyph g;
        g.ch = ch;
        g.cx = v[0].x + (ink.l + ink.r) * 0.5f - (float)clip.clip_x0;
        g.base = v[0].y + base_rel - (float)clip.clip_y0;
        g.cap = (float)cap;
        g.ax = (float)clip.clip_x0; g.ay = (float)clip.clip_y0;
        g.aw = (float)(clip.clip_x1 - clip.clip_x0 + 1); g.ah = (float)(clip.clip_y1 - clip.clip_y0 + 1);
        g.top = tint(ink.top);
        g.bot = tint(ink.bot);
        mglyph_pending.push_back(g);
        all_prims++;
        return true;
    }
    void draw_menu_glyphs(const D3D11_VIEWPORT& vp, const DisplayInfo& d) {
        if (mglyph_shown.empty()) return;
        HudOverlay& f = race_font_ok ? race_font : overlay;
        std::vector<UiItem> items;
        for (const MenuGlyph& g : mglyph_shown) {
            // draw area (the buffer being shown, double-buffered at another VRAM row) -> output
            float kx = vp.Width / (float)d.w, ky = vp.Height / (float)d.h;
            float ox = vp.TopLeftX, oy = vp.TopLeftY;
            UiItem it;
            it.kind = UiItem::TEXT;
            it.x0 = ox + g.cx * kx;
            it.y0 = oy + (g.base - g.cap * 0.5f) * ky;
            it.r = g.cap * ky * 0.92f;   // the vector font is a touch wider than the game's
            it.align = 0;
            it.c0 = g.top;
            it.c1 = g.bot;
            it.outline = 0.9f * ky;
            it.oc = rgba(0, 0, 0);
            it.text = std::string(1, (char)g.ch);
            items.push_back(std::move(it));
        }
        D3D11_RECT full{0, 0, out_w, out_h};
        ctx->RSSetScissorRects(1, &full);
        f.draw_ui(ctx, items, out_w, out_h);
    }
    // A flat opaque bar across the whole draw area (a menu's title bar) on a
    // screen whose picture has widescreen side strips: continued into them.
    void bar_sides(const HwVtx* v, int n, const RState& draw, const RState& clip) {
        if (!white_srv || draw.textured || draw.semi || n < 3 || side_pending.empty()) return;
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        for (int i = 1; i < n; i++) {
            x0 = std::min(x0, v[i].x); x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y); y1 = std::max(y1, v[i].y);
        }
        float ox = (float)clip.clip_x0, oy = (float)clip.clip_y0, aw = (float)(clip.clip_x1 - clip.clip_x0 + 1);
        if (x0 > ox + 0.5f || x1 < (float)clip.clip_x1 || y1 - y0 > (float)(clip.clip_y1 - clip.clip_y0) * 0.5f) return;
        float sw = 0;
        for (const SidePiece& p : side_pending) sw = std::max(sw, p.x1 - p.x0);
        if (sw <= 0) return;
        // the strip shader modulates by twice the vertex colour
        uint32_t c = v[0].color, half = ((c >> 1) & 0x007F7F7Fu) | 0xFF000000u;
        SidePiece l{white_srv, -sw, 0, y0 - oy, y1 - oy, 0, 1, aw, half, false, true, false};
        SidePiece r{white_srv, aw, aw + sw, y0 - oy, y1 - oy, 0, 1, aw, half, false, true, true};
        for (const SidePiece& p : {l, r})
            if (std::find(side_pending.begin(), side_pending.end(), p) == side_pending.end()) side_pending.push_back(p);
    }
    // A full-screen HD picture with side strips (boot loading screen): kept
    // while that VRAM rectangle is shown, until something replaces it.
    struct UploadSides { int x, y, w, h; ID3D11ShaderResourceView* srv[2]; float texels[2]; float edge_black[2]; };
    // Share of black pixels in the outer 8 columns of a VRAM rectangle (left / right).
    void edge_black(int x, int y, int w, int h, float out[2]) {
        const uint16_t* vr = soft->vram();
        for (int k = 0; k < 2; k++) {
            int n = 0, blk = 0;
            for (int yy = y; yy < y + h; yy += 2)
                for (int c = 0; c < 8 && c < w; c++) {
                    int xx = k ? x + w - 1 - c : x + c;
                    blk += (vr[(yy & 511) * 1024 + (xx & 1023)] & 0x7FFF) == 0;
                    n++;
                }
            out[k] = n ? (float)blk / n : 0.0f;
        }
    }
    std::vector<UploadSides> upload_sides;
    void drop_upload_sides(int x, int y, int w, int h) {
        upload_sides.erase(std::remove_if(upload_sides.begin(), upload_sides.end(),
                                          [&](const UploadSides& u) {
                                              return u.x < x + w && x < u.x + u.w && u.y < y + h && y < u.y + u.h;
                                          }),
                           upload_sides.end());
    }
    // Side pieces of the upload shown by display d (draw-area relative).
    void add_upload_sides(const DisplayInfo& d, std::vector<SidePiece>& out) {
        for (const UploadSides& u : upload_sides) {
            if ((int)d.x < u.x || (int)d.y < u.y || (int)(d.x + d.w) > u.x + u.w || (int)(d.y + d.h) > u.y + u.h) continue;
            float rx0 = (float)(u.x - (int)d.x), rx1 = rx0 + (float)u.w, ry0 = (float)(u.y - (int)d.y);
            // The race loading screen paints black over the picture's edges:
            // a strip would then float beyond a black band, so leave it out.
            float now[2];
            edge_black(u.x, u.y, u.w, u.h, now);
            for (int k = 0; k < 2; k++) {
                if (!u.srv[k] || now[k] > u.edge_black[k] + 0.5f) continue;
                float w = u.texels[k];
                out.push_back({u.srv[k], k ? rx1 : rx0 - w, k ? rx1 + w : rx0, ry0, ry0 + (float)u.h, 0, 1, (float)d.w,
                               0xFF808080u, true, false, k == 1});
            }
        }
    }

    void add_sides(const HwVtx* v, int n, const RState& s, const HdAssets::Hit& h, float x0, float y0, float x1, float y1) {
        float u0 = v[0].u, u1 = v[0].u, v0 = v[0].v, v1 = v[0].v;
        for (int i = 1; i < n; i++) {
            u0 = std::min(u0, v[i].u); u1 = std::max(u1, v[i].u);
            v0 = std::min(v0, v[i].v); v1 = std::max(v1, v[i].v);
        }
        float texels = (u1 - u0) / h.ku;
        if (texels < 1 || x1 <= x0 || side_pending.size() > 64) return;
        float kx = (x1 - x0) / texels;   // screen px per texel
        float ox = (float)s.clip_x0, oy = (float)s.clip_y0;
        for (int k = 0; k < 2; k++) {
            if (!h.side[k]) continue;
            // a picture drawn in tiles: only the tile at that edge of the image continues past it
            if (k == 0 ? u0 > 0.01f : u1 < 0.99f) continue;
            float w = h.side_texels[k] * kx;
            SidePiece p{h.side[k], k ? x1 - ox : x0 - ox - w, k ? x1 - ox + w : x0 - ox, y0 - oy, y1 - oy, v0, v1,
                        (float)(s.clip_x1 - s.clip_x0 + 1), v[0].color, ((v[0].tex >> 22) & F_RAW) != 0, !s.world3d, k == 1};
            if (std::find(side_pending.begin(), side_pending.end(), p) == side_pending.end()) side_pending.push_back(p);
        }
    }

    // HD pictures over a 24-bit display (see vram_write): VRAM halfwords ->
    // display pixels (1.5 halfwords each) -> output.
    struct Hd24 { int x, y, w, h; ID3D11ShaderResourceView* srv; uint64_t vblank; };
    std::vector<Hd24> hd24;
    void draw_hd24(const D3D11_VIEWPORT& vp, const DisplayInfo& d) {
        uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
        std::vector<HwVtx> q;
        std::vector<ID3D11ShaderResourceView*> tex;
        float kx = 1024.0f / (float)out_w, ky = 512.0f / (float)out_h;
        for (const Hd24& e : hd24) {
            if (now - e.vblank > 6) continue;
            float px0 = ((float)e.x - (float)d.x) / 1.5f, px1 = ((float)(e.x + e.w) - (float)d.x) / 1.5f;
            float py0 = (float)e.y - (float)d.y, py1 = (float)(e.y + e.h) - (float)d.y;
            if (px1 <= 0 || py1 <= 0 || px0 >= (float)d.w || py0 >= (float)d.h) continue;
            float ax = vp.TopLeftX + px0 * vp.Width / (float)d.w, bx = vp.TopLeftX + px1 * vp.Width / (float)d.w;
            float ay = vp.TopLeftY + py0 * vp.Height / (float)d.h, by = vp.TopLeftY + py1 * vp.Height / (float)d.h;
            uint32_t t = (uint32_t)(F_HD | F_RAW) << 22;
            auto mk = [&](float X, float Y, float u, float v) { return HwVtx{X * kx, Y * ky, 1.0f, 0xFFFFFFFFu, u, v, t, 0}; };
            HwVtx a = mk(ax, ay, 0, 0), b = mk(bx, ay, 1, 0), c = mk(ax, by, 0, 1), f = mk(bx, by, 1, 1);
            q.insert(q.end(), {a, b, c, b, f, c});
            tex.push_back(e.srv);
        }
        if (q.empty()) return;
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        memcpy(m.pData, q.data(), q.size() * sizeof(HwVtx));
        ctx->Unmap(vb, 0);
        UINT stride = sizeof(HwVtx), off = 0;
        ctx->IASetInputLayout(layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetSamplers(0, 1, &samp);
        ctx->RSSetState(rs);
        D3D11_VIEWPORT full{0, 0, (float)out_w, (float)out_h, 0, 1};
        ctx->RSSetViewports(1, &full);
        D3D11_RECT sc{(LONG)vp.TopLeftX, (LONG)vp.TopLeftY, (LONG)(vp.TopLeftX + vp.Width), (LONG)(vp.TopLeftY + vp.Height)};
        ctx->RSSetScissorRects(1, &sc);
        ctx->OMSetBlendState(blend[BLEND_PREMUL], nullptr, 0xFFFFFFFF);
        for (size_t i = 0; i < tex.size(); i++) {
            ctx->PSSetShaderResources(3, 1, &tex[i]);
            ctx->Draw(6, (UINT)(6 * i));
        }
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(3, 1, &none);
        ctx->RSSetViewports(1, &vp);
    }

    // vp: where the display is shown; ws: horizontal squeeze of its 2D layer.
    void draw_sides(const D3D11_VIEWPORT& vp, float ws, const DisplayInfo& d) {
        std::vector<SidePiece> pieces;
        add_upload_sides(d, pieces);
        pieces.insert(pieces.end(), side_shown.begin(), side_shown.end());
        if (pieces.empty() || !g_cfg.widescreen || !hud_mode) return;
        float bw = std::min((float)out_w, (float)out_h * 16.0f / 9.0f);   // 16:9 box
        float bx0 = ((float)out_w - bw) * 0.5f, bx1 = bx0 + bw;
        std::vector<HwVtx> q;
        ID3D11ShaderResourceView* srv = nullptr;
        std::vector<std::pair<ID3D11ShaderResourceView*, uint32_t>> runs;   // texture, vertex count
        float kx = 1024.0f / (float)out_w, ky = 512.0f / (float)out_h;
        for (const SidePiece& p : pieces) {
            float W = p.area_w, sy = vp.Height / (float)std::max(1, (int)d.h);
            float k = p.flat ? ws : 1.0f;   // GTE-projected art is already laid out for the projection
            auto X = [&](float x) { return vp.TopLeftX + (W * 0.5f + (x - W * 0.5f) * k) * vp.Width / W; };
            float ax = X(p.x0), bx = X(p.x1), ay = vp.TopLeftY + p.y0 * sy, by = vp.TopLeftY + p.y1 * sy;
            uint32_t tex = (uint32_t)(F_HD | (p.raw ? F_RAW : 0)) << 22;
            auto mk = [&](float x, float y, float u, float vv) { return HwVtx{x * kx, y * ky, 1.0f, p.color, u, vv, tex, 0}; };
            // overlap the tile by a few pixels: the scaled display blurs its
            // edge into the black outside, which would show as a dark seam
            float ua = 0, ub = 1, ov = 3.0f, wpx = std::max(bx - ax, 1.0f);
            if (p.right) { ua = -ov / wpx; ax -= ov; } else { ub = 1 + ov / wpx; bx += ov; }
            HwVtx a = mk(ax, ay, ua, p.v0), b = mk(bx, ay, ub, p.v0), c = mk(ax, by, ua, p.v1), e = mk(bx, by, ub, p.v1);
            q.insert(q.end(), {a, b, c, b, e, c});
            if (p.srv != srv || runs.empty()) { runs.push_back({p.srv, 0}); srv = p.srv; }
            runs.back().second += 6;
        }
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        memcpy(m.pData, q.data(), q.size() * sizeof(HwVtx));
        ctx->Unmap(vb, 0);
        UINT stride = sizeof(HwVtx), off = 0;
        ctx->IASetInputLayout(layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetSamplers(0, 1, &samp);
        ctx->RSSetState(rs);
        D3D11_VIEWPORT full{0, 0, (float)out_w, (float)out_h, 0, 1};
        ctx->RSSetViewports(1, &full);
        D3D11_RECT sc{(LONG)bx0, (LONG)vp.TopLeftY, (LONG)bx1, (LONG)(vp.TopLeftY + vp.Height)};
        ctx->RSSetScissorRects(1, &sc);
        ctx->OMSetBlendState(blend[BLEND_PREMUL], nullptr, 0xFFFFFFFF);
        UINT start = 0;
        for (auto& [t, cnt] : runs) {
            ctx->PSSetShaderResources(3, 1, &t);
            ctx->Draw(cnt, start);
            start += cnt;
        }
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(3, 1, &none);
        ctx->RSSetViewports(1, &vp);
    }
    // Drawing into VRAM that holds replaced artwork invalidates it.
    void hd_drawn(const RState& s) {
        if (!hd.active()) return;
        RECT a{s.clip_x0, s.clip_y0, s.clip_x1, s.clip_y1};
        if (memcmp(&a, &hd_area, sizeof a) == 0) return;
        hd_area = a;
        hd.on_overwrite(s.clip_x0, s.clip_y0, s.clip_x1 - s.clip_x0 + 1, s.clip_y1 - s.clip_y0 + 1);
    }

    void push_prim(HwVtx* v, int n, const RState& s) {
        all_prims++;
        RECT sc = scissor_for(s);
        if (s.textured && hd.active() && push_hd(v, n, s, sc)) return;
        uint32_t base = (s.textured ? F_TEXTURED : 0) | (s.raw ? F_RAW : 0);
        if (s.textured && g_cfg.texture_filter) base |= F_FILTER;   // 3D primitives only
        if (s.textured) base |= F_CLAMP;
        if (!s.semi) {
            for (int i = 0; i < n; i++) v[i].tex = pack_tex(s, base);
            push(v, n, 0, sc);
            return;
        }
        if (s.textured) {
            for (int i = 0; i < n; i++) v[i].tex = pack_tex(s, base | F_PASS_OPAQUE);
            push(v, n, 0, sc);
            for (int i = 0; i < n; i++) v[i].tex = pack_tex(s, base | F_PASS_SEMI);
            push(v, n, 1 + (int)s.semi_mode, sc);
        } else {
            for (int i = 0; i < n; i++) v[i].tex = pack_tex(s, base);
            push(v, n, 1 + (int)s.semi_mode, sc);
        }
    }
    static uint32_t rgba(int r, int g, int b) { return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | 0xFF000000u; }

    void bind_draw_state() {
        UINT stride = sizeof(HwVtx), off = 0;
        ctx->IASetInputLayout(layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->VSSetConstantBuffers(1, 1, &win_full);
        ctx->PSSetShader(ps, nullptr, 0);
        if (menu_hd && !font_srv) font_srv = overlay.font(ctx);
        ID3D11ShaderResourceView* srvs[3] = {vram_srv, nullptr, font_srv};
        ctx->PSSetShaderResources(0, 3, srvs);
        ctx->PSSetSamplers(0, 1, &samp);
        ctx->RSSetState(rs);
        D3D11_VIEWPORT vp{0, 0, 1024.0f * sx, 512.0f * sy, 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->OMSetRenderTargets(1, &rt_rtv, nullptr);
    }

    void flush() {
        ProfScope prof(0);
        flush_gen++;
        // Mid-list flush (a VRAM copy / fill / upload inside the list): the 2D
        // primitives so far get no later 3D primitive to demote them, so they
        // are decided now. GT links a VRAM copy after its HUD in the front
        // ordering-table entry; dropping them here left the HUD stretched.
        if (!cands.empty() && hud_active()) squeeze_hud(cands);
        cands.clear();
        if (!ok || batches.empty()) { verts.clear(); batches.clear(); weld_tris.clear(); return; }
        if (!dirty.empty()) upload_dirty();
        static const bool no_weld = dev_env("GT_NOWELD") != nullptr;   // (debug: compare without)
        if (!weld_tris.empty() && !no_weld) { ProfScope pw(1); weld_tjunctions(); }
        D3D11_MAPPED_SUBRESOURCE m;
        ctx->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        memcpy(m.pData, verts.data(), verts.size() * sizeof(HwVtx));
        ctx->Unmap(vb, 0);
        bind_draw_state();
        ID3D11ShaderResourceView* bound_hd = nullptr;
        for (auto& b : batches) {
            static const float f05[4] = {0.5f, 0.5f, 0.5f, 0.5f}, f025[4] = {0.25f, 0.25f, 0.25f, 0.25f};
            if (b.hd != bound_hd) { bound_hd = b.hd; ctx->PSSetShaderResources(3, 1, &bound_hd); }
            bool keep = b.blend >= 1 && b.blend <= 4 && fe_screen() != FE_NONE;
            ctx->OMSetBlendState(keep ? blend_keep[b.blend] : blend[b.blend], b.blend == 4 ? f025 : f05, 0xFFFFFFFF);
            ctx->RSSetScissorRects(1, &b.scissor);
            ctx->Draw(b.count, b.start);
        }
        if (ss_on) {   // again into the supersampled front-end layer
            ctx->VSSetConstantBuffers(1, 1, &win_ss);
            D3D11_VIEWPORT vp{0, 0, (float)ss_tw, (float)ss_th, 0, 1};
            ctx->RSSetViewports(1, &vp);
            ctx->OMSetRenderTargets(1, &ss_rtv, nullptr);
            for (auto& b : batches) {
                static const float f05[4] = {0.5f, 0.5f, 0.5f, 0.5f}, f025[4] = {0.25f, 0.25f, 0.25f, 0.25f};
                if (b.hd != bound_hd) { bound_hd = b.hd; ctx->PSSetShaderResources(3, 1, &bound_hd); }
                bool keep = b.blend >= 1 && b.blend <= 4 && fe_screen() != FE_NONE;
                ctx->OMSetBlendState(keep ? blend_keep[b.blend] : blend[b.blend], b.blend == 4 ? f025 : f05, 0xFFFFFFFF);
                RECT sc = ss_rect((float)b.scissor.left / sx, (float)b.scissor.top / sy, (float)b.scissor.right / sx,
                                  (float)b.scissor.bottom / sy);
                if (sc.right <= sc.left || sc.bottom <= sc.top) continue;
                ctx->RSSetScissorRects(1, &sc);
                ctx->Draw(b.count, b.start);
            }
            ctx->VSSetConstantBuffers(1, 1, &win_full);
            D3D11_VIEWPORT full{0, 0, 1024.0f * sx, 512.0f * sy, 0, 1};
            ctx->RSSetViewports(1, &full);
            ctx->OMSetRenderTargets(1, &rt_rtv, nullptr);
        }
        if (bound_hd) { ID3D11ShaderResourceView* none = nullptr; ctx->PSSetShaderResources(3, 1, &none); }
        verts.clear();
        batches.clear();
        weld_tris.clear();
    }

    // T-junctions. GT's track meshes get denser towards the camera: a row of
    // road quads can meet a row with twice the columns, so a corner of the
    // small quads sits in the middle of a big quad's edge. Projected, it lies
    // a few hundredths of a pixel off that edge - nothing at 320x240, but at
    // high resolution the sliver between the two shows the background as
    // dotted black lines across the road. Every 3D triangle edge that passes
    // (almost) through another 3D vertex is split there, at that vertex's own
    // position, so both sides of the seam share the same corners. Splitting
    // never makes polygons overlap (semi-transparent ones stay correct).
    std::vector<HwVtx> weld_out;
    std::vector<uint8_t> weld_mark;
    // corner position -> the corners it shares an edge with (hash chains)
    struct WeldLink { uint64_t key; float x, y; int next; };
    std::vector<WeldLink> weld_links;
    std::vector<int> weld_head;
    // edges by their two corners: used by two different triangles, or only
    // one - a T-junction's long edge has no partner. (GT also lays zero-area
    // triangles along such seams; those do not count.)
    struct WeldEdge { uint64_t a, b; float cx, cy; bool any, shared; };
    std::vector<WeldEdge> weld_edges;
    std::vector<int> weld_ehead;
    static uint64_t weld_key(float x, float y) {
        uint32_t a, b;
        memcpy(&a, &x, 4);
        memcpy(&b, &y, 4);
        return (uint64_t)a << 32 | b;
    }
    static uint32_t weld_hash(uint64_t k) {
        k ^= k >> 29; k *= 0xBF58476D1CE4E5B9ull; k ^= k >> 32;
        return (uint32_t)k;
    }
    std::vector<int> weld_enext;
    void weld_tjunctions() {
        // A T-junction corner shares an edge with an end of the long edge
        // (the small quads' corner at that end), so only those are tested.
        // It is the 3D midpoint rounded to whole units, so it lies up to about
        // half a unit off the edge: h / 2z pixels, more the nearer it is.
        // Allowed: 200 / w (w = view depth), 0.1 to 0.5 px.
        constexpr float MIN_EDGE = 2.0f, FAR_W = 10000.0f;   // native pixels, view depth
        auto tol_for = [](const HwVtx& a, const HwVtx& b) {
            float w = std::min(a.w, b.w);
            return w > 1.0f ? std::clamp(200.0f / w, 0.1f, 0.5f) : 0.1f;
        };
        LARGE_INTEGER t0;
        QueryPerformanceCounter(&t0);
        weld_mark.assign(verts.size() / 3 + 1, 0);
        size_t hs = 1024;
        while (hs < weld_tris.size() * 4) hs <<= 1;
        weld_head.assign(hs, -1);
        weld_links.clear();
        size_t es = hs * 2;
        weld_ehead.assign(es, -1);
        weld_edges.clear();
        weld_edges.reserve(weld_tris.size() * 3);
        auto edge_slot = [&](uint64_t ka, uint64_t kb) -> int& {
            if (ka > kb) std::swap(ka, kb);
            return weld_ehead[weld_hash(ka ^ (kb * 0x9E3779B97F4A7C15ull)) & (es - 1)];
        };
        std::vector<int>& enext = weld_enext;   // edge hash chains
        enext.clear();
        auto edge_add = [&](const HwVtx& p0, const HwVtx& q0, const HwVtx& r) {
            uint64_t ka = weld_key(p0.x, p0.y), kb = weld_key(q0.x, q0.y);
            const HwVtx *p = &p0, *q = &q0;
            if (ka > kb) { std::swap(ka, kb); std::swap(p, q); }
            float dx = q->x - p->x, dy = q->y - p->y;
            float side = dx * (r.y - p->y) - dy * (r.x - p->x);   // |side| / length = distance of r
            bool flat = std::fabs(side) <= tol_for(*p, *q) * std::sqrt(dx * dx + dy * dy);
            int& h = edge_slot(ka, kb);
            for (int i = h; i >= 0; i = enext[i]) {
                WeldEdge& E = weld_edges[i];
                if (E.a != ka || E.b != kb) continue;
                if (flat) return;
                if (!E.any) { E.any = true; E.cx = r.x; E.cy = r.y; }
                else if (E.cx != r.x || E.cy != r.y) E.shared = true;   // (the same triangle again: a semi pass)
                return;
            }
            weld_edges.push_back({ka, kb, r.x, r.y, !flat, false});
            enext.push_back(h);
            h = (int)weld_edges.size() - 1;
        };
        auto edge_shared = [&](const HwVtx& p, const HwVtx& q) {
            uint64_t ka = weld_key(p.x, p.y), kb = weld_key(q.x, q.y);
            if (ka > kb) std::swap(ka, kb);
            for (int i = edge_slot(ka, kb); i >= 0; i = enext[i])
                if (weld_edges[i].a == ka && weld_edges[i].b == kb) return weld_edges[i].shared;
            return false;
        };
        auto link = [&](const HwVtx& a, const HwVtx& b) {
            uint64_t k = weld_key(a.x, a.y);
            int& h = weld_head[weld_hash(k) & (hs - 1)];
            weld_links.push_back({k, b.x, b.y, h});
            h = (int)weld_links.size() - 1;
        };
        for (uint32_t t : weld_tris) {
            if (t % 3 || t + 3 > verts.size()) continue;
            if (std::min({verts[t].w, verts[t + 1].w, verts[t + 2].w}) > FAR_W) continue;   // (never tested)
            weld_mark[t / 3] = 1;
            for (int k = 0; k < 3; k++) {
                const HwVtx &p = verts[t + k], &q = verts[t + (k + 1) % 3];
                if (p.x == q.x && p.y == q.y) continue;
                link(p, q);
                link(q, p);
                edge_add(p, q, verts[t + (k + 2) % 3]);
            }
        }
        // the corner nearest to a that lies strictly inside edge a-b, within TOL of it
        LARGE_INTEGER tb;
        QueryPerformanceCounter(&tb);
        long long scans = 0; int maxrun = 0; float pile_x = 0, pile_y = 0, pile_w = 0;
        auto find_t = [&](const HwVtx& a, const HwVtx& b, const HwVtx& c, float* px, float* py, float* best_t) {
            float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
            // (distant scenery: a gap there is sub-pixel, and its crowded corners
            // would only cost time)
            if (l2 < MIN_EDGE * MIN_EDGE || std::min(a.w, b.w) > FAR_W || edge_shared(a, b)) return false;
            const float TOL = tol_for(a, b);
            float len = std::sqrt(l2), ex = TOL / len;
            bool found = false;
            *best_t = 2.0f;
            // A corner on the road's seams links to a handful of others. Some
            // views pile hundreds of corners onto one screen point (SSR5: up
            // to 1,600, and scanning them for every edge there took 45 ms of
            // a frame); such a point is no T-junction, so it is left alone.
            constexpr int MAX_LINKS = 32;
            for (const HwVtx* e : {&a, &b}) {
                uint64_t k = weld_key(e->x, e->y);
                int run = 0;
                float bt = *best_t, bx = 0, by = 0;
                bool hit = false;
                for (int i = weld_head[weld_hash(k) & (hs - 1)]; i >= 0; i = weld_links[i].next) {
                    const WeldLink& L = weld_links[i];
                    scans++;
                    if (L.key != k) continue;
                    if (++run > MAX_LINKS) { hit = false; pile_x = e->x; pile_y = e->y; pile_w = e->w; break; }
                    maxrun = std::max(maxrun, run);
                    if (L.x == c.x && L.y == c.y) continue;   // (a sliver's own corner)
                    float qx = L.x - a.x, qy = L.y - a.y;
                    float t = (qx * dx + qy * dy) / l2;
                    if (t <= ex || t >= 1.0f - ex || t >= bt) continue;
                    if (std::fabs(qx * dy - qy * dx) > TOL * len) continue;
                    bt = t; bx = L.x; by = L.y;
                    hit = true;
                }
                if (hit) { *best_t = bt; *px = bx; *py = by; found = true; }
            }
            return found;
        };
        // a point on edge a-b moved to (x, y), attributes interpolated
        // perspective-correctly (attribute / w is linear on screen)
        auto split_vtx = [&](const HwVtx& a, const HwVtx& b, float x, float y, float t) {
            HwVtx v = a;
            v.x = x; v.y = y;
            float qa = 1.0f / a.w, qb = 1.0f / b.w, q = qa + (qb - qa) * t;
            float ka = qa * (1.0f - t) / q, kb = qb * t / q;
            v.w = 1.0f / q;
            v.u = a.u * ka + b.u * kb;
            v.v = a.v * ka + b.v * kb;
            uint32_t c = 0;
            for (int i = 0; i < 32; i += 8) {
                float ch = (float)((a.color >> i) & 255) * ka + (float)((b.color >> i) & 255) * kb;
                c |= (uint32_t)std::clamp((int)std::lround(ch), 0, 255) << i;
            }
            v.color = c;
            return v;
        };
        weld_out.clear();
        weld_out.reserve(verts.size() + verts.size() / 4);
        std::vector<Batch> nb;
        nb.reserve(batches.size());
        int splits = 0;
        for (const Batch& b : batches) {
            Batch o = b;
            o.start = (uint32_t)weld_out.size();
            for (uint32_t i = b.start; i + 3 <= b.start + b.count; i += 3) {
                if (i % 3 || !weld_mark[i / 3]) {
                    weld_out.insert(weld_out.end(), &verts[i], &verts[i] + 3);
                    continue;
                }
                // (at most MAX_SPLIT splits per triangle: a slip-up must not run away)
                constexpr int MAX_SPLIT = 8;
                HwVtx stack[MAX_SPLIT + 1][3];
                int sp = 0, left = MAX_SPLIT;
                memcpy(stack[sp++], &verts[i], sizeof(HwVtx) * 3);
                while (sp) {
                    HwVtx tri[3];
                    memcpy(tri, stack[--sp], sizeof tri);
                    int e = 0;
                    float t = 0, mx = 0, my = 0;
                    bool hit = false;
                    if (left > 0)
                        for (e = 0; e < 3 && !hit; e++)
                            hit = find_t(tri[e], tri[(e + 1) % 3], tri[(e + 2) % 3], &mx, &my, &t);
                    if (!hit) { weld_out.insert(weld_out.end(), tri, tri + 3); continue; }
                    e--;
                    HwVtx m = split_vtx(tri[e], tri[(e + 1) % 3], mx, my, t);
                    memcpy(stack[sp], tri, sizeof tri);
                    stack[sp++][(e + 1) % 3] = m;
                    memcpy(stack[sp], tri, sizeof tri);
                    stack[sp++][e] = m;
                    splits++;
                    left--;
                }
            }
            o.count = (uint32_t)weld_out.size() - o.start;
            nb.push_back(o);
        }
        if (weld_out.size() > VB_CAP) return;   // (keep the list as it was)
        verts.swap(weld_out);
        batches.swap(nb);
        if (const char* e = dev_env("GT_WELDLOG")) {
            (void)e;
            static int n;
            static double worst;
            LARGE_INTEGER t1, f;
            QueryPerformanceCounter(&t1);
            QueryPerformanceFrequency(&f);
            double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
            worst = std::max(worst, ms);
            double build = (double)(tb.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
            if (ms > 4.0) rt_log(LOG_GPU, "weld slow: %zu tris, %zu verts, %zu links, %d splits, %.2f ms (build %.2f), %lld link scans, longest corner %d, a crowded one at %.2f,%.2f w %.1f", weld_tris.size(), verts.size(), weld_links.size(), splits, ms, build, scans, maxrun, pile_x, pile_y, pile_w);
            if (++n % 60 == 0) { rt_log(LOG_GPU, "weld: %zu tris checked of %zu verts, %zu links, %d splits, %.2f ms (build %.2f, worst %.2f)", weld_tris.size(), verts.size(), weld_links.size(), splits, ms, build, worst); worst = 0; }
        }
    }

    // ---- supersampled front-end layer --------------------------------------
    // A VRAM rectangle (exclusive max) in the layer's pixels, cut to the layer.
    RECT ss_rect(float x0, float y0, float x1, float y1) const {
        RECT r;
        r.left = std::clamp((LONG)std::floor((x0 - ss_wx) * ss_kx + 0.001f), 0L, (LONG)ss_tw);
        r.top = std::clamp((LONG)std::floor((y0 - ss_wy) * ss_ky + 0.001f), 0L, (LONG)ss_th);
        r.right = std::clamp((LONG)std::ceil((x1 - ss_wx) * ss_kx - 0.001f), 0L, (LONG)ss_tw);
        r.bottom = std::clamp((LONG)std::ceil((y1 - ss_wy) * ss_ky - 0.001f), 0L, (LONG)ss_th);
        return r;
    }
    void ss_release() {
        if (ss_rtv) ss_rtv->Release();
        if (ss_srv) ss_srv->Release();
        if (ss_tex) ss_tex->Release();
        if (ss_tmp) ss_tmp->Release();
        ss_rtv = nullptr; ss_srv = nullptr; ss_tex = nullptr; ss_tmp = nullptr;
        ss_on = false;
        ss_ww = ss_wh = ss_tw = ss_th = 0;
    }
    // Draw the VRAM-shaped target's x,y,w,h into the same place of the layer
    // (its contents when the layer starts, or after a copy from outside it).
    void ss_seed(int x, int y, int w, int h) {
        RECT r = ss_rect((float)x, (float)y, (float)(x + w), (float)(y + h));
        if (r.right <= r.left || r.bottom <= r.top) return;
        // back to VRAM units from the whole layer pixels, so the source matches exactly
        float vx0 = ss_wx + r.left / ss_kx, vy0 = ss_wy + r.top / ss_ky;
        float vx1 = ss_wx + r.right / ss_kx, vy1 = ss_wy + r.bottom / ss_ky;
        struct { float src[4]; int disp[4]; float scale[4]; } c{};
        c.src[0] = vx0 / 1024.0f; c.src[1] = vy0 / 512.0f; c.src[2] = vx1 / 1024.0f; c.src[3] = vy1 / 512.0f;
        c.scale[3] = 1;   // premultiplied: alpha kept as it is
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        memcpy(m.pData, &c, sizeof c);
        ctx->Unmap(cb, 0);
        ctx->OMSetRenderTargets(1, &ss_rtv, nullptr);
        D3D11_VIEWPORT vp{(float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top), 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(rs);
        ctx->RSSetScissorRects(1, &r);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(fsvs, nullptr, 0);
        ctx->PSSetShader(fsps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &cb);
        ID3D11ShaderResourceView* srvs[2] = {vram_srv, rt_srv};
        ctx->PSSetShaderResources(0, 2, srvs);
        ctx->PSSetSamplers(0, 1, &samp);
        ctx->OMSetBlendState(blend[0], nullptr, 0xFFFFFFFF);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
        ctx->PSSetShaderResources(0, 2, none);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
    }
    // A VRAM-to-VRAM copy onto the layer: within it when the source is inside,
    // otherwise from the (already copied) VRAM-shaped target.
    void ss_copy(int sx0, int sy0, int dx, int dy, int w, int h) {
        if (dx >= ss_wx + ss_ww || dx + w <= ss_wx || dy >= ss_wy + ss_wh || dy + h <= ss_wy) return;
        bool inside = sx0 >= ss_wx && sy0 >= ss_wy && sx0 + w <= ss_wx + ss_ww && sy0 + h <= ss_wy + ss_wh &&
                      dx >= ss_wx && dy >= ss_wy && dx + w <= ss_wx + ss_ww && dy + h <= ss_wy + ss_wh;
        if (inside) {
            RECT s = ss_rect((float)sx0, (float)sy0, (float)(sx0 + w), (float)(sy0 + h));
            RECT d = ss_rect((float)dx, (float)dy, (float)(dx + w), (float)(dy + h));
            UINT cw = (UINT)std::min(s.right - s.left, std::min(d.right - d.left, (LONG)ss_tw - d.left));
            UINT ch = (UINT)std::min(s.bottom - s.top, std::min(d.bottom - d.top, (LONG)ss_th - d.top));
            if (!ss_tmp) {
                D3D11_TEXTURE2D_DESC td{};
                ss_tex->GetDesc(&td);
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(dev->CreateTexture2D(&td, nullptr, &ss_tmp))) { ss_seed(dx, dy, w, h); return; }
            }
            if (!cw || !ch) return;
            D3D11_BOX box{(UINT)s.left, (UINT)s.top, 0, (UINT)s.left + cw, (UINT)s.top + ch, 1};
            ctx->CopySubresourceRegion(ss_tmp, 0, (UINT)s.left, (UINT)s.top, 0, ss_tex, 0, &box);
            ctx->CopySubresourceRegion(ss_tex, 0, (UINT)d.left, (UINT)d.top, 0, ss_tmp, 0, &box);
        } else {
            ss_seed(dx, dy, w, h);
        }
    }
    // Once per presented frame: switch the layer on for redrawn front-end
    // screens, over both frame buffers, seeded from the VRAM-shaped target.
    void ss_update(const DisplayInfo& d) {
        bool want = ss_ssaa >= 1 && fe_screen() != FE_NONE && d.enabled && d.w && d.h && !d.depth24;
        if (!want) {
            ss_on = false;
            if (ss_tex && ++ss_idle > 180) ss_release();   // races get the memory back
            return;
        }
        ss_idle = 0;
        // the frame buffers: the shown one and the one before it (same size)
        int x0 = (int)d.x, y0 = (int)d.y, x1 = x0 + (int)d.w, y1 = y0 + (int)d.h;
        const DispRect& o = disp_rect[1];
        if (o.w == (int)d.w && o.h == (int)d.h) {
            x0 = std::min(x0, o.x); y0 = std::min(y0, o.y);
            x1 = std::max(x1, o.x + o.w); y1 = std::max(y1, o.y + o.h);
        }
        x0 = std::max(x0, 0); y0 = std::max(y0, 0); x1 = std::min(x1, 1024); y1 = std::min(y1, 512);
        if (x1 <= x0 || y1 <= y0) { ss_on = false; return; }
        if (ss_on && x0 >= ss_wx && y0 >= ss_wy && x1 <= ss_wx + ss_ww && y1 <= ss_wy + ss_wh) return;
        if (ss_on) {   // a buffer outside the window: grow it
            x0 = std::min(x0, ss_wx); y0 = std::min(y0, ss_wy);
            x1 = std::max(x1, ss_wx + ss_ww); y1 = std::max(y1, ss_wy + ss_wh);
        }
        // Scale: the redrawn screens enlarge the game's picture by up to about
        // 5 output px per 320x240 unit at 1080 lines; menu_ssaa times that.
        float e = 5.0f * (float)out_h / 1080.0f * (float)ss_ssaa;
        float kx = std::max((float)sx, e * 320.0f / (float)d.w), ky = std::max((float)sy, e * 240.0f / (float)d.h);
        int ww = x1 - x0, wh = y1 - y0;
        float lim = std::min({16384.0f / (ww * kx), 16384.0f / (wh * ky), std::sqrt(48e6f / (ww * kx * wh * ky))});
        if (lim < 1.0f) { kx *= lim; ky *= lim; }
        int tw = std::max(1, (int)std::ceil(ww * kx)), th = std::max(1, (int)std::ceil(wh * ky));
        kx = (float)tw / ww; ky = (float)th / wh;   // the shader maps the window onto the whole layer
        if (tw != ss_tw || th != ss_th) {
            ss_release();
            D3D11_TEXTURE2D_DESC td{};
            td.Width = (UINT)tw; td.Height = (UINT)th;
            td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &ss_tex))) {
                rt_log(LOG_GPU, "menu supersampling: %dx%d alloc failed", tw, th);
                ss_ssaa = 0;   // not again
                return;
            }
            dev->CreateRenderTargetView(ss_tex, nullptr, &ss_rtv);
            dev->CreateShaderResourceView(ss_tex, nullptr, &ss_srv);
            ss_tw = tw; ss_th = th;
            rt_log(LOG_GPU, "menu supersampling: layer %dx%d for VRAM %d,%d %dx%d (%.2f x %.2f)", tw, th, x0, y0, ww, wh, kx, ky);
        }
        ss_wx = x0; ss_wy = y0; ss_ww = ww; ss_wh = wh; ss_kx = kx; ss_ky = ky;
        float win[4] = {(float)x0, (float)y0, (float)ww, (float)wh};
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(win_ss, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { ss_on = false; return; }
        memcpy(m.pData, win, sizeof win);
        ctx->Unmap(win_ss, 0);
        ss_on = true;
        ss_seed(x0, y0, ww, wh);
    }

    // ---- widescreen HUD ----------------------------------------------------
    // The 3D scene is widened through the GTE, so 2D primitives placed from
    // projected points (smoke, sparks, position markers) are already right.
    // Only the HUD must be pulled back to 4:3 proportions. DD2 links the HUD
    // in front of every 3D primitive of its display list, so 2D primitives
    // are kept as candidates until the list ends, and a later 3D primitive in
    // the same list demotes them to world sprites.
    // hud: written by one of GT's race HUD elements (gt_hud.cpp), so never a
    // world sprite whatever follows it.
    struct Cand { uint32_t start, count; float x0, w; bool hud = gt_hud_screen_packet(g_dma_packet); };
    std::vector<Cand> cands;
    // A 3D primitive follows: the 2D primitives before it in this list are
    // world sprites, except the race HUD's own. A later packet that happened
    // to share a pixel with a projected point used to demote the position
    // box, which then jumped left (unsqueezed) on random frames.
    void demote_cands() {
        cands.erase(std::remove_if(cands.begin(), cands.end(), [](const Cand& c) { return !c.hud; }), cands.end());
    }
    uint32_t flush_gen = 0;

    bool hud_active() const { return hud_mode && ws2d() < 1.0f && (frame3d || gte_prims > 30); }

    struct Box { float x0, x1, y0, y1; };
    Box extent(const Cand& c) const {
        const HwVtx* q = &verts[c.start];
        Box b{q[0].x, q[0].x, q[0].y, q[0].y};
        for (uint32_t i = 1; i < c.count; i++) {
            b.x0 = std::min(b.x0, q[i].x); b.x1 = std::max(b.x1, q[i].x);
            b.y0 = std::min(b.y0, q[i].y); b.y1 = std::max(b.y1, q[i].y);
        }
        return b;
    }
    void squeeze_to(const Cand& c, float anchor) {
        float ws = ws2d();
        HwVtx* q = &verts[c.start];
        for (uint32_t i = 0; i < c.count; i++) q[i].x = anchor + (q[i].x - anchor) * ws;
    }
    bool valid(const Cand& c) const { return c.w >= 64 && c.start + c.count <= verts.size(); }

    // Squeeze a set of HUD primitives about the screen centre: the HUD keeps
    // its 4:3 proportions. With hud=2 the race HUD elements have already been
    // moved out to the screen edges in the game's own coordinates
    // (gt_hud.cpp edge_shift), so they land at the sides of the 16:9 picture
    // while messages and the countdown stay centred.
    void squeeze_hud(std::vector<Cand>& list) {
        for (const Cand& c : list) {
            if (!valid(c)) continue;
            Box b = extent(c);
            if (b.x1 - b.x0 > c.w * 0.9f) continue;   // full-screen overlay
            squeeze_to(c, c.x0 + c.w * 0.5f);
        }
    }
    // ---- HD menu text -------------------------------------------------------
    // A glyph of the game's text system: draw its character with the vector
    // font over the glyph's own cell (same place, size, colour and blending),
    // in place of the 320x240 sprite. v: the quad's first triangle
    // (top-left, top-right, bottom-left).
    bool push_text_glyph(HwVtx* v, std::vector<HwVtx>& out, int& blend_mode, const RState& draw) {
        if (g_dma_packet == last_glyph_pkt && g_dma_list_no == last_glyph_list) return true;   // second triangle
        TextGlyph tg;
        if (!text_glyph(g_dma_packet, tg)) return false;
        last_glyph_pkt = g_dma_packet;
        last_glyph_list = g_dma_list_no;
        float du = v[1].u - v[0].u, dv = v[2].v - v[0].v;
        if (du < 1 || dv < 1 || v[1].x <= v[0].x || v[2].y <= v[0].y) return false;   // flipped: keep the sprite
        float kx = (v[1].x - v[0].x) / du, ky = (v[2].y - v[0].y) / dv;   // screen px per texel
        int u0 = (int)v[0].u, v0 = (int)v[0].v;
        GlyphInk ink;
        FontGlyph fg;
        if (tg.c == ' ' || !glyph_ink(draw, soft->vram(), u0, v0, u0 + (int)du, v0 + (int)dv, ink) ||
            !overlay.glyph(tg.c, fg) || !fg.ink)
            return true;   // nothing visible
        FontMetrics fm = overlay.metrics();
        float top_v = tg.lower_only ? fm.x_top : fm.cap_top;
        float y_cap = v[0].y + tg.cap_v * ky, y_base = v[0].y + tg.base_v * ky;
        float s = (y_base - y_cap) / (fm.base - top_v);           // screen px per atlas px (vertical)
        float sxs = s * kx / ky;                                  // the art's own aspect
        float cx = v[0].x + kx * (ink.l + ink.r) * 0.5f;
        cx += text_layout(tg, sxs, y_base - y_cap)[tg.j];
        float x0 = cx - (fg.ink_l + fg.ink_r) * 0.5f * sxs, x1 = x0 + fg.w * sxs;
        float y0 = y_base - fm.base * s, y1 = y0 + fg.h * s;
        // colour: the glyph's fill, modulated like the sprite
        uint32_t mod = v[0].color;
        auto col = [&](uint32_t rgb) {
            int c[3];
            for (int k = 0; k < 3; k++) {
                int t = (rgb >> (8 * k)) & 255, m = (mod >> (8 * k)) & 255;
                c[k] = draw.raw ? t : std::min(255, t * m / 128);
            }
            return rgba(c[0], c[1], c[2]);
        };
        (void)x1; (void)y0; (void)y1;
        uint32_t ct = col(ink.top), cb = col(ink.bot);
        blend_mode = draw.semi && ink.stp ? 1 + (int)draw.semi_mode : 0;
        emit_glyph(out, fg, x0, y_base, sxs, s, ct, cb, (uint32_t)blend_mode);
        return true;
    }

    // One vector-font glyph: cell left edge x0, baseline y_base, scale sx/sy
    // (screen px per atlas px), vertical gradient ct -> cb between the cap
    // line and the baseline. win: blend mode (see the pixel shader).
    void emit_glyph(std::vector<HwVtx>& out, const FontGlyph& fg, float x0, float y_base, float sx, float sy,
                    uint32_t ct, uint32_t cb, uint32_t win) {
        FontMetrics fm = overlay.metrics();
        float x1 = x0 + fg.w * sx, y0 = y_base - fm.base * sy, y1 = y0 + fg.h * sy;
        uint32_t tex = F_FONT << 22;
        float ya = y0 + fm.cap_top * sy, yb = y_base;
        float fv0 = fg.v0, fv1 = fg.v1, fva = fv0 + (fv1 - fv0) * fm.cap_top / fg.h, fvb = fv0 + (fv1 - fv0) * fm.base / fg.h;
        auto vtx = [&](float x, float y, float u, float vv, uint32_t c) { return HwVtx{x, y, 1.0f, c, u, vv, tex, win, 0}; };
        auto quad = [&](float ya_, float yb_, float va_, float vb_, uint32_t c0, uint32_t c1) {
            HwVtx a = vtx(x0, ya_, fg.u0, va_, c0), b = vtx(x1, ya_, fg.u1, va_, c0);
            HwVtx c = vtx(x0, yb_, fg.u0, vb_, c1), d = vtx(x1, yb_, fg.u1, vb_, c1);
            out.insert(out.end(), {a, b, c, b, d, c});
        };
        quad(y0, ya, fv0, fva, ct, ct);
        quad(ya, yb, fva, fvb, ct, cb);
        quad(yb, y1, fvb, fv1, cb, cb);
    }

    // A word image (message, pause menu item, button label): its text in the
    // vector font, stretched over the image's ink box, in the image's colours
    // with a soft drop shadow, drawn where the sprite would have been.
    uint32_t last_word_pkt = 0, last_word_list = 0;
    void push_word(const HudItem& it, const RState& draw, const RState& clip, uint32_t mod, bool world) {
        if (g_dma_packet == last_word_pkt && g_dma_list_no == last_word_list) return;   // second triangle
        last_word_pkt = g_dma_packet;
        last_word_list = g_dma_list_no;
        const char* t = hud_word_text(it.id);
        FontMetrics fm = overlay.metrics();
        float pen = 0, hl = 0, hr = 0;
        bool any = false;
        for (const char* q = t; *q; q++) {
            FontGlyph g;
            if (!overlay.glyph((unsigned char)*q, g)) continue;
            if (g.ink) {
                if (!any) hl = pen + g.ink_l - g.pad;
                hr = pen + g.ink_r - g.pad;
                any = true;
            }
            pen += g.adv;
        }
        if (!any || hr <= hl) return;
        float X0 = it.x0 + (float)clip.clip_x0, X1 = it.x1 + (float)clip.clip_x0;
        float Y0 = it.y0 + (float)clip.clip_y0, Y1 = it.y1 + (float)clip.clip_y0;
        float sy = (Y1 - Y0) / (fm.base - fm.cap_top), sx = (X1 - X0) / (hr - hl);
        auto col = [&](uint32_t rgb, int a) {
            int c[3];
            for (int k = 0; k < 3; k++) {
                int v = (rgb >> (8 * k)) & 255, m = (mod >> (8 * k)) & 255;
                c[k] = draw.raw ? v : std::min(255, v * m / 128);
            }
            return (uint32_t)c[0] | ((uint32_t)c[1] << 8) | ((uint32_t)c[2] << 16) | ((uint32_t)a << 24);
        };
        int bm = draw.semi && it.stp ? 1 + (int)draw.semi_mode : 0;
        std::vector<HwVtx> q;
        float sh = std::max(0.5f, (Y1 - Y0) * 0.08f);
        for (int pass = bm == 0 ? 0 : 1; pass < 2; pass++) {   // shadow only under opaque text
            float x = X0 - hl * sx + (pass ? 0 : sh), y = Y1 + (pass ? 0 : sh);
            uint32_t ct = pass ? col(it.rgb, 255) : 0x99000000u, cb = pass ? col(it.rgb2, 255) : 0x99000000u;
            for (const char* c = t; *c; c++) {
                FontGlyph g;
                if (!overlay.glyph((unsigned char)*c, g)) continue;
                if (g.ink) emit_glyph(q, g, x - g.pad * sx, y, sx, sy, ct, cb, (uint32_t)bm);
                x += g.adv * sx;
            }
        }
        if (q.empty()) return;
        all_prims++;
        if (world) { gte_prims++; demote_cands(); }
        uint32_t gen = flush_gen, start = (uint32_t)verts.size();
        push(q.data(), (int)q.size(), bm <= 1 ? BLEND_PREMUL : bm == 3 ? 3 : 2, scissor_for(draw));
        if (world || gen != flush_gen || !hud_mode || ws2d() >= 1.0f) return;
        cands.push_back({start, (uint32_t)verts.size() - start, (float)clip.clip_x0, (float)(clip.clip_x1 - clip.clip_x0 + 1)});
    }

    // Word images placed through the GTE (front-end button labels).
    bool word_3d(HwVtx* v, const RState& s) {
        if (!menu_hd || !g_dma_packet || !s.textured || !hud_word_size(s.uv_u1 - s.uv_u0, s.uv_v1 - s.uv_v0)) return false;
        float x0 = std::min({v[0].x, v[1].x, v[2].x}), x1 = std::max({v[0].x, v[1].x, v[2].x});
        float y0 = std::min({v[0].y, v[1].y, v[2].y}), y1 = std::max({v[0].y, v[1].y, v[2].y});
        HudItem it;
        if (!hud_classify(s, soft->vram(), x0, y0, x1, y1, it) || it.kind != HUD_WORD) return false;
        if (hud_word_screen(it.id)) {
            // A race message whose corners happened to match a world vertex
            // projected onto the same pixel: it is a screen sprite (drawn
            // as 3D it lost the widescreen squeeze and its pixel grid, and
            // the "Race Over" banner jumped from frame to frame).
            for (int i = 0; i < 3; i++) { v[i].x = std::round(v[i].x); v[i].y = std::round(v[i].y); v[i].w = 1.0f; }
            push_2d(v, 3, s, s);
            return true;
        }
        push_word(it, s, s, v[0].color, true);
        return true;
    }

    // Text glyphs replace their sprite whether or not the game placed them
    // through the GTE (menu strings are): true when handled.
    bool text_glyph_2d(HwVtx* v, int n, const RState& draw, const RState& clip, bool world = false) {
        if (!menu_hd || !g_dma_packet || !draw.textured || n != 3) return false;
        std::vector<HwVtx> q;
        int bm = 0;
        if (!push_text_glyph(v, q, bm, draw)) return false;
        if (q.empty()) return true;
        all_prims++;
        if (world) {   // placed through the GTE: counts and sorts like the 3D sprite it replaces
            gte_prims++;
            demote_cands();
        }
        uint32_t gen = flush_gen, start = (uint32_t)verts.size();
        push(q.data(), (int)q.size(), bm <= 1 ? BLEND_PREMUL : bm == 3 ? 3 : 2, scissor_for(draw));
        // a 2D glyph (pause menu in a race) is squeezed with the HUD like the sprite would be
        if (world || gen != flush_gen || !hud_mode || ws2d() >= 1.0f) return true;
        cands.push_back({start, (uint32_t)verts.size() - start, (float)clip.clip_x0, (float)(clip.clip_x1 - clip.clip_x0 + 1)});
        return true;
    }

    // Controller screen (front end): the game shows a 3D model of the pad
    // (NeGcon or PlayStation pad, ~200 untextured GTE polygons). Seen by the
    // screen's header icon (HD art c7ee5904), the model is hidden and the
    // picture of the pad the prompts follow (hd/ui_pad_xbox.png or
    // ui_pad_dualsense.png, tools/hd_pads.py) is drawn in its place, fitted
    // into the box the model covered the frame before.
    bool pad_screen = false, pad_screen_seen = false;
    bool pad_drawn[2] = {}, pad_box_ok[2] = {};      // per display buffer (VRAM y 0..255 / 256..511)
    float pad_box[2][4] = {}, pad_cur[2][4] = {{1e9f, 1e9f, -1e9f, -1e9f}, {1e9f, 1e9f, -1e9f, -1e9f}};
    bool pad_picture(const HwVtx* v, int n, const RState& s, const RVtx* in) {
        if (!pad_screen || g_in_race || !hd.active() || g_cfg.original_game) return false;
        ID3D11ShaderResourceView* srv = hd.named(prompt_style() == 2 ? "ui_pad_dualsense" : "ui_pad_xbox");
        if (!srv) return false;
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        for (int i = 1; i < n; i++) {
            x0 = std::min(x0, v[i].x); x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y); y1 = std::max(y1, v[i].y);
        }
        int b = (y0 + y1) * 0.5f >= 256.0f ? 1 : 0;
        float* box = pad_box[b];
        if (s.textured) {
            // the model's textured parts (logo plate, d-pad, Start / Select):
            // in front of the wall's plane (depth 240) and inside the body
            if (!s.persp || !pad_box_ok[b]) return false;
            for (int i = 0; i < n; i++)
                if (in[i].w < 150.0f || in[i].w > 236.0f) return false;
            if (x0 < box[0] - 1 || x1 > box[2] + 1 || y0 < box[1] - 1 || y1 > box[3] + 1) return false;
        } else {
            float* c = pad_cur[b];
            c[0] = std::min(c[0], x0); c[1] = std::min(c[1], y0);
            c[2] = std::max(c[2], x1); c[3] = std::max(c[3], y1);
        }
        gte_prims++;
        all_prims++;
        if (pad_drawn[b] || !pad_box_ok[b]) return true;
        pad_drawn[b] = true;
        float bw = box[2] - box[0], bh = box[3] - box[1];
        float k = std::min(bw / 136.0f, bh / 100.0f) * 1.04f;   // picture frame: 136 x 100 texels
        float cx = (box[0] + box[2]) * 0.5f, cy = (box[1] + box[3]) * 0.5f;
        float qx0 = cx - 68.0f * k, qx1 = cx + 68.0f * k, qy0 = cy - 50.0f * k, qy1 = cy + 50.0f * k;
        uint32_t tex = (uint32_t)(F_HD | F_RAW) << 22;
        auto mk = [&](float px, float py, float u, float vv) { return HwVtx{px, py, 1.0f, 0xFFFFFFFFu, u, vv, tex, 0}; };
        HwVtx q[6];
        q[0] = mk(qx0, qy0, 0, 0); q[1] = mk(qx1, qy0, 1, 0); q[2] = mk(qx0, qy1, 0, 1);
        q[3] = q[1]; q[4] = mk(qx1, qy1, 1, 1); q[5] = q[2];
        push(q, 6, BLEND_PREMUL, scissor_for(s), srv);
        return true;
    }
    void pad_frame_end() {
        pad_screen = pad_screen_seen;
        pad_screen_seen = false;
        for (int b = 0; b < 2; b++) {
            float* c = pad_cur[b];
            pad_drawn[b] = false;
            // the box of the last frame that drew the model into this buffer;
            // forgotten once the screen is left
            if (c[2] > c[0]) { memcpy(pad_box[b], c, sizeof pad_box[b]); pad_box_ok[b] = true; }
            else if (!pad_screen) pad_box_ok[b] = false;
            c[0] = c[1] = 1e9f;
            c[2] = c[3] = -1e9f;
        }
    }

    // HD sky (hd/sky_<course>.png, tools/hd_sky.py; gt_sky.cpp). GT links
    // its race sky into the two deepest entries of the ordering table: the
    // sky / ground fills and a Gouraud dome, then a ring of textured mountain
    // (or skyline) panels. The first polygon of a display list there becomes
    // one quad over the drawing area that looks the panorama up per pixel from
    // the camera's view direction; the fills and the dome are dropped, the
    // ring is drawn over it as usual. Camera: the rotation and GTE H / OFX /
    // OFY the sky was projected with, and the widescreen factor, so the
    // horizon sits where the game's projection puts it.
    HdAssets skies;              // only the named sky_*.png images (no upload matching)
    bool skies_ok = false;
    uint32_t sky_list = ~0u;
    //
    // HD hills (hd/hill_<course>_<key>.png, tools/hd_hills.py): each textured
    // panel of the ring is looked up by its texture page, CLUT and uv box (the
    // key GT_HILLLOG captures them under, gpu.cpp) and drawn from the 8x
    // replacement in its place, with the game's colour modulation.
    bool hill_prim(HwVtx* v, const RState& s, const GtSkyView& sv) {
        if (!g_cfg.hd_hills || s.tex_depth != 0) return false;
        char key[128];
        snprintf(key, sizeof key, "hill_%s_p%d_%d_c%d_%d_d%d_%d_%d_%d_%d", sv.name + 4, s.tpx, s.tpy, s.clut_x, s.clut_y,
                 s.tex_depth, s.uv_u0, s.uv_v0, s.uv_u1, s.uv_v1);
        ID3D11ShaderResourceView* srv = skies.named(key);
        if (!srv) return false;
        all_prims++;
        float w = (float)(s.uv_u1 - s.uv_u0 + 1), h = (float)(s.uv_v1 - s.uv_v0 + 1);
        uint32_t tex = pack_tex(s, F_HD | (s.raw ? F_RAW : 0));
        uint32_t mode = s.semi ? 1 + s.semi_mode : 0;
        for (int i = 0; i < 3; i++) {
            v[i].u = (v[i].u - (float)s.uv_u0) / w;
            v[i].v = (v[i].v - (float)s.uv_v0) / h;
            v[i].tex = tex;
            v[i].win = mode;
        }
        push(v, 3, mode <= 1 ? BLEND_PREMUL : mode == 3 ? 3 : 2, scissor_for(s), srv);
        return true;
    }

    bool ring_replaced(const char* sky_name) {
        static std::string last;
        static bool ans = false;
        if (last != sky_name) {
            last = sky_name;
            ans = skies.named(("noring_" + std::string(sky_name + 4)).c_str()) != nullptr;
        }
        return ans;
    }

    bool sky_prim(HwVtx* v, const RState& s) {
        GtSkyView sv;
        if (!skies_ok || !g_dma_ot_entry || !gt_sky_view(g_dma_ot_entry, &sv)) return false;
        // the panorama first (on the list's first sky primitive), then the ring over it
        ID3D11ShaderResourceView* srv = g_cfg.hd_sky ? skies.named(sv.name) : nullptr;
        if (srv && sky_list != g_dma_list_no) {
            sky_list = g_dma_list_no;
            const float* M = sv.m;
            float ws = (float)pgxp_ws_scale();
            uint32_t tex = (uint32_t)(F_HD | F_RAW) << 22;
            auto mk = [&](float x, float y) {
                float vx = (x - (float)s.clip_x0 - sv.ofx) / (sv.h * ws), vy = (y - (float)s.clip_y0 - sv.ofy) / sv.h, vz = 1.0f;
                // world direction = M^T * view direction
                float wx = M[0] * vx + M[3] * vy + M[6] * vz;
                float wy = M[1] * vx + M[4] * vy + M[7] * vz;
                float wz = M[2] * vx + M[5] * vy + M[8] * vz;
                uint32_t zb;
                memcpy(&zb, &wz, 4);
                return HwVtx{x, y, 1.0f, 0xFFFFFFFFu, wx, wy, tex, 8u, zb};
            };
            float x0 = (float)s.clip_x0, y0 = (float)s.clip_y0, x1 = (float)s.clip_x1 + 1, y1 = (float)s.clip_y1 + 1;
            HwVtx q[6] = {mk(x0, y0), mk(x1, y0), mk(x0, y1), mk(x1, y0), mk(x1, y1), mk(x0, y1)};
            push(q, 6, BLEND_PREMUL, scissor_for(s), srv);
        }
        if (s.textured) {
            // a course whose HD sky carries its own skyline (hd/noring_<course>.png,
            // tools/hd_countryside.py): the game's ring of hills is dropped
            if (srv && ring_replaced(sv.name)) { all_prims++; return true; }
            return hill_prim(v, s, sv);   // else the ring panel draws as usual
        }
        if (!srv) return false;
        all_prims++;
        return true;   // fills and dome: replaced by the panorama
    }

    // Race position markers ("1ST" / "2ND" / "3RD" over the three leading
    // opponents): the game's fixed POLY_FT4 packets, one per rank and display
    // list (0x80079F64 + (rank-1) * 80 + list * 40, placed by hooks.cpp), are
    // drawn from the HD art hd/race_marker<rank>.png (tools/hd_art.py) in the
    // game's own place in the list, so nearer cars and scenery still cover them.
    bool push_marker(HwVtx* v, int n, const RState& s) {
        if (!hd_markers || !hd.active() || !s.textured || !g_dma_packet || n != 3) return false;
        uint32_t off = (g_dma_packet & 0x1FFFFF) - 0x79F64;
        if (off >= 3 * 80 || off % 40 || s.uv_u1 - s.uv_u0 != 31 || s.uv_v1 - s.uv_v0 != 25) return false;
        static const char* const names[3] = {"race_marker1", "race_marker2", "race_marker3"};
        ID3D11ShaderResourceView* srv = hd.named(names[off / 80]);
        if (!srv) return false;
        all_prims++;
        uint32_t tex = pack_tex(s, F_HD | (s.raw ? F_RAW : 0));
        uint32_t mode = s.semi ? 1 + s.semi_mode : 0;
        for (int i = 0; i < n; i++) {
            v[i].u = (v[i].u - (float)s.uv_u0) / 31.0f;
            v[i].v = (v[i].v - (float)s.uv_v0) / 25.0f;
            v[i].tex = tex;
            v[i].win = mode;
        }
        push(v, n, mode <= 1 ? BLEND_PREMUL : mode == 3 ? 3 : 2, scissor_for(s), srv);
        return true;
    }

    // ---- redrawn front-end screens (front_end.h) ------------------------------
    // The game's 2D layer is left out: a full-screen opaque background becomes
    // a transparent clear, textured sprites are kept (draw-area relative) for
    // the fe ops that re-place them, the rest is dropped.
    struct FeSpr { HwVtx v[6]; int n; int blend; float x0, y0, x1, y1; };
    std::vector<FeSpr> fe_spr_pending, fe_spr_shown;
    std::vector<FeOp> fe_ops;
    void fe_clear(int x, int y, int w, int h) {
        HwVtx q[6];
        auto mk = [&](float px, float py) { return HwVtx{px, py, 1.0f, 0xFF000000u, 0, 0, 0, 0xFEC1EA00u}; };
        q[0] = mk((float)x, (float)y); q[1] = mk((float)(x + w), (float)y); q[2] = mk((float)x, (float)(y + h));
        q[3] = q[1]; q[4] = mk((float)(x + w), (float)(y + h)); q[5] = q[2];
        RECT sc{x * sx, y * sy, (x + w) * sx, (y + h) * sy};
        push(q, 6, 0, sc);
    }
    void fe_2d(HwVtx* v, int n, const RState& draw, const RState& clip) {
        all_prims++;
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        for (int i = 1; i < n; i++) {
            x0 = std::min(x0, v[i].x); x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y); y1 = std::max(y1, v[i].y);
        }
        float cw = (float)(clip.clip_x1 - clip.clip_x0 + 1), ch = (float)(clip.clip_y1 - clip.clip_y0 + 1);
        if (!draw.semi && n >= 3 && x1 - x0 >= cw * 0.9f && y1 - y0 >= ch * 0.75f) {
            flush();
            fe_clear(clip.clip_x0, clip.clip_y0, (int)cw, (int)ch);
            return;
        }
        // GTMENU paints its screens' pictures in 256-texel tiles and never fills
        // the frame: each opaque tile clears its rectangle instead (so only the
        // 3D car drawn after it stays in the game's layer).
        if (draw.textured && !draw.semi && fe_screen() == FE_GTSCR && x1 - x0 >= 120 && y1 - y0 >= 120) {
            flush();
            fe_clear((int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0));
        }
        if (!draw.textured && n >= 3) {   // boxes, for the redrawn text screens
            uint32_t col = v[0].color & 0xFFFFFF;
            fe_note_box(x0 - clip.clip_x0, y0 - clip.clip_y0, x1 - clip.clip_x0, y1 - clip.clip_y0, col, draw.semi);
            return;
        }
        if (!draw.textured || (n != 6 && n != 3) || fe_spr_pending.size() > 512) return;
        FeSpr f;
        f.n = n;
        f.blend = draw.semi ? 1 + (int)draw.semi_mode : 0;
        uint32_t base = F_TEXTURED | (draw.raw ? F_RAW : 0) | F_FILTER | F_CLAMP;
        for (int i = 0; i < n; i++) {
            f.v[i] = v[i];
            f.v[i].x -= (float)clip.clip_x0;
            f.v[i].y -= (float)clip.clip_y0;
            f.v[i].w = 1.0f;
            f.v[i].tex = pack_tex(draw, base);
        }
        f.x0 = x0 - clip.clip_x0; f.x1 = x1 - clip.clip_x0; f.y0 = y0 - clip.clip_y0; f.y1 = y1 - clip.clip_y0;
        fe_spr_pending.push_back(f);
        {   // its texture key, for the redrawn text screens (word pictures -> HD text)
            float u0 = v[0].u, u1 = v[0].u, w0 = v[0].v, w1 = v[0].v;
            for (int i = 1; i < n; i++) {
                u0 = std::min(u0, v[i].u); u1 = std::max(u1, v[i].u);
                w0 = std::min(w0, v[i].v); w1 = std::max(w1, v[i].v);
            }
            char key[64];
            snprintf(key, sizeof key, "%d_%d_%d_%d_%d_%d_%d_%d", draw.tpx, draw.tpy, draw.clut_x, draw.clut_y, (int)u0, (int)w0,
                     (int)(u1 - u0), (int)(w1 - w0));
            fe_note_sprite(key, f.x0, f.y0, f.x1, f.y1, (int)u0, (int)w0, (int)(u1 - u0), (int)(w1 - w0), v[0].color & 0xFFFFFF);
        }
    }
    bool fe_clip = false;      // a clipped SPRITE op: draws stay inside fe_clip_rc
    D3D11_RECT fe_clip_rc{};
    void fe_draw(const HwVtx* q, int n, ID3D11ShaderResourceView* srv, int blend_mode) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        memcpy(m.pData, q, (size_t)n * sizeof(HwVtx));
        ctx->Unmap(vb, 0);
        UINT stride = sizeof(HwVtx), off = 0;
        ctx->IASetInputLayout(layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->VSSetConstantBuffers(1, 1, &win_full);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &vram_srv);
        if (srv) ctx->PSSetShaderResources(3, 1, &srv);
        ctx->PSSetSamplers(0, 1, &samp);
        ctx->RSSetState(rs);
        D3D11_VIEWPORT full{0, 0, (float)out_w, (float)out_h, 0, 1};
        ctx->RSSetViewports(1, &full);
        D3D11_RECT sc{0, 0, out_w, out_h};
        if (fe_clip) sc = fe_clip_rc;
        ctx->RSSetScissorRects(1, &sc);
        float bf[4] = {0.5f, 0.5f, 0.5f, 0.5f};
        if (blend_mode == 4) bf[0] = bf[1] = bf[2] = bf[3] = 0.25f;
        ctx->OMSetBlendState(blend[blend_mode], bf, 0xFFFFFFFF);
        ctx->Draw((UINT)n, 0);
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
        ctx->PSSetShaderResources(3, 1, &none);
    }
    // A news picture's texture (with mips), made once its decode lands (news.cpp); null until then.
    std::unordered_map<std::string, ID3D11ShaderResourceView*> news_srvs;
    ID3D11ShaderResourceView* news_texture(const std::string& url) {
        auto it = news_srvs.find(url);
        if (it != news_srvs.end()) return it->second;
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        if (!news_image_take(url, px, w, h)) return nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = (UINT)w; td.Height = (UINT)h;
        td.MipLevels = 0; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &tex))) {
            ctx->UpdateSubresource(tex, 0, nullptr, px.data(), (UINT)w * 4, 0);
            dev->CreateShaderResourceView(tex, nullptr, &srv);
            tex->Release();
            if (srv) ctx->GenerateMips(srv);
        }
        news_srvs[url] = srv;   // a failure is not tried again
        return srv;
    }
    // An HD image into an output rectangle (premultiplied; tint alpha < 255 = 1/2 or 1/4 opacity).
    void fe_quad(ID3D11ShaderResourceView* srv, float x0, float y0, float x1, float y1, float u0, float v0, float u1,
                 float v1, uint32_t tint) {
        float kx = 1024.0f / (float)out_w, ky = 512.0f / (float)out_h;
        uint32_t t = (uint32_t)(F_HD | F_RAW) << 22;
        int a = (int)(tint >> 24);
        uint32_t win = a >= 192 ? 0u : a >= 96 ? 1u : 4u;
        auto mk = [&](float X, float Y, float u, float v) { return HwVtx{X * kx, Y * ky, 1.0f, tint, u, v, t, win}; };
        HwVtx q[6] = {mk(x0, y0, u0, v0), mk(x1, y0, u1, v0), mk(x0, y1, u0, v1),
                      mk(x1, y0, u1, v0), mk(x1, y1, u1, v1), mk(x0, y1, u0, v1)};
        fe_draw(q, 6, srv, BLEND_PREMUL);
    }
    // The frame from fe_build's ops; false: not a redrawn screen.
    bool fe_compose(const DisplayInfo& d) {
        if (fe_screen() == FE_NONE) return false;
        fe_ops.clear();
        if (!fe_build(fe_ops, out_w, out_h)) return false;
        draw_fe_ops(d);
        return true;
    }

    // In the game's place in Enhanced Mode (front_end.h fe_gate_hides_game).
    void fe_gate_compose(const DisplayInfo& d) {
        fe_ops.clear();
        if (fe_gate_build(fe_ops, out_w, out_h, frame_prims > 0)) draw_fe_ops(d);
    }

    void draw_fe_ops(const DisplayInfo& d) {
        if (!dirty.empty()) upload_dirty();
        float nx = (float)d.w / 320.0f, ny = (float)d.h / 240.0f;   // native layout units -> display px
        for (const FeOp& op : fe_ops) {
            switch (op.kind) {
            case FeOp::UI: {
                if (op.ui.empty()) break;
                HudOverlay& f = op.font == 1 && race_font_ok ? race_font : overlay;
                f.draw_ui(ctx, op.ui, out_w, out_h);
                break;
            }
            case FeOp::IMAGE: {
                // the car pictures (Collection, dealer line-ups): decoded in the background
                // from the first GT mode screen on, turned into textures a few a frame (pump)
                if (op.image.rfind("news:", 0) == 0) {   // a picture from the news feeds (news.cpp)
                    if (ID3D11ShaderResourceView* srv = news_texture(op.image.substr(5)))
                        fe_quad(srv, op.d[0], op.d[1], op.d[2], op.d[3], op.s[0], op.s[1], op.s[2], op.s[3], op.tint);
                    break;
                }
                static bool cars_queued = false;
                if (!cars_queued && fe_screen() == FE_GTSCR && hd.active()) {
                    cars_queued = true;
                    hd.prefetch("ui_car_");
                }
                ID3D11ShaderResourceView* srv = hd.active() ? hd.named(("ui_" + op.image).c_str()) : nullptr;
                if (srv) fe_quad(srv, op.d[0], op.d[1], op.d[2], op.d[3], op.s[0], op.s[1], op.s[2], op.s[3], op.tint);
                break;
            }
            case FeOp::VIDEO: {
                if (ID3D11ShaderResourceView* srv = previews.frame(op.image))
                    fe_quad(srv, op.d[0], op.d[1], op.d[2], op.d[3], 0, 0, 1, 1, 0xFFFFFFFF);
                break;
            }
            case FeOp::GAME: {
                struct { float src[4]; int disp[4]; float scale[4]; } c;
                float W = 1024.0f * sx, H = 512.0f * sy;
                c.src[0] = ((float)d.x + op.s[0] * nx) * sx / W; c.src[1] = ((float)d.y + op.s[1] * ny) * sy / H;
                c.src[2] = ((float)d.x + op.s[2] * nx) * sx / W; c.src[3] = ((float)d.y + op.s[3] * ny) * sy / H;
                // the supersampled layer when it holds the shown frame buffer
                bool ss = ss_on && d.x >= ss_wx && d.y >= ss_wy && d.x + d.w <= ss_wx + ss_ww && d.y + d.h <= ss_wy + ss_wh;
                if (ss) {
                    c.src[0] = ((float)d.x + op.s[0] * nx - ss_wx) / ss_ww; c.src[1] = ((float)d.y + op.s[1] * ny - ss_wy) / ss_wh;
                    c.src[2] = ((float)d.x + op.s[2] * nx - ss_wx) / ss_ww; c.src[3] = ((float)d.y + op.s[3] * ny - ss_wy) / ss_wh;
                }
                c.disp[0] = (int)d.x; c.disp[1] = (int)d.y; c.disp[2] = (int)d.w; c.disp[3] = (int)d.h;
                c.scale[0] = (float)sx; c.scale[1] = (float)sy; c.scale[2] = 0; c.scale[3] = 1;
                D3D11_MAPPED_SUBRESOURCE m;
                if (FAILED(ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) break;
                memcpy(m.pData, &c, sizeof c);
                ctx->Unmap(cb, 0);
                D3D11_VIEWPORT vp{op.d[0], op.d[1], op.d[2] - op.d[0], op.d[3] - op.d[1], 0, 1};
                ctx->RSSetViewports(1, &vp);
                D3D11_RECT full{0, 0, out_w, out_h};
                ctx->RSSetScissorRects(1, &full);
                ctx->IASetInputLayout(nullptr);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                ctx->VSSetShader(fsvs, nullptr, 0);
                ctx->PSSetShader(fsps, nullptr, 0);
                ctx->PSSetConstantBuffers(0, 1, &cb);
                ID3D11ShaderResourceView* srvs[2] = {vram_srv, ss ? ss_srv : rt_srv};
                ctx->PSSetShaderResources(0, 2, srvs);
                ctx->PSSetSamplers(0, 1, &samp);
                ctx->OMSetBlendState(blend[BLEND_PREMUL], nullptr, 0xFFFFFFFF);
                ctx->Draw(3, 0);
                ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
                ctx->PSSetShaderResources(0, 2, none);
                break;
            }
            case FeOp::SPRITE: {
                float sx0 = op.s[0] * nx, sy0 = op.s[1] * ny, sx1 = op.s[2] * nx, sy1 = op.s[3] * ny;
                float kx = (op.d[2] - op.d[0]) / std::max(1.0f, sx1 - sx0), ky = (op.d[3] - op.d[1]) / std::max(1.0f, sy1 - sy0);
                float vx = 1024.0f / (float)out_w, vy = 512.0f / (float)out_h;
                // clipped: every sprite over the source rect, cut to the destination
                fe_clip = op.clip;
                if (fe_clip)
                    fe_clip_rc = {std::max(0, (int)std::floor(op.d[0])), std::max(0, (int)std::floor(op.d[1])),
                                  std::min(out_w, (int)std::ceil(op.d[2])), std::min(out_h, (int)std::ceil(op.d[3]))};
                for (const FeSpr& f : fe_spr_shown) {
                    float cx = (f.x0 + f.x1) * 0.5f, cy = (f.y0 + f.y1) * 0.5f;
                    if (op.clip ? (f.x1 <= sx0 || f.x0 >= sx1 || f.y1 <= sy0 || f.y0 >= sy1)
                                : (cx < sx0 || cx > sx1 || cy < sy0 || cy > sy1)) continue;
                    if (op.page >= 0 && (int)((f.v[0].tex & 15) | 0) != op.page) continue;
                    if (op.skip[2] > op.skip[0] && f.x1 - f.x0 <= 40 && f.y1 - f.y0 <= 40 && f.x0 >= op.skip[0] * nx &&
                        f.x0 <= op.skip[2] * nx && f.y0 >= op.skip[1] * ny && f.y0 <= op.skip[3] * ny) continue;
                    HwVtx q[6];
                    for (int i = 0; i < f.n; i++) {
                        q[i] = f.v[i];
                        q[i].x = (op.d[0] + (f.v[i].x - sx0) * kx) * vx;
                        q[i].y = (op.d[1] + (f.v[i].y - sy0) * ky) * vy;
                    }
                    if (f.blend) {
                        for (int i = 0; i < f.n; i++) q[i].tex |= (uint32_t)F_PASS_OPAQUE << 22;
                        fe_draw(q, f.n, nullptr, 0);
                        for (int i = 0; i < f.n; i++) q[i].tex = (q[i].tex & ~((uint32_t)F_PASS_OPAQUE << 22)) | ((uint32_t)F_PASS_SEMI << 22);
                        fe_draw(q, f.n, nullptr, f.blend);
                    } else {
                        fe_draw(q, f.n, nullptr, 0);
                    }
                }
                fe_clip = false;
                break;
            }
            }
        }
    }

    // Push a 2D primitive, then classify it.
    void push_2d(HwVtx* v, int n, const RState& draw, const RState& clip) {
        if (fe_screen() != FE_NONE) { fe_2d(v, n, draw, clip); return; }
        cockpit_under_hud(clip);
        if (n == 3 && hd.active() && !g_cfg.original_game && loading_bar(v, draw)) return;
        if (!draw.semi && n >= 3) {   // an opaque full-screen 2D background replaces the frame
            float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
            for (int i = 1; i < n; i++) {
                x0 = std::min(x0, v[i].x); x1 = std::max(x1, v[i].x);
                y0 = std::min(y0, v[i].y); y1 = std::max(y1, v[i].y);
            }
            float cw = (float)(clip.clip_x1 - clip.clip_x0 + 1), ch = (float)(clip.clip_y1 - clip.clip_y0 + 1);
            if (x1 - x0 >= cw * 0.9f && y1 - y0 >= ch * 0.75f) wipe();
        }
        if (text_glyph_2d(v, n, draw, clip)) return;
        if (gtos_glyph(v, n, draw, clip)) return;
        bar_sides(v, n, draw, clip);
        bool race = frame3d || gte_prims > 30;
        if (menu_hd && g_dma_packet && draw.textured) {
            float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
            for (int i = 1; i < n; i++) {
                x0 = std::min(x0, v[i].x); x1 = std::max(x1, v[i].x);
                y0 = std::min(y0, v[i].y); y1 = std::max(y1, v[i].y);
            }
            HudItem it;
            // outside race frames (the pause menu shows a still of the race) only message words
            bool hit = hud_classify(draw, soft->vram(), x0, y0, x1, y1, it);
            if (hit && it.kind == HUD_WORD && menu_hd) {
                push_word(it, draw, clip, v[0].color, false);
                return;
            }
            if (hit && it.kind != HUD_WORD && false && race) {
                all_prims++;
                // both triangles of a quad give the same item
                if (hud_pending.empty() || !(hud_pending.back() == it)) hud_pending.push_back(it);
                hud_area_w = (float)(clip.clip_x1 - clip.clip_x0 + 1);
                hud_area_h = (float)(clip.clip_y1 - clip.clip_y0 + 1);
                return;
            }
        }
        uint32_t gen = flush_gen, start = (uint32_t)verts.size();
        if (!push_marker(v, n, draw)) push_prim(v, n, draw);
        if (gen != flush_gen || !hud_mode || ws2d() >= 1.0f) return;
        // The rear-view mirror's own draw area (native 105..214 x 14..45): its
        // picture is not squeezed, so its 2D primitives (the black frame lines)
        // stay where the game put them; squeezed about the mirror's centre, the
        // frame's sides landed inside the picture as two black bars.
        if (clip.clip_x1 - clip.clip_x0 < 140 && clip.clip_y1 - clip.clip_y0 < 50) return;
        Cand c{start, (uint32_t)verts.size() - start, (float)clip.clip_x0, (float)(clip.clip_x1 - clip.clip_x0 + 1)};
        if (g_dma_packet) cands.push_back(c);      // inside a display list: decide at its end
        else if (hud_active()) { std::vector<Cand> one{c}; squeeze_hud(one); }   // drawn directly (menus)
    }
    void list_end() override {
        ProfScope ps(11);
        if (hud_active()) squeeze_hud(cands);
        cands.clear();
        if (!hud_pending.empty()) {
            hud_shown.swap(hud_pending);
            hud_at = presents;
        }
        hud_pending.clear();
    }

    // ---- Renderer interface ------------------------------------------------

    void triangle(const RVtx in[3], const RState& s) override {
        { ProfScope ps(10); soft->triangle(in, s); }
        if (!ok) return;
        hd_drawn(s);
        if (s.clip_x1 >= s.clip_x0 && s.clip_y1 >= s.clip_y0)
            mark_dirty(s.clip_x0, s.clip_y0, s.clip_x1 - s.clip_x0 + 1, s.clip_y1 - s.clip_y0 + 1);
        // Sub-pixel positions only for 3D polygons: a 2D vertex that happens
        // to equal some projected point must not pick up its depth.
        bool use_pgxp = g_cfg.pgxp && s.world3d;
        bool precise = use_pgxp && s.persp;
        // GT_SEAMDBG: the 3D area starts magenta, so gaps between polygons show
        static const bool seam_dbg = dev_env("GT_SEAMDBG") != nullptr;
        static uint32_t seam_list = ~0u;
        if (seam_dbg && s.world3d && pgxp_ws_active() && seam_list != g_dma_list_no) {
            seam_list = g_dma_list_no;
            RState ls = s;
            ls.textured = false; ls.semi = false;
            uint32_t col = rgba(255, 0, 255);
            float x0 = (float)s.clip_x0, y0 = (float)s.clip_y0, x1 = (float)s.clip_x1 + 1, y1 = (float)s.clip_y1 + 1;
            HwVtx q[6] = {{x0, y0, 1, col, 0, 0, 0, 0}, {x1, y0, 1, col, 0, 0, 0, 0}, {x0, y1, 1, col, 0, 0, 0, 0},
                          {x1, y0, 1, col, 0, 0, 0, 0}, {x1, y1, 1, col, 0, 0, 0, 0}, {x0, y1, 1, col, 0, 0, 0, 0}};
            push_prim(q, 6, ls);
        }
        HwVtx v[3];
        for (int i = 0; i < 3; i++) {
            const RVtx& r = in[i];
            // Precise XY per vertex: a vertex shared by two triangles must
            // land in the same place in both, or the seam cracks open.
            bool vp = use_pgxp && r.precise;
            v[i].x = vp ? r.fx : (float)r.x;
            v[i].y = vp ? r.fy : (float)r.y;
            v[i].w = precise ? std::max(r.w, 1.0f) : 1.0f;
            v[i].color = s.gouraud ? rgba(r.r, r.g, r.b) : rgba(in[0].r, in[0].g, in[0].b);
            v[i].u = r.u;
            v[i].v = r.v;
            v[i].win = pack_win(s);
            v[i].box = s.uv_u0 | (s.uv_v0 << 8) | (s.uv_u1 << 16) | ((uint32_t)s.uv_v1 << 24);
        }
        // (w stays the view depth: the shader divides by it itself, and the
        // T-junction repair scales its tolerance by it)
        if (sky_prim(v, s)) return;
        if (s.world3d && s.textured && g_dma_packet && (text_glyph_2d(v, 3, s, s, true) || word_3d(v, s))) return;
        if (s.world3d && pad_picture(v, 3, s, in)) return;
        if (s.world3d) {
            gte_prims++;
            if (g_dma_packet) demote_cands();      // earlier 2D primitives in this list are world sprites
            weld_next = true;
            push_prim(v, 3, s);
            weld_next = false;
        } else {
            push_2d(v, 3, s, s);
        }
    }

    void rect(int x, int y, int w, int h, const RVtx& c, const RState& s0, bool fx, bool fy) override {
        soft->rect(x, y, w, h, c, s0, fx, fy);
        if (!ok) return;
        hd_drawn(s0);
        mark_dirty(std::max(x, s0.clip_x0), std::max(y, s0.clip_y0), w, h);
        float u0 = c.u, v0 = c.v;
        float u1 = fx ? u0 + 1 - w : u0 + w;
        float v1 = fy ? v0 + 1 - h : v0 + h;
        // texel rectangle the sprite spans (polygons get it from the GPU front-end)
        RState s = s0;
        s.uv_u0 = (uint8_t)std::clamp((int)std::min(u0, u1), 0, 255);
        s.uv_u1 = (uint8_t)std::clamp((int)std::max(u0, u1), 0, 255);
        s.uv_v0 = (uint8_t)std::clamp((int)std::min(v0, v1), 0, 255);
        s.uv_v1 = (uint8_t)std::clamp((int)std::max(v0, v1), 0, 255);
        if (fx) u0 += 1;
        if (fy) v0 += 1;
        uint32_t col = rgba(c.r, c.g, c.b);
        HwVtx q[6];
        // box: the sprite's texel rectangle, which the shader clamps to (without it
        // every texel collapsed to (0,0) and sprites came out as flat boxes)
        uint32_t box = s.uv_u0 | (s.uv_v0 << 8) | (s.uv_u1 << 16) | ((uint32_t)s.uv_v1 << 24);
        auto mk = [&](float px, float py, float u, float v) { return HwVtx{px, py, 1.0f, col, u, v, 0, pack_win(s), box}; };
        q[0] = mk((float)x, (float)y, u0, v0);
        q[1] = mk((float)(x + w), (float)y, u1, v0);
        q[2] = mk((float)x, (float)(y + h), u0, v1);
        q[3] = q[1];
        q[4] = mk((float)(x + w), (float)(y + h), u1, v1);
        q[5] = q[2];
        push_2d(q, 6, s, s);
    }

    void line(const RVtx& a, const RVtx& b, const RState& s) override {
        soft->line(a, b, s);
        if (!ok) return;
        cockpit_under_hud(s);
        // Interior view: the rear-view mirror's black frame (lines inside its
        // 110x32 draw area) is left out; the cockpit draws a housing round it.
        if (s.clip_x1 - s.clip_x0 < 140 && s.clip_y1 - s.clip_y0 < 50 && gt_interior_active(nullptr)) return;
        float ax = a.x + 0.5f, ay = a.y + 0.5f, bx = b.x + 0.5f, by = b.y + 0.5f;
        float dx = bx - ax, dy = by - ay, len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f) { dx = 1; dy = 0; len = 1; }
        float nx = -dy / len * 0.5f, ny = dx / len * 0.5f;
        uint32_t ca = rgba(a.r, a.g, a.b), cb2 = s.gouraud ? rgba(b.r, b.g, b.b) : ca;
        HwVtx q[6];
        auto mk = [&](float px, float py, uint32_t col) { return HwVtx{px, py, 1.0f, col, 0, 0, 0, 0}; };
        q[0] = mk(ax + nx, ay + ny, ca); q[1] = mk(bx + nx, by + ny, cb2); q[2] = mk(ax - nx, ay - ny, ca);
        q[3] = q[1]; q[4] = mk(bx - nx, by - ny, cb2); q[5] = q[2];
        RState ls = s;
        ls.textured = false;
        if (s.world3d) {
            if (g_dma_packet) demote_cands();
            push_prim(q, 6, ls);
        } else {
            push_2d(q, 6, ls, s);
        }
    }

    void fill(int x, int y, int w, int h, uint32_t c) override {
        soft->fill(x, y, w, h, c);
        if (!ok) return;
        if (covers_display(x, y, w, h) && fe_screen() != FE_NONE) {
            hd.on_overwrite(x, y, w, h);
            mark_dirty(x, y, w, h);
            flush();
            fe_clear(x, y, w, h);
            flush();
            return;
        }
        if (covers_display(x, y, w, h)) wipe();
        hd.on_overwrite(x, y, w, h);
        drop_upload_sides(x, y, w, h);
        mark_dirty(x, y, w, h);
        flush();
        // Clear the scaled rectangle with an untextured quad (no blending).
        RState s;
        s.clip_x0 = x; s.clip_y0 = y; s.clip_x1 = x + w - 1; s.clip_y1 = y + h - 1;
        uint32_t col = rgba((c & 0xFF) & 0xF8, ((c >> 8) & 0xFF) & 0xF8, ((c >> 16) & 0xFF) & 0xF8);
        HwVtx q[6];
        auto mk = [&](float px, float py) { return HwVtx{px, py, 1.0f, col, 0, 0, 0, 0}; };
        q[0] = mk((float)x, (float)y); q[1] = mk((float)(x + w), (float)y); q[2] = mk((float)x, (float)(y + h));
        q[3] = q[1]; q[4] = mk((float)(x + w), (float)(y + h)); q[5] = q[2];
        push_prim(q, 6, s);
        flush();
    }

    void vram_write(int x, int y, int w, int h, const uint16_t* d, bool sm, bool cm) override {
        flush();
        soft->vram_write(x, y, w, h, d, sm, cm);
        if (!ok) return;
        if (covers_display(x, y, w, h)) { wipe(); picture_now = true; }
        mark_dirty(x, y, w, h);
        drop_upload_sides(x, y, w, h);
        hd.on_upload(x, y, w, h, d, soft->vram());
        fe_note_upload(w, h);
        // a picture laid over a 24-bit display (the title screen's items over
        // its movie): drawn from the HD image over the composed display
        for (size_t i = 0; i < hd24.size();)
            if (hd24[i].x < x + w && x < hd24[i].x + hd24[i].w && hd24[i].y < y + h && y < hd24[i].y + hd24[i].h)
                hd24.erase(hd24.begin() + (long)i);
            else i++;
        if (ID3D11ShaderResourceView* img24 = hd.active() ? hd.upload_image(x, y, w, h) : nullptr)
            hd24.push_back({x, y, w, h, img24, g_cpu.cycles / CYCLES_PER_FRAME});
        if (ID3D11ShaderResourceView* img = hd.active() ? hd.upload_image(x, y, w, h) : nullptr) {
            // a full-screen picture with HD artwork: blit that at full resolution
            HwVtx q[6];
            uint32_t tex = (uint32_t)(F_HD | F_RAW) << 22;
            auto mk = [&](float px, float py, float u, float v) { return HwVtx{px, py, 1.0f, 0xFFFFFFFFu, u, v, tex, 0}; };
            float x1 = (float)(x + w), y1 = (float)(y + h);
            q[0] = mk((float)x, (float)y, 0, 0); q[1] = mk(x1, (float)y, 1, 0); q[2] = mk((float)x, y1, 0, 1);
            q[3] = q[1]; q[4] = mk(x1, y1, 1, 1); q[5] = q[2];
            RECT sc{0, 0, 1024 * sx, 512 * sy};
            UploadSides us{x, y, w, h, {}, {}, {}};
            hd.upload_sides(x, y, w, h, us.srv, us.texels);
            edge_black(x, y, w, h, us.edge_black);
            if (us.srv[0] || us.srv[1]) upload_sides.push_back(us);
            push(q, 6, 0, sc, img);
            flush();
            return;
        }
        // Blit the uploaded pixels into the high-res target as well.
        RState s;
        s.clip_x0 = 0; s.clip_y0 = 0; s.clip_x1 = 1023; s.clip_y1 = 511;
        HwVtx q[6];
        auto mk = [&](float px, float py) {
            return HwVtx{px, py, 1.0f, 0xFFFFFFFFu, px, py, (uint32_t)F_BLIT << 22, 0};
        };
        float x1 = (float)std::min(x + w, 1024), y1 = (float)std::min(y + h, 512);
        q[0] = mk((float)x, (float)y); q[1] = mk(x1, (float)y); q[2] = mk((float)x, y1);
        q[3] = q[1]; q[4] = mk(x1, y1); q[5] = q[2];
        RECT sc{0, 0, 1024 * sx, 512 * sy};
        push(q, 6, 0, sc);
        flush();
    }

    void vram_read(int x, int y, int w, int h, uint16_t* out) override { soft->vram_read(x, y, w, h, out); }

    void vram_copy(int sx0, int sy0, int dx, int dy, int w, int h, bool sm, bool cm) override {
        flush();
        soft->vram_copy(sx0, sy0, dx, dy, w, h, sm, cm);
        if (!ok) return;
        if (covers_display(dx, dy, w, h)) wipe();
        hd.on_copy(sx0, sy0, dx, dy, w, h);
        drop_upload_sides(dx, dy, w, h);
        mark_dirty(dx, dy, w, h);
        w = std::min(w, std::min(1024 - sx0, 1024 - dx));
        h = std::min(h, std::min(512 - sy0, 512 - dy));
        if (w <= 0 || h <= 0) return;
        D3D11_BOX box{(UINT)(sx0 * sx), (UINT)(sy0 * sy), 0, (UINT)((sx0 + w) * sx), (UINT)((sy0 + h) * sy), 1};
        ctx->CopySubresourceRegion(tmp_tex, 0, (UINT)(sx0 * sx), (UINT)(sy0 * sy), 0, rt_tex, 0, &box);
        ctx->CopySubresourceRegion(rt_tex, 0, (UINT)(dx * sx), (UINT)(dy * sy), 0, tmp_tex, 0, &box);
        if (ss_on) ss_copy(sx0, sy0, dx, dy, w, h);
    }

    // The Options screen changed a video setting (options_pages.cpp): read them again.
    void reload_settings() {
        hud_mode = config_int("video.hud", 2);
        bool want_hud = config_int("video.hud_style", 1) == 1;
        if (want_hud && !overlay_ok && ok) overlay_ok = overlay.init(dev);
        hud_hd = overlay_ok && want_hud;
        if (hud_hd && !race_font_ok) race_font_ok = race_font.init(dev, 1);
        g_gt_hud_on = hud_hd;
        g_gt_hud_edges = g_cfg.widescreen && hud_mode == 2;
        int ss = std::clamp(config_int("video.menu_ssaa", 2), 0, 4);
        if (ss != ss_ssaa) {
            ss_release();
            ss_ssaa = ss;
        }
    }
    void present(const DisplayInfo& d) override {
        if (g_settings_changed) { g_settings_changed = false; reload_settings(); }
        soft->present(d);
        presents++;
        if (const char* e = dev_env("GT_VRAMDUMP"))
            if (g_cpu.cycles / CYCLES_PER_FRAME == strtoull(e, nullptr, 10)) soft_dump_bmp("vram_win.bmp", true);
        { static int fc; if ((++fc % 300) == 0) { LOG(LOG_GPU, "frame %d: gte prims %d", fc, gte_prims); if (g_log_mask & LOG_GPU) gte_stats_dump(); } }
        // Games below 60 fps present unchanged frames; only frames that drew
        // something count, and 2D needs a sustained run before switching.
        // A frame that only draws a few 2D primitives over the previous image
        // (loading progress bar, pause menu) keeps the 3D presentation and
        // the side strips that belong to that image.
        note_display(d);
        bool is3d = gte_prims > 30;
        cap_new = all_prims > 0 && is3d;
        if (all_prims > 0) {
            if (is3d) { frame3d = true; flat_frames = 0; wiped = false; img_ws = (float)pgxp_ws_scale(); }
            else if (wiped && (picture_now || ++flat_frames > 20)) frame3d = false;
            if (is3d || wiped_now || !side_pending.empty() || !frame3d) side_shown.swap(side_pending);
            mglyph_shown.swap(mglyph_pending);
            fe_spr_shown.swap(fe_spr_pending);
            fe_frame_done();
        }
        else if (picture_now && !is3d) frame3d = false;
        side_pending.clear();
        mglyph_pending.clear();
        fe_spr_pending.clear();
        wiped_now = picture_now = false;
        if (all_prims > 0) pad_frame_end();
        frame_prims = all_prims;
        gte_prims = all_prims = 0;
        last_d = d;
        have_last = true;
        compose(d);
    }

    // Present the last frame again (paused in-game menu): no emulation ran.
    DisplayInfo last_d{};
    bool have_last = false;
    void present_again() {
        if (have_last) compose(last_d, true);
    }

    void compose(const DisplayInfo& d, bool again = false) {
        if (!ok) return;
        ProfScope prof(2);
        // A course's HD sky and hill panels are decoded in the background as
        // soon as GTMAIN names the course (during its loading screen) and
        // become textures here a few per frame, before the race needs them.
        if (skies_ok) {
            // (the name must hold for 30 frames: GTMAIN starts with the last course's index)
            static std::string prefetched, seen;
            static int steady = 0;
            const char* stem = gt_sky_course_stem();
            std::string now = stem ? stem : "";
            steady = now == seen ? steady + 1 : 0;
            seen = now;
            if (stem && steady >= 30 && prefetched != stem) {
                prefetched = stem;
                if (g_cfg.hd_sky) skies.prefetch(stem);
                if (g_cfg.hd_hills) skies.prefetch("hill_" + std::string(stem + 4) + "_");
            }
            skies.pump();
        }
        hd.pump();   // prefetched front-end pictures (the car pictures)
        // GT_HDDUMP: front-end and results artwork only, not track textures
        // (g_in_race stays set on the results screens until the next race loads)
        hd.set_dump_window(!g_in_race || gameplay_front_end());
        flush();
        if (!again) ss_update(d);
        if (d.depth24 && !dirty.empty()) upload_dirty();
        float clear[4] = {0, 0, 0, 1};
        ctx->OMSetRenderTargets(1, &bb_rtv, nullptr);
        ctx->ClearRenderTargetView(bb_rtv, clear);
        // (the hold screen between the title and GT mode also covers a frozen
        // 24-bit frame and the blanked display between the two programs)
        // (and the licence briefing held after Back while GTMAIN blanks the display to leave)
        // (and GTMAIN loading with the display blanked)
        if (((d.enabled && d.w && d.h && (!d.depth24 || fe_screen() == FE_TITLE)) || fe_screen() == FE_HOLD || fe_screen() == FE_LOADING || fe_screen() == FE_FADE ||
             (fe_screen() == FE_GTBRIEF && gt_brief_holding())) &&
            fe_compose(d)) {
            // a redrawn front-end screen (front_end.h)
        } else if (d.enabled && d.w && d.h && fe_gate_hides_game(d.depth24, frame3d)) {
            // Enhanced Mode: the game's own menus are never shown (front_end.h)
            fe_gate_compose(d);
        } else if (d.enabled && d.w && d.h) {
            // Fit the display into the window at the configured aspect.
            // Only gameplay is 16:9; menus (2D or with 3D models) and loading
            // screens are shown at 4:3, HD side strips fill the bars.
            bool wide = g_cfg.widescreen && frame3d && img_ws < 1.0f;
            float aspect = wide ? 16.0f / 9.0f : 4.0f / 3.0f;
            float vw = (float)out_w, vh = (float)out_h;
            if (vw / vh > aspect) vw = vh * aspect; else vh = vw / aspect;
            D3D11_VIEWPORT vp{((float)out_w - vw) * 0.5f, ((float)out_h - vh) * 0.5f, vw, vh, 0, 1};
            ctx->RSSetViewports(1, &vp);
            pic_w = vw, pic_h = vh;
            D3D11_RECT full{0, 0, out_w, out_h};
            ctx->RSSetScissorRects(1, &full);
            struct { float src[4]; int disp[4]; float scale[4]; } c;
            float W = 1024.0f * sx, H = 512.0f * sy;
            c.src[0] = d.x * sx / W; c.src[1] = d.y * sy / H;
            c.src[2] = (d.x + d.w) * sx / W; c.src[3] = (d.y + d.h) * sy / H;
            c.disp[0] = (int)d.x; c.disp[1] = (int)d.y; c.disp[2] = (int)d.w; c.disp[3] = (int)d.h;
            c.scale[0] = (float)sx; c.scale[1] = (float)sy; c.scale[2] = d.depth24 ? 1.0f : 0.0f; c.scale[3] = 0;
            D3D11_MAPPED_SUBRESOURCE m;
            ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
            memcpy(m.pData, &c, sizeof c);
            ctx->Unmap(cb, 0);
            ctx->IASetInputLayout(nullptr);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(fsvs, nullptr, 0);
            ctx->PSSetShader(fsps, nullptr, 0);
            ctx->PSSetConstantBuffers(0, 1, &cb);
            ID3D11ShaderResourceView* srvs[2] = {vram_srv, rt_srv};
            ctx->PSSetShaderResources(0, 2, srvs);
            ctx->PSSetSamplers(0, 1, &samp);
            ctx->OMSetBlendState(blend[0], nullptr, 0xFFFFFFFF);
            ctx->Draw(3, 0);
            ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
            ctx->PSSetShaderResources(0, 2, none);
            if (!d.depth24) draw_sides(vp, wide ? img_ws : 1.0f, d);
            else draw_hd24(vp, d);
            if (!again && cap_new && !d.depth24 && frame3d) capture_frame(vp);
            if (!d.depth24 && !frame3d) draw_menu_glyphs(vp, d);
            // Interior view (gt_controls.cpp): the car's interior around the
            // picture, under the HUD.
            float steer = 0;
            if (!d.depth24 && frame3d && gt_interior_active(&steer) && presents - cockpit_rt_at > 2) {
                cockpit_items.clear();
                if (gt_interior_looking_back()) build_rear_window(cockpit_items, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, gt_player_race_car());
                else build_cockpit(cockpit_items, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, steer, gt_car_telemetry());
                D3D11_RECT full2{0, 0, out_w, out_h};
                ctx->RSSetScissorRects(1, &full2);
                overlay.draw_ui(ctx, cockpit_items, out_w, out_h);
            }
            // The HUD of the last display list (30 fps games present each
            // frame twice); dropped once the game stops drawing it.
            // HD race HUD (gt_hud.cpp): the game's HUD elements captured in the last game frame.
            if (hud_hd && !d.depth24 && frame3d) {
                gt_hud_items.clear();
                HudOverlay& hf = race_font_ok ? race_font : overlay;
                if (gt_hud_build(gt_hud_items, hf, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, wide ? hud_mode : 1)) {
                    D3D11_RECT full2{0, 0, out_w, out_h};
                    ctx->RSSetScissorRects(1, &full2);
                    hf.draw_ui(ctx, gt_hud_items, out_w, out_h);
                }
            }
        }
        if (!g_ui.empty()) {
            D3D11_RECT full{0, 0, out_w, out_h};
            ctx->RSSetScissorRects(1, &full);
            overlay.draw_ui(ctx, g_ui, out_w, out_h);
        }
        if (!again) record_frame();
        if (!g_gameshot_path.empty()) {
            gameshot(d, g_gameshot_path);
            g_gameshot_path.clear();
        }
        if (g_capture_next) {
            capture(g_capture_path);
            g_capture_next = false;
            if (g_capture_path.rfind("shot_", 0) == 0) {   // --shots: native-resolution reference too
                soft_dump_bmp(("native_" + g_capture_path.substr(5)).c_str(), false);
            }
        }
        swap->Present(0, 0);
    }

    // ---- cockpit under the game's own HUD -----------------------------------
    // With the game's own HUD (Preservation+, or hud_style 0) its sprites are
    // part of the picture, so a cockpit drawn over the picture at present
    // covered them. Instead, at the race frame's first HUD primitive (GT links
    // the HUD last, in the front ordering-table entry) the cockpit is drawn
    // into the picture itself, laid out at the output size and scaled into the
    // drawing area, and the HUD then draws over it.
    float pic_w = 0, pic_h = 0;          // the output picture of the last compose
    uint64_t cockpit_rt_at = ~0ull >> 1;  // presents when the cockpit last went into the picture
    uint32_t cockpit_rt_list = ~0u;
    void cockpit_under_hud(const RState& s) {
        if (hud_hd || !frame3d || !g_dma_packet || cockpit_rt_list == g_dma_list_no || pic_w <= 0) return;
        if (!gt_hud_screen_packet(g_dma_packet)) return;
        float steer = 0;
        if (!gt_interior_active(&steer)) return;
        cockpit_rt_list = g_dma_list_no;
        float rx = s.clip_x0 * (float)sx, ry = s.clip_y0 * (float)sy;
        float rw = (s.clip_x1 - s.clip_x0 + 1) * (float)sx, rh = (s.clip_y1 - s.clip_y0 + 1) * (float)sy;
        if (rw < 64 || rh < 64) return;
        demote_cands();   // what came before the HUD is the 3D picture's
        flush();
        float kx = rw / pic_w, ky = rh / pic_h;
        cockpit_items.clear();
        if (gt_interior_looking_back()) build_rear_window(cockpit_items, rx / kx, ry / ky, pic_w, pic_h, gt_player_race_car());
        else build_cockpit(cockpit_items, rx / kx, ry / ky, pic_w, pic_h, steer, gt_car_telemetry());
        ctx->OMSetRenderTargets(1, &rt_rtv, nullptr);
        D3D11_RECT area{(LONG)rx, (LONG)ry, (LONG)(rx + rw), (LONG)(ry + rh)};
        ctx->RSSetScissorRects(1, &area);
        overlay.draw_ui(ctx, cockpit_items, (int)std::lround(1024.0f * sx / kx), (int)std::lround(512.0f * sy / ky), kx, ky, true);
        bind_draw_state();
        cockpit_rt_at = presents;
    }

    // ---- cockpit for the interior view -------------------------------------
    //
    // A dark car interior seen from the driver's seat (left-hand drive), in
    // viewport units (u across, v down, 0..1 of the picture): the headliner
    // with a folded sun visor over a windshield that is only about a third
    // of the picture tall; a thick A-pillar close on the left with the side
    // window, belt line and door mirror beyond it; the glass running to the
    // right edge (the far pillar is out of view); the cowl and dashboard
    // with a defroster slot and an instrument binnacle whose rev counter and
    // speedometer follow the car; and the top of the steering wheel rim,
    // turned with the steering (its spokes come into view on full lock).
    std::vector<UiItem> cockpit_items;
    static uint32_t grey(int v, int a = 255) { return (uint32_t)v | ((uint32_t)v << 8) | ((uint32_t)v << 16) | ((uint32_t)a << 24); }
    static uint32_t rgb(int r, int g, int b, int a = 255) { return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24); }
    static void quad(std::vector<UiItem>& out, float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy,
                     uint32_t c0, uint32_t c1, float feather) {
        UiItem it;
        it.kind = UiItem::QUAD;
        it.pts = {ax, ay, bx, by, cx, cy, dx, dy};
        it.c0 = c0; it.c1 = c1; it.outline = feather;
        out.push_back(it);
    }
    // anti-aliased polyline (output px)
    static void line(std::vector<UiItem>& out, const std::vector<float>& pts, float width, uint32_t c, float feather, bool closed = false) {
        UiItem it;
        it.kind = UiItem::STROKE;
        it.pts = pts;
        it.align = closed ? 1 : -1;
        it.r = width; it.c0 = c; it.c1 = c & 0x00FFFFFFu; it.outline = feather;
        out.push_back(it);
    }
    // A race car's wheel: a flat-topped, flat-bottomed rim with two grips, a
    // carbon centre plate with shift lights along its top and a gear display,
    // a yellow marker at 12 o'clock; turned by `ang` about (cx, cy).
    static void racing_wheel(std::vector<UiItem>& out, float cx, float cy, float H, float f, float ang, const CarTelemetry& tel) {
        float R = 0.25f * H, ca = std::cos(ang), sa = std::sin(ang);
        auto P = [&](float x, float y, std::vector<float>& v) {   // wheel units (R = 1, y down) -> output px
            v.push_back(cx + (x * ca - y * sa) * R);
            v.push_back(cy + (x * sa + y * ca) * R);
        };
        const float top = -0.60f, bot = 0.52f, half = 1.0f, flat = 0.55f;
        // rim outline: flat top, rounded shoulders, straight grips, flat bottom
        std::vector<float> rim;
        for (int i = 0; i <= 12; i++) P(-flat + 2 * flat * i / 12, top, rim);
        for (int i = 1; i <= 10; i++) {   // top right shoulder
            float a = -1.5708f + 1.5708f * i / 10;
            P(flat + (half - flat) * std::cos(a), top + (-0.18f - top) * (1 + std::sin(a)), rim);
        }
        for (int i = 1; i <= 8; i++) P(half - 0.04f * std::sin(3.1416f * i / 8), -0.18f + 0.48f * i / 8, rim);
        for (int i = 1; i <= 10; i++) {   // bottom right
            float a = 1.5708f * i / 10;
            P(0.42f + (half - 0.42f) * std::cos(a), 0.30f + (bot - 0.30f) * std::sin(a), rim);
        }
        for (int i = 1; i < 12; i++) P(0.42f - 0.84f * i / 12, bot, rim);
        for (int i = 0; i <= 10; i++) {   // bottom left
            float a = 1.5708f + 1.5708f * i / 10;
            P(-0.42f + (half - 0.42f) * std::cos(a), 0.30f + (bot - 0.30f) * std::sin(a), rim);
        }
        for (int i = 1; i <= 8; i++) P(-half + 0.04f * std::sin(3.1416f * i / 8), 0.30f - 0.48f * i / 8, rim);
        for (int i = 1; i < 10; i++) {   // top left shoulder
            float a = 3.1416f + 1.5708f * i / 10;
            P(-flat + (half - flat) * std::cos(a), top + (-0.18f - top) * (1 + std::sin(a)), rim);
        }
        // centre plate (convex): a fan of quads from its middle
        std::vector<float> plate;
        const float pl[][2] = {{-0.78f, -0.36f}, {0.78f, -0.36f}, {0.86f, -0.10f}, {0.80f, 0.24f}, {0.36f, 0.44f},
                               {-0.36f, 0.44f}, {-0.80f, 0.24f}, {-0.86f, -0.10f}};
        for (auto& q : pl) P(q[0], q[1], plate);
        std::vector<float> mid;
        P(0, 0.02f, mid);
        size_t n = plate.size() / 2;
        for (size_t i = 0; i < n; i++) {
            size_t j = (i + 1) % n;
            quad(out, mid[0], mid[1], mid[0], mid[1], plate[2 * i], plate[2 * i + 1], plate[2 * j], plate[2 * j + 1], grey(30), grey(14), 0);
        }
        line(out, plate, 0.006f * H, grey(46, 200), f, true);
        // spokes from the plate into the grips
        for (float side : {-1.0f, 1.0f}) {
            std::vector<float> s;
            P(side * 0.84f, -0.26f, s); P(side * 0.98f, -0.20f, s); P(side * 0.98f, 0.16f, s); P(side * 0.82f, 0.18f, s);
            quad(out, s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7], grey(24), grey(12), f);
        }
        // the rim: suede, lit along its top
        float w = 0.040f * H;
        line(out, rim, w, grey(16), f, true);
        std::vector<float> hi;
        for (int i = 0; i <= 12; i++) P(-flat + 2 * flat * i / 12, top - 0.035f, hi);
        line(out, hi, w * 0.22f, grey(58, 150), w * 0.2f);
        // grips: a darker, thicker band on each side
        for (float side : {-1.0f, 1.0f}) {
            std::vector<float> g;
            for (int i = 0; i <= 8; i++) P(side * (half - 0.04f * std::sin(3.1416f * i / 8)), -0.16f + 0.44f * i / 8, g);
            line(out, g, w * 1.15f, grey(10), f);
        }
        // 12 o'clock marker
        {
            std::vector<float> m;
            P(-0.06f, top, m); P(0.06f, top, m);
            line(out, m, w * 1.02f, rgb(255, 196, 0), f);
        }
        // shift lights: green, yellow, red; all blink blue at the limit
        float lim = tel.redline > 0 ? tel.redline : tel.full;
        float frac = lim > 0 ? std::clamp((tel.rpm - lim * 0.72f) / (lim * 0.28f), 0.0f, 1.05f) : 0;
        static int blink = 0;
        blink++;
        for (int i = 0; i < 10; i++) {
            float x = -0.54f + 1.08f * i / 9;
            std::vector<float> c;
            P(x, -0.30f, c);
            bool on = frac * 10 > i + 0.5f;
            uint32_t col = i < 4 ? rgb(40, 230, 70) : i < 7 ? rgb(255, 200, 20) : rgb(255, 40, 30);
            if (frac >= 1.0f) col = (blink / 3) & 1 ? rgb(60, 120, 255) : grey(30);
            UiItem d;
            d.kind = UiItem::DISC;
            d.x0 = c[0]; d.y0 = c[1]; d.r = 0.011f * H;
            d.c0 = d.c1 = on || frac >= 1.0f ? col : grey(40);
            out.push_back(d);
        }
        // a plain rotary dial in the middle of the plate (no gear counter: the HUD shows the gear)
        {
            std::vector<float> c;
            P(0, -0.05f, c);
            UiItem d;
            d.kind = UiItem::DISC;
            d.x0 = c[0]; d.y0 = c[1]; d.r = 0.028f * H;
            d.c0 = grey(48); d.c1 = grey(12);
            out.push_back(d);
            std::vector<float> m;
            P(0, -0.05f, m); P(0, -0.05f - 0.09f, m);
            line(out, m, 0.005f * H, grey(150), f);
        }
        // two buttons each side of the dial
        for (float side : {-1.0f, 1.0f})
            for (int k = 0; k < 2; k++) {
                std::vector<float> c;
                P(side * (0.36f + 0.18f * k), 0.10f, c);
                UiItem d;
                d.kind = UiItem::DISC;
                d.x0 = c[0]; d.y0 = c[1]; d.r = 0.016f * H;
                d.c0 = k ? rgb(200, 30, 30) : rgb(30, 90, 200); d.c1 = grey(10);
                out.push_back(d);
            }
    }
    // Looking back in the interior view (the game turns the camera round): the
    // car's rear seen from the middle of the car, through the rear window: the
    // headliner and roof over it, the C-pillars at both sides, the parcel shelf
    // with the rear seat's headrests in front of it, faint heater lines on the
    // glass; a race car has a bare shell and its roll cage instead of the seats.
    void build_rear_window(std::vector<UiItem>& out, float X, float Y, float W, float H, bool race) {
        auto px = [&](float u) { return X + u * W; };
        auto py = [&](float v) { return Y + v * H; };
        float f = std::max(1.0f, H / 1080.0f);
        auto sq = [](float u) { float t = (u - 0.5f) / 0.5f; return t * t; };
        auto top = [&](float u) { return 0.215f + 0.06f * sq(u); };     // the roof's edge over the glass
        auto bot = [&](float u) { return 0.665f - 0.025f * sq(u); };    // the parcel shelf's edge
        auto pil = [&](float v, bool right) {                          // the C-pillar's inner edge at v
            float t = std::clamp((v - 0.2f) / 0.5f, 0.0f, 1.0f);
            float u = 0.155f - 0.075f * t;
            return right ? 1.0f - u : u;
        };
        const int N = 48;
        // headliner, down to the roof's edge
        for (int i = 0; i < N; i++) {
            float a = (float)i / N, b = (float)(i + 1) / N;
            quad(out, px(a), py(0), px(b), py(0), px(b), py(top(b)), px(a), py(top(a)), grey(8), grey(22), 0);
        }
        {
            std::vector<float> e;
            for (int i = 0; i <= N; i++) { float u = (float)i / N; e.push_back(px(u)); e.push_back(py(top(u))); }
            line(out, e, 0.0035f * H, grey(30), f);
        }
        // high-level brake light on the headliner's edge
        float bl = 0.06f;
        quad(out, px(0.5f - bl), py(top(0.5f) - 0.022f), px(0.5f + bl), py(top(0.5f) - 0.022f), px(0.5f + bl), py(top(0.5f) - 0.004f),
             px(0.5f - bl), py(top(0.5f) - 0.004f), rgb(70, 8, 8), rgb(40, 4, 4), f);
        // parcel shelf, then the rear seat back below it
        for (int i = 0; i < N; i++) {
            float a = (float)i / N, b = (float)(i + 1) / N;
            quad(out, px(a), py(bot(a)), px(b), py(bot(b)), px(b), py(0.80f), px(a), py(0.80f), grey(24), grey(14), 0);
            quad(out, px(a), py(0.80f), px(b), py(0.80f), px(b), py(1.0f), px(a), py(1.0f), race ? grey(30) : grey(16),
                 race ? grey(18) : grey(8), 0);
        }
        {
            std::vector<float> e;
            for (int i = 0; i <= N; i++) { float u = (float)i / N; e.push_back(px(u)); e.push_back(py(bot(u))); }
            line(out, e, 0.003f * H, grey(34), f);
        }
        // C-pillars: from the edge of the picture in to their inner edge, roof to shelf
        for (bool right : {false, true}) {
            const int M = 24;
            for (int i = 0; i < M; i++) {
                float va = 0.0f + 0.9f * i / M, vb = 0.0f + 0.9f * (i + 1) / M;
                float ea = right ? 1.0f : 0.0f;
                float ia = pil(va, right), ib = pil(vb, right);
                quad(out, px(ea), py(va), px(ia), py(va), px(ib), py(vb), px(ea), py(vb), grey(14 + i / 3), grey(14 + (i + 1) / 3), 0);
            }
            std::vector<float> e;
            for (int i = 0; i <= 24; i++) { float v = 0.9f * i / 24; e.push_back(px(pil(v, right))); e.push_back(py(v)); }
            line(out, e, 0.004f * H, grey(36), f);
        }
        // heater lines across the glass
        for (int k = 1; k <= 7; k++) {
            float v0 = top(0.5f) + 0.02f, v1 = bot(0.5f) - 0.03f, v = v0 + (v1 - v0) * k / 8.0f;
            std::vector<float> e = {px(pil(v, false) + 0.02f), py(v), px(pil(v, true) - 0.02f), py(v)};
            line(out, e, 0.0016f * H, rgb(120, 80, 60, 70), f);
        }
        if (!race) {
            // two headrests standing up in front of the shelf
            for (float cu : {0.31f, 0.69f}) {
                float hw = 0.075f, v0 = 0.62f, v1 = 0.84f, r = 0.03f;
                std::vector<float> o;
                for (int i = 0; i <= 8; i++) {   // rounded top
                    float a = 3.1416f + 1.5708f * i / 8;
                    o.push_back(px(cu - hw + r + r * std::cos(a) * H / W)); o.push_back(py(v0 + r + r * std::sin(a)));
                }
                for (int i = 0; i <= 8; i++) {
                    float a = -1.5708f + 1.5708f * i / 8;
                    o.push_back(px(cu + hw - r + r * std::cos(a) * H / W)); o.push_back(py(v0 + r + r * std::sin(a)));
                }
                // fill as a fan of quads down to the bottom
                for (size_t i = 0; i + 3 < o.size(); i += 2)
                    quad(out, o[i], o[i + 1], o[i + 2], o[i + 3], o[i + 2], py(v1), o[i], py(v1), grey(30), grey(14), 0);
                line(out, o, 0.003f * H, grey(40), f);
                // the posts into the seat back
                for (float s : {-0.03f, 0.03f})
                    quad(out, px(cu + s - 0.004f), py(v1), px(cu + s + 0.004f), py(v1), px(cu + s + 0.004f), py(0.86f), px(cu + s - 0.004f),
                         py(0.86f), grey(60), grey(40), 0);
            }
        } else {
            // the roll cage: the main hoop just inside the pillars, its top bar under the roof, a diagonal
            float tw = 0.018f * H;
            std::vector<float> hoop = {px(0.17f), py(1.0f), px(0.19f), py(top(0.19f) + 0.03f), px(0.81f), py(top(0.81f) + 0.03f), px(0.83f), py(1.0f)};
            line(out, hoop, tw, grey(52), f);
            std::vector<float> diag = {px(0.19f), py(top(0.19f) + 0.04f), px(0.82f), py(0.92f)};
            line(out, diag, tw * 0.85f, grey(46), f);
            std::vector<float> hi = {px(0.19f) - tw * 0.2f, py(1.0f), px(0.205f) - tw * 0.2f, py(top(0.19f) + 0.05f)};
            line(out, hi, tw * 0.25f, grey(110, 160), f);
        }
    }

    // Mirror items [from, to) left to right about x = axis (a right-hand drive
    // interior from the left-hand drive drawing). Quads keep their colour pairs
    // (corners 0,1 and 2,3) with the winding put back; strokes run backwards.
    static void mirror_items(std::vector<UiItem>& out, size_t from, size_t to, float axis) {
        auto m = [&](float x) { return 2.0f * axis - x; };
        for (size_t i = from; i < to; i++) {
            UiItem& it = out[i];
            it.x0 = m(it.x0);
            it.x1 = m(it.x1);
            if (it.kind == UiItem::RECT || it.kind == UiItem::RRECT) std::swap(it.x0, it.x1);
            for (size_t k = 0; k < it.pts.size(); k += 2) it.pts[k] = m(it.pts[k]);
            if (it.kind == UiItem::QUAD || it.kind == UiItem::MESH) {
                for (size_t q = 0; q + 8 <= it.pts.size(); q += 8) {
                    float* p = &it.pts[q];
                    std::swap(p[0], p[2]); std::swap(p[1], p[3]);
                    std::swap(p[4], p[6]); std::swap(p[5], p[7]);
                }
            } else if (it.kind == UiItem::STROKE) {
                size_t n = it.pts.size() / 2;
                for (size_t a = 0, b = n ? n - 1 : 0; a < b; a++, b--) {
                    std::swap(it.pts[2 * a], it.pts[2 * b]);
                    std::swap(it.pts[2 * a + 1], it.pts[2 * b + 1]);
                }
            }
        }
    }

    void build_cockpit(std::vector<UiItem>& out, float X, float Y, float W, float H, float steer, const CarTelemetry& tel) {
        // Drawn as a left-hand drive car; right-hand drive (Japanese, British
        // makers) mirrors all but the centred binnacle and steering wheel.
        const bool rhd = !gt_player_lhd();
        const size_t first = out.size();
        size_t gauges0 = first, gauges1 = first;
        auto px = [&](float u) { return X + u * W; };
        auto py = [&](float v) { return Y + v * H; };
        float f = std::max(1.0f, H / 1080.0f);   // one 1080p pixel
        auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
        // A region between two curves of u, as vertical strips (top colour
        // c0, bottom c1), with its top edge anti-aliased.
        auto band = [&](float u0, float u1, const std::function<float(float)>& top, const std::function<float(float)>& bot,
                        uint32_t c0, uint32_t c1, int n, bool aa_top = true) {
            std::vector<float> edge;
            for (int i = 0; i < n; i++) {
                float a = lerp(u0, u1, (float)i / n), b = lerp(u0, u1, (float)(i + 1) / n);
                quad(out, px(a), py(top(a)), px(b), py(top(b)), px(b), py(bot(b)), px(a), py(bot(a)), c0, c1, 0);
            }
            if (!aa_top) return;
            for (int i = 0; i <= n; i++) {
                float a = lerp(u0, u1, (float)i / n);
                edge.push_back(px(a));
                edge.push_back(py(top(a)));
            }
            line(out, edge, 0.8f * f, c0, 1.2f * f);
        };
        auto curve = [&](float u0, float u1, const std::function<float(float)>& v, int n) {
            std::vector<float> p;
            for (int i = 0; i <= n; i++) {
                float u = lerp(u0, u1, (float)i / n);
                p.push_back(px(u));
                p.push_back(py(v(u)));
            }
            return p;
        };

        // ---- the outline of the glass
        // windshield header: bows down a little in the middle
        auto header = [](float u) { float t = (u - 0.58f) / 0.36f; return 0.305f - 0.028f * t * t; };
        // cowl (the windshield's base): falls away a little to the sides
        auto cowl = [](float u) { float t = (u - 0.6f) / 0.4f; return 0.655f + 0.016f * t * t; };
        // left A-pillar (near): outer and inner edges, top (v at the header) to bottom (at the cowl)
        const float LP_OT = 0.085f, LP_IT = 0.178f, LP_OB = 0.195f, LP_IB = 0.262f;
        // (the far pillar is off the right edge: the glass runs to the picture's edge)
        float lp_top = header(LP_IT);
        float lp_bot = cowl(LP_IB) + 0.008f;
        // side windows: roof line above, belt line (top of the door) below
        auto roof_l = [&](float u) { return lerp(0.115f, lp_top - 0.012f, u / LP_OT); };
        auto belt_l = [&](float u) { return lerp(0.745f, lp_bot + 0.01f, u / LP_OB); };

        // ---- headliner, down to the roof lines and the header
        auto liner_bot = [&](float u) {
            if (u <= LP_OT) return roof_l(u);
            if (u <= LP_IT) return lerp(roof_l(LP_OT), header(LP_IT), (u - LP_OT) / (LP_IT - LP_OT));
            return header(u);
        };
        // The game's rear-view mirror (a picture at native x 105..214,
        // y 14..45 in the 320x240 display, at either aspect; its black frame
        // lines are dropped in line()) hangs from the headliner: it is left
        // uncovered, in a housing.
        const float MU0 = 105.0f / 320, MU1 = 215.0f / 320, MV0 = 14.0f / 240, MV1 = 46.0f / 240;
        {
            std::vector<float> us;
            for (int i = 0; i <= 64; i++) us.push_back((float)i / 64);
            us.push_back(MU0); us.push_back(MU1);
            std::sort(us.begin(), us.end());
            auto shade = [&](float v, float vb) { return grey((int)std::lround(lerp(9.0f, 24.0f, std::clamp(v / vb, 0.0f, 1.0f)))); };
            for (size_t i = 0; i + 1 < us.size(); i++) {
                float a = us[i], b = us[i + 1];
                if (b - a < 1e-6f) continue;
                float va = liner_bot(a), vb = liner_bot(b);
                if (a >= MU0 && b <= MU1) {   // above and below the mirror
                    quad(out, px(a), py(0), px(b), py(0), px(b), py(MV0), px(a), py(MV0), grey(9), shade(MV0, va), 0);
                    quad(out, px(a), py(MV1), px(b), py(MV1), px(b), py(vb), px(a), py(va), shade(MV1, va), grey(24), 0);
                } else {
                    quad(out, px(a), py(0), px(b), py(0), px(b), py(vb), px(a), py(va), grey(9), grey(24), 0);
                }
            }
            line(out, curve(0, 1, liner_bot, 96), 0.8f * f, grey(24), 1.2f * f);
            // mirror housing: a rounded dark frame round the picture, on a short stalk
            float hx0 = px(MU0) - 0.003f * H, hx1 = px(MU1) + 0.003f * H, hy0 = py(MV0) - 0.003f * H, hy1 = py(MV1) + 0.003f * H;
            float sx = px((MU0 + MU1) * 0.5f);
            quad(out, sx - 0.012f * H, py(0), sx + 0.012f * H, py(0), sx + 0.009f * H, hy0, sx - 0.009f * H, hy0, grey(20), grey(14), f);
            float hr = 0.008f * H;
            std::vector<float> fr = {hx0 + hr, hy0, hx1 - hr, hy0, hx1, hy0 + hr, hx1, hy1 - hr, hx1 - hr, hy1, hx0 + hr, hy1, hx0, hy1 - hr, hx0, hy0 + hr};
            line(out, fr, 0.011f * H, grey(13), 1.2f * f, true);
            line(out, {hx0 + hr, hy1 + 0.003f * H, hx1 - hr, hy1 + 0.003f * H}, 1.2f * f, grey(48, 120), 1.4f * f);
        }
        // rubber seal and a faint highlight on the header trim
        line(out, curve(LP_IT - 0.01f, 1.0f, [&](float u) { return header(u) - 0.004f; }, 64), 0.008f * H, grey(5), 1.5f * f);
        line(out, curve(LP_IT + 0.02f, 0.98f, [&](float u) { return header(u) - 0.017f; }, 64), 1.6f * f, grey(52, 120), 2.0f * f);
        // sun visor, folded up on the driver's side
        {
            float u0 = 0.31f, u1 = 0.535f;
            auto vt = [&](float u) { return header(u) - 0.085f + 0.012f * std::pow(std::abs((u - 0.42f) / 0.12f), 3.0f) * 0.3f; };
            auto vb = [&](float u) { return header(u) - 0.024f; };
            band(u0, u1, vt, vb, grey(30), grey(17), 24);
            // rounded ends
            for (float e : {u0, u1}) {
                UiItem d;
                d.kind = UiItem::DOT;
                d.x0 = px(e); d.y0 = py((vt(e) + vb(e)) * 0.5f);
                d.r = (vb(e) - vt(e)) * 0.5f * H; d.c0 = grey(23); d.c1 = grey(23, 0); d.outline = 1.2f * f;
                out.push_back(d);
            }
            line(out, curve(u0 + 0.01f, u1 - 0.01f, [&](float u) { return vt(u) + 0.006f; }, 24), 1.4f * f, grey(60, 110), 1.5f * f);
            // hinge clip
            quad(out, px(u1 - 0.004f), py(vb(u1) - 0.002f), px(u1 + 0.014f), py(vb(u1) - 0.002f), px(u1 + 0.014f), py(vb(u1) + 0.014f),
                 px(u1 - 0.004f), py(vb(u1) + 0.014f), grey(34), grey(20), f);
        }

        // ---- dashboard: top surface up to the cowl, then the darker face
        auto lip = [](float u) { float t = (u - 0.55f) / 0.45f; return 0.752f + 0.03f * t * t; };
        band(0, 1, cowl, lip, grey(34), grey(21), 64);
        band(0, 1, lip, [](float) { return 1.0f; }, grey(13), grey(4), 64);
        line(out, curve(0, 1, lip, 64), 1.5f * f, grey(48, 150), 2.0f * f);
        // defroster slot just behind the glass, and the glass's bottom seal
        line(out, curve(0.36f, 0.86f, [&](float u) { return cowl(u) + 0.016f; }, 48), 0.0065f * H, grey(5), 1.5f * f);
        line(out, curve(0.36f, 0.86f, [&](float u) { return cowl(u) + 0.0215f; }, 48), 1.2f * f, grey(52, 120), 1.5f * f);
        line(out, curve(LP_IB - 0.01f, 1.0f, [&](float u) { return cowl(u) + 0.002f; }, 64), 0.006f * H, grey(6), 1.5f * f);

        gauges0 = out.size();
        // ---- instrument binnacle in front of the driver, gauges inside
        const float BU = 0.5f;                     // centred on the driver's line of sight
        float hw = 0.135f;                          // hood half width (u)
        auto hood = [&](float u) {
            float t = std::abs(u - BU) / hw;
            return 0.642f + 0.115f * (1.0f - std::sqrt(std::max(0.0f, 1.0f - t * t))) * 1.0f;
        };
        float gy = 0.737f;                          // gauge centres
        {
            // the hood's visible top, then the dark recess under it
            band(BU - hw, BU + hw, hood, [&](float u) { return std::max(hood(u) + 0.018f, lip(u)); }, grey(30), grey(24), 48);
            auto recess_top = [&](float u) { return hood(u) + 0.018f; };
            float rw = hw - 0.012f;
            band(BU - rw, BU + rw, recess_top, [&](float u) { return std::max(recess_top(u) + 0.001f, gy + 0.072f - 0.03f * std::pow(std::abs(u - BU) / rw, 4.0f)); },
                 grey(3), grey(8), 48, false);
            line(out, curve(BU - rw, BU + rw, [&](float u) { return recess_top(u) - 0.002f; }, 48), 1.4f * f, grey(56, 150), 1.6f * f);
            // two dials: rev counter (left) and speedometer (right)
            float R = 0.05f * H;
            float full = tel.full > 0 ? tel.full : 8000.0f, red = tel.redline > 0 ? tel.redline : full * 0.85f;
            for (int g = 0; g < 2; g++) {
                float cx = px(BU) + (g ? 1.0f : -1.0f) * 0.062f * H * 1.45f, cy = py(gy);
                UiItem face;
                face.kind = UiItem::DISC;
                face.x0 = cx; face.y0 = cy; face.r = R; face.c0 = grey(16); face.c1 = grey(7);
                out.push_back(face);
                std::vector<float> ring;
                for (int i = 0; i < 64; i++) {
                    float a = (float)i / 64 * 6.2831853f;
                    ring.push_back(cx + std::cos(a) * R);
                    ring.push_back(cy + std::sin(a) * R);
                }
                line(out, ring, 1.6f * f, grey(80), 1.2f * f, true);
                // 270-degree scale from lower left (135 degrees) clockwise
                int ticks = g ? 18 : 16;
                for (int i = 0; i <= ticks; i++) {
                    float a = 2.356194f + 4.712389f * i / ticks;
                    bool major = (i % 2) == 0;
                    bool redzone = !g && (float)i / ticks * full >= red;
                    float r0 = R * (major ? 0.74f : 0.82f), r1 = R * 0.9f;
                    line(out, {cx + std::cos(a) * r0, cy + std::sin(a) * r0, cx + std::cos(a) * r1, cy + std::sin(a) * r1},
                         (major ? 1.4f : 0.9f) * f, redzone ? rgb(210, 40, 30, 230) : grey(190, 200), 1.0f * f);
                }
                float k = g ? std::clamp(tel.speed / 180.0f, 0.0f, 1.0f) : std::clamp(tel.rpm / full, 0.0f, 1.0f);
                float a = 2.356194f + 4.712389f * k;
                line(out, {cx - std::cos(a) * R * 0.14f, cy - std::sin(a) * R * 0.14f, cx + std::cos(a) * R * 0.84f, cy + std::sin(a) * R * 0.84f},
                     1.8f * f, rgb(255, 96, 28), 1.2f * f);
                UiItem cap;
                cap.kind = UiItem::DISC;
                cap.x0 = cx; cap.y0 = cy; cap.r = R * 0.11f; cap.c0 = grey(40); cap.c1 = grey(14);
                out.push_back(cap);
            }
        }


        gauges1 = out.size();

        // ---- near (left) side: door below the belt line, the pillar, the mirror
        // door panel below the belt line, its inner edge slanting down to where it meets the dash
        {
            float ue = LP_OB + 0.01f, vb0 = belt_l(LP_OB);
            auto door_top = [&](float u) { return belt_l(std::min(u, LP_OB)); };
            auto door_bot = [&](float u) { return u <= 0.07f ? 1.0f : lerp(1.0f, vb0, (u - 0.07f) / (ue - 0.07f)); };
            band(0, ue, door_top, door_bot, grey(24), grey(9), 32);
            band(0, LP_OB, belt_l, [&](float u) { return belt_l(u) + 0.045f; }, grey(28), grey(19), 16);
            // window sill highlight and the door's edge against the dash
            line(out, curve(0, LP_OB, [&](float u) { return belt_l(u) + 0.004f; }, 16), 1.4f * f, grey(62, 130), 1.6f * f);
            line(out, {px(ue), py(vb0), px(0.07f), py(1.0f)}, 1.2f * f, grey(40, 120), 1.6f * f);
        }
        // the A-pillar itself, with the trim's rounded inner edge catching the light
        quad(out, px(LP_OT), py(roof_l(LP_OT) - 0.01f), px(LP_IT), py(lp_top - 0.012f), px(LP_IB), py(lp_bot), px(LP_OB), py(lp_bot + 0.01f),
             grey(26), grey(17), 1.2f * f);
        line(out, {px(LP_IT) - 2.0f * f, py(lp_top), px(LP_IB) - 2.0f * f, py(lp_bot)}, 2.0f * f, grey(58, 120), 2.2f * f);
        line(out, {px(LP_IT) + 1.0f * f, py(lp_top), px(LP_IB) + 1.0f * f, py(lp_bot)}, 0.005f * H, grey(5), 1.4f * f);
        // door mirror outside the side window, at the base of the pillar
        {
            float mcx = 0.072f, mcy = 0.676f, mw = 0.064f, mh = 0.054f;
            auto ring = [&](float sx, float sy, float inset, float n, std::vector<float>& p) {
                for (int i = 0; i < 48; i++) {
                    float a = (float)i / 48 * 6.2831853f;
                    float c = std::cos(a), s = std::sin(a);
                    float rx = std::pow(std::abs(c), 2.0f / n) * (c < 0 ? -1 : 1), ry = std::pow(std::abs(s), 2.0f / n) * (s < 0 ? -1 : 1);
                    p.push_back(px(mcx + rx * (mw * sx - inset * H / W)));
                    p.push_back(py(mcy + ry * (mh * sy - inset)));
                }
            };
            // mounting arm to the pillar base
            quad(out, px(mcx + mw * 0.7f), py(mcy - mh * 0.15f), px(LP_OB + 0.005f), py(lp_bot - 0.01f), px(LP_OB + 0.008f), py(lp_bot + 0.02f),
                 px(mcx + mw * 0.7f), py(mcy + mh * 0.35f), grey(20), grey(12), f);
            std::vector<float> housing, glass;
            ring(1, 1, 0, 3.2f, housing);
            ring(1, 1, 0.011f, 3.2f, glass);
            // fill: fan of thin quads from the centre (degenerate at the centre point)
            auto fill = [&](const std::vector<float>& p, uint32_t ctop, uint32_t cbot) {
                float cx = px(mcx), cy = py(mcy);
                size_t n = p.size() / 2;
                for (size_t i = 0; i < n; i++) {
                    size_t j = (i + 1) % n;
                    float y0 = p[2 * i + 1], y1 = p[2 * j + 1];
                    float t = std::clamp(((y0 + y1) * 0.5f - (cy - mh * H)) / (2 * mh * H), 0.0f, 1.0f);
                    auto mix = [&](uint32_t a, uint32_t b) {
                        uint32_t r = 0;
                        for (int s = 0; s < 32; s += 8)
                            r |= (uint32_t)std::lround(lerp((float)((a >> s) & 255), (float)((b >> s) & 255), t)) << s;
                        return r;
                    };
                    uint32_t c = mix(ctop, cbot);
                    quad(out, cx, cy, cx, cy, p[2 * i], p[2 * i + 1], p[2 * j], p[2 * j + 1], c, c, 0);
                }
            };
            fill(housing, grey(24), grey(10));
            line(out, housing, 1.0f * f, grey(24), 1.2f * f, true);
            // the glass: a dim reflection of the sky over the road behind
            fill(glass, rgb(74, 84, 98), rgb(40, 41, 44));
            line(out, glass, 1.2f * f, grey(6), 1.2f * f, true);
        }

        // ---- steering wheel: centre below the picture, only the top of the rim shows
        static float shown = 0;   // eased, so a digital pad's steering does not snap the wheel round
        shown += (steer - shown) * 0.2f;
        if (rhd) { mirror_items(out, first, gauges0, X + W * 0.5f); mirror_items(out, gauges1, out.size(), X + W * 0.5f); }
        if (gt_player_race_car()) { racing_wheel(out, px(0.5f), py(0.905f), H, f, shown * 1.5708f, tel); return; }
        float cx = px(0.5f), cy = py(1.10f), R = 0.33f * H, rim = 0.046f * H;
        float ang = shown * 1.5708f;   // up to 90 degrees each way
        // spokes (3 and 9 o'clock, a wide one at 6) and the hub
        for (float base : {3.14159265f, 0.0f}) {
            float a = base + ang;
            float ex = cx + std::cos(a) * R * 0.96f, ey = cy + std::sin(a) * R * 0.96f;
            float nx = -std::sin(a), ny = std::cos(a);
            float w0 = 0.07f * H, w1 = 0.035f * H;
            quad(out, cx + nx * w0, cy + ny * w0, ex + nx * w1, ey + ny * w1, ex - nx * w1, ey - ny * w1, cx - nx * w0, cy - ny * w0,
                 grey(22), grey(14), f);
        }
        UiItem hub;
        hub.kind = UiItem::DISC;
        hub.x0 = cx; hub.y0 = cy; hub.r = 0.11f * H; hub.c0 = grey(26); hub.c1 = grey(10);
        out.push_back(hub);
        std::vector<float> rp;
        for (int i = 0; i < 128; i++) {
            float a = (float)i / 128 * 6.2831853f;
            rp.push_back(cx + std::cos(a) * R);
            rp.push_back(cy + std::sin(a) * R);
        }
        line(out, rp, rim, grey(12), f, true);
        // shading across the rim: lit along its top, darker inside
        std::vector<float> top, inner;
        for (int i = 0; i <= 64; i++) {
            float a = 3.5f + (float)i / 64 * 2.42f;
            top.push_back(cx + std::cos(a) * (R - rim * 0.16f));
            top.push_back(cy + std::sin(a) * (R - rim * 0.16f));
            inner.push_back(cx + std::cos(a) * (R + rim * 0.3f));
            inner.push_back(cy + std::sin(a) * (R + rim * 0.3f));
        }
        line(out, inner, rim * 0.25f, grey(6, 160), rim * 0.15f);
        line(out, top, rim * 0.2f, grey(46, 150), rim * 0.18f);
        // stitched centre marker at 12 o'clock, turning with the wheel
        {
            float a = -1.5707963f + ang, da = 0.022f;
            std::vector<float> m;
            for (int i = 0; i <= 6; i++) {
                float b = a - da + 2 * da * i / 6;
                m.push_back(cx + std::cos(b) * R);
                m.push_back(cy + std::sin(b) * R);
            }
            line(out, m, rim * 0.55f, grey(78, 200), f * 1.2f);
        }
    }

    // Debug / tools: GT_CAPTURE=<dir>,<from>,<to>[,<w>,<h>] writes every new 3D
    // frame between those vblanks, the game's picture only (before the HUD,
    // cockpit and overlays), scaled to w x h (default 1280 x 960), as
    // <dir>/<vblank>.jpg (tools/course_preview.py).
    bool cap_new = false;
    void capture_frame(const D3D11_VIEWPORT& vp) {
        struct Cfg { std::string dir; uint64_t from = 0, to = 0; int w = 1280, h = 960; bool on = false; };
        static Cfg cfg = [] {
            Cfg c;
            const char* e = dev_env("GT_CAPTURE");
            if (!e) return c;
            std::string s = e;
            std::vector<std::string> f;
            for (size_t p = 0; p <= s.size();) {
                size_t q = s.find(',', p);
                if (q == std::string::npos) q = s.size();
                f.push_back(s.substr(p, q - p));
                p = q + 1;
            }
            if (f.size() < 3) return c;
            c.dir = f[0];
            c.from = strtoull(f[1].c_str(), nullptr, 10);
            c.to = strtoull(f[2].c_str(), nullptr, 10);
            if (f.size() >= 5) { c.w = atoi(f[3].c_str()); c.h = atoi(f[4].c_str()); }
            CreateDirectoryA(c.dir.c_str(), nullptr);
            c.on = c.w > 0 && c.h > 0;
            return c;
        }();
        if (!cfg.on) return;
        uint64_t vb = g_cpu.cycles / CYCLES_PER_FRAME;
        if (vb < cfg.from || vb > cfg.to) return;
        int x0 = std::max(0, (int)std::lround(vp.TopLeftX)), y0 = std::max(0, (int)std::lround(vp.TopLeftY));
        int w = std::min(out_w - x0, (int)std::lround(vp.Width)), h = std::min(out_h - y0, (int)std::lround(vp.Height));
        if (w <= 0 || h <= 0) return;
        ID3D11Texture2D* bb = nullptr;
        swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        if (!bb) return;
        D3D11_TEXTURE2D_DESC td;
        bb->GetDesc(&td);
        td.Width = (UINT)w; td.Height = (UINT)h;
        td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
        ID3D11Texture2D* st = nullptr;
        if (SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &st))) {
            D3D11_BOX box{(UINT)x0, (UINT)y0, 0, (UINT)(x0 + w), (UINT)(y0 + h), 1};
            ctx->CopySubresourceRegion(st, 0, 0, 0, 0, bb, 0, &box);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
                char name[64];
                snprintf(name, sizeof name, "/%06llu.jpg", (unsigned long long)vb);
                std::vector<uint8_t> px((size_t)w * h * 4);   // RGBA back buffer -> BGRA
                for (int y = 0; y < h; y++) {
                    const uint8_t* s = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
                    uint8_t* o = px.data() + (size_t)y * w * 4;
                    for (int x = 0; x < w; x++) { o[4 * x] = s[4 * x + 2]; o[4 * x + 1] = s[4 * x + 1]; o[4 * x + 2] = s[4 * x]; o[4 * x + 3] = 255; }
                }
                write_jpeg_scaled(cfg.dir + name, px.data(), w, h, w * 4, cfg.w, cfg.h, 0.93f);
                ctx->Unmap(st, 0);
            }
            st->Release();
        }
        bb->Release();
    }

    // Debug / tools: GT_RECORD=<dir>,<from>,<to>[,<w>,<h>] writes the whole
    // presented picture (HUD, cockpit and overlays included) at every vblank
    // between those vblanks, scaled to w x h (default 1920 x 1080), as
    // <dir>/<vblank>.jpg: video footage (60 fps, in step with --record-wav).
    void record_frame() {
        struct Cfg { std::string dir; uint64_t from = 0, to = 0; int w = 1920, h = 1080; bool on = false; };
        static Cfg cfg = [] {
            Cfg c;
            const char* e = dev_env("GT_RECORD");
            if (!e) return c;
            char dir[512] = {};
            unsigned long long a = 0, b = 0;
            int w = 1920, h = 1080;
            if (sscanf(e, "%511[^,],%llu,%llu,%d,%d", dir, &a, &b, &w, &h) < 3) return c;
            c.dir = dir; c.from = a; c.to = b; c.w = w; c.h = h;
            CreateDirectoryA(c.dir.c_str(), nullptr);
            c.on = w > 0 && h > 0;
            return c;
        }();
        if (!cfg.on) return;
        uint64_t vb = g_cpu.cycles / CYCLES_PER_FRAME;
        static uint64_t last = ~0ull;
        if (vb < cfg.from || vb > cfg.to || vb == last) return;
        last = vb;
        ID3D11Texture2D* bb = nullptr;
        swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        if (!bb) return;
        D3D11_TEXTURE2D_DESC td;
        bb->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
        ID3D11Texture2D* st = nullptr;
        if (SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &st))) {
            ctx->CopyResource(st, bb);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
                int w = (int)td.Width, h = (int)td.Height;
                std::vector<uint8_t> px((size_t)w * h * 4);   // RGBA back buffer -> BGRA
                for (int y = 0; y < h; y++) {
                    const uint8_t* s = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
                    uint8_t* o = px.data() + (size_t)y * w * 4;
                    for (int x = 0; x < w; x++) { o[4 * x] = s[4 * x + 2]; o[4 * x + 1] = s[4 * x + 1]; o[4 * x + 2] = s[4 * x]; o[4 * x + 3] = 255; }
                }
                ctx->Unmap(st, 0);
                char name[64];
                snprintf(name, sizeof name, "/%06llu.jpg", (unsigned long long)vb);
                write_jpeg_scaled(cfg.dir + name, px.data(), w, h, w * 4, cfg.w, cfg.h, 0.95f);
            }
            st->Release();
        }
        bb->Release();
    }

    // Debug (custom_race.cpp GT_CARSHOTS): the menu's supersampled 3D layer under a
    // rect of the shown frame (native 320 x 240 units) as a PNG with alpha.
    void gameshot(const DisplayInfo& d, const std::string& path) {
        if (!ss_on || !ss_tex || d.x < ss_wx || d.y < ss_wy || d.x + d.w > ss_wx + ss_ww || d.y + d.h > ss_wy + ss_wh) {
            rt_log(LOG_GPU, "gameshot %s: no supersampled layer", path.c_str());
            return;
        }
        float nx = (float)d.w / 320.0f, ny = (float)d.h / 240.0f;
        int x0 = (int)std::floor(((float)d.x + g_gameshot_rect[0] * nx - ss_wx) * ss_kx);
        int y0 = (int)std::floor(((float)d.y + g_gameshot_rect[1] * ny - ss_wy) * ss_ky);
        int x1 = (int)std::ceil(((float)d.x + g_gameshot_rect[2] * nx - ss_wx) * ss_kx);
        int y1 = (int)std::ceil(((float)d.y + g_gameshot_rect[3] * ny - ss_wy) * ss_ky);
        x0 = std::clamp(x0, 0, ss_tw); x1 = std::clamp(x1, 0, ss_tw);
        y0 = std::clamp(y0, 0, ss_th); y1 = std::clamp(y1, 0, ss_th);
        int w = x1 - x0, h = y1 - y0;
        if (w <= 0 || h <= 0) return;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st = nullptr;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &st))) return;
        D3D11_BOX box{(UINT)x0, (UINT)y0, 0, (UINT)x1, (UINT)y1, 1};
        ctx->CopySubresourceRegion(st, 0, 0, 0, 0, ss_tex, 0, &box);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
            std::vector<uint8_t> px((size_t)w * h * 4);
            for (int y = 0; y < h; y++) {
                const uint8_t* s = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
                uint8_t* o = px.data() + (size_t)y * w * 4;
                for (int x = 0; x < w; x++) {   // premultiplied -> straight
                    int a = s[4 * x + 3];
                    for (int k = 0; k < 3; k++) o[4 * x + k] = a ? (uint8_t)std::min(255, s[4 * x + k] * 255 / a) : 0;
                    o[4 * x + 3] = (uint8_t)a;
                }
            }
            ctx->Unmap(st, 0);
            bool ok = hd_write_png(path, px, w, h);
            rt_log(LOG_GPU, "gameshot %s %dx%d %s", path.c_str(), w, h, ok ? "saved" : "FAILED");
        }
        st->Release();
    }

    void capture(const std::string& path) {
        ID3D11Texture2D* bb = nullptr;
        swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        D3D11_TEXTURE2D_DESC td;
        bb->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
        ID3D11Texture2D* st = nullptr;
        dev->CreateTexture2D(&td, nullptr, &st);
        ctx->CopyResource(st, bb);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
            FILE* f = fopen(path.c_str(), "wb");
            if (f) {
                int w = (int)td.Width, h = (int)td.Height, stride = (w * 3 + 3) & ~3;
                uint8_t hdr[54] = {'B', 'M'};
                auto put32 = [&](int o, uint32_t x) { memcpy(hdr + o, &x, 4); };
                put32(2, 54 + stride * h); put32(10, 54); put32(14, 40); put32(18, (uint32_t)w); put32(22, (uint32_t)h);
                hdr[26] = 1; hdr[28] = 24;
                fwrite(hdr, 1, 54, f);
                std::vector<uint8_t> row(stride);
                for (int y = h - 1; y >= 0; y--) {
                    const uint8_t* s = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
                    for (int x = 0; x < w; x++) { row[x * 3] = s[x * 4 + 2]; row[x * 3 + 1] = s[x * 4 + 1]; row[x * 3 + 2] = s[x * 4]; }
                    fwrite(row.data(), 1, stride, f);
                }
                fclose(f);
                rt_log(LOG_GPU, "screenshot saved to %s", path.c_str());
            }
            ctx->Unmap(st, 0);
        }
        st->Release();
        bb->Release();
    }
};

D3D11Renderer* g_d3d;

}  // namespace

bool g_capture_next;
std::string g_capture_path;

void render_settings_changed() { g_settings_changed = true; }

Renderer* make_d3d11_renderer(void* hwnd, int w, int h) {
    g_d3d = new D3D11Renderer((HWND)hwnd, w, h);
    if (!g_d3d->ok) {
        // The software renderer can't put a picture in the window, so a silent
        // fallback is just a black screen: say so and stop instead.
        rt_log(LOG_GPU, "Direct3D 11 could not start");
        host_error_box("Direct3D 11 could not start, so the game can't draw to its window.\n\n"
                       "Update your graphics driver and Windows, then try again. "
                       "Details are in gtrecomp.log.");
        exit(1);
    }
    return g_d3d;
}

void d3d11_resize(int w, int h) {
    if (g_d3d) g_d3d->resize(w, h);
}

std::vector<UiItem> g_ui;

void ui_redraw() {
    if (g_d3d && g_d3d->ok) g_d3d->present_again();
}

float ui_text_width_font(const std::string& s, float cap, int font) {
    if (font == 1 && g_d3d && g_d3d->ok && g_d3d->race_font_ok) return g_d3d->race_font.text_width(s, cap);
    return ui_text_width(s, cap);
}

float ui_text_width(const std::string& s, float cap) {
    return g_d3d && g_d3d->ok ? g_d3d->overlay.text_width(s, cap) : cap * 0.6f * (float)s.size();
}

void ui_output_size(int& w, int& h) {
    w = g_d3d ? g_d3d->out_w : 1280;
    h = g_d3d ? g_d3d->out_h : 720;
}
