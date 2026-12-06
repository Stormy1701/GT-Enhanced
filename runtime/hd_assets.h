// HD replacement artwork for 2D screens (menu backgrounds, buttons, logo,
// loading screens).
//
// Every image the game uploads to VRAM (LoadImage / GP0 A0) is identified by
// a 64-bit FNV-1a hash of its size and raw data. If a PNG named after that
// hash exists in the asset folder, the uploaded rectangle becomes an "HD
// region": every sprite or polygon that samples texels from it is drawn from
// the PNG instead (same place, colour modulation and blending), and a 15-bit
// image uploaded straight to the display (loading screens) is blitted into the
// scaled VRAM target at full resolution. Regions follow VRAM-to-VRAM copies
// and are dropped when anything else overwrites them.
//
// File names (asset folder, default "hd" next to the exe):
//   <hash16>.png            any palette / 15-bit
//   <hash16>_<clut8>.png    only when drawn with that palette (4/8-bit)
//   <stem>@xbox.png         Xbox-prompt version of a controller-button glyph
//                           (used when button prompts are set to Xbox)
//   <hash16>_l.png / _r.png widescreen side strip: art that continues the
//                           image past its left / right edge (the menu wall's
//                           edge tiles), shown in the pillarbox bars
//   race_<name>.png         art for a sprite the renderer recognises by
//                           itself (race_marker1..3: the 1ST / 2ND / 3RD
//                           markers over the leading opponents)
//   ui_<name>.png           the same for front-end pictures (ui_pad_xbox /
//                           ui_pad_dualsense: the Controller screen's pad)
//   sky_<track>.png         equirectangular race sky (tools/hd_sky.py), drawn
//                           in place of the game's sky dome
// Texture packs replace any of these by name: a folder of PNGs (any
// subfolders) or a zip of them (.rtz or .zip) in mods/, beside the exe or in
// the data folder. Packs load in name order, a later one winning; one whose
// name starts with '-' is switched off. See asset_files in hd_assets.cpp.
//
// The image covers the whole uploaded rectangle in texels (w*4, w*2 or w
// texels wide for 4/8/15-bit), at any scale (8x matches 1440p).
//
// Palette fades are followed by tinting the HD image with the texels' mean
// colour under the current palette divided by a reference: the mean under the
// palette the image was made from, when refmean.txt in the asset folder lists
// it ("<hash16> r g b", 0..255), else the HD image's own mean colour (fine for
// a faithful upscale, wrong for redrawn art whose colours differ).
//
// GT_HDDUMP=1 writes every uploaded image the game draws from (decoded with
// the palette it is drawn with) to hd_dump/ under those names, and large
// 15-bit uploads as they are uploaded. GT_HDLOG=1 logs every upload.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "render.h"

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

class HdAssets {
public:
    bool init(ID3D11Device* dev, ID3D11DeviceContext* ctx, const std::string& dir);
    bool active() const { return enabled; }

    void on_upload(int x, int y, int w, int h, const uint16_t* data, const uint16_t* vram);
    void on_copy(int sx, int sy, int dx, int dy, int w, int h);
    void on_overwrite(int x, int y, int w, int h);   // fill / drawing into VRAM

    // A textured primitive: whether its texels come from one HD region. On
    // success, map(u, v) gives the normalised coordinates in the HD image.
    struct Hit {
        ID3D11ShaderResourceView* srv;
        float ou, ov, ku, kv;   // hd = (texel + o) * k
        float tint[3];          // palette fade: the texels' current mean colour / the HD image's
        ID3D11ShaderResourceView* side[2];   // widescreen side strips (left, right) or null
        float side_texels[2];   // their width in the image's texels
        uint64_t key;           // the region's upload hash
    };
    bool lookup(const RState& s, const uint16_t* vram, Hit& out, float sx0 = 0, float sy0 = 0, float sx1 = 0, float sy1 = 0);

    // HD image for a 15-bit upload shown as-is (whole rectangle), or null.
    ID3D11ShaderResourceView* upload_image(int x, int y, int w, int h);
    // Its widescreen side strips (left, right; null if none) and their width in texels.
    void upload_sides(int x, int y, int w, int h, ID3D11ShaderResourceView* out[2], float texels[2]);

    // HD image race_<name>.png from the asset folder (drawn in place of a
    // sprite the renderer recognises itself), or null.
    ID3D11ShaderResourceView* named(const char* stem);

    // Decode the named images whose stem starts with `prefix` on a worker
    // thread; pump() (once per presented frame) turns decoded ones into
    // textures a few at a time. A course's sky and hill panels are queued
    // while it loads, so their first draw does not stall a race frame (an
    // 8192x2304 sky took ~200 ms, each hill panel a few ms as it came into view).
    void prefetch(const std::string& prefix);
    void pump();

    // GT_HDDUMP: write images only while this is on (2D screens, not races).
    void set_dump_window(bool on) { dump_now = on; }

private:
    struct Image {
        std::string path;
        ID3D11ShaderResourceView* srv = nullptr;
        bool tried = false;
        int w = 0, h = 0;
        float mean[3] = {};      // mean colour of its opaque pixels (0..255)
        bool has_ref = false;    // refmean.txt: mean of the texels it was made from
        float ref[3] = {};
        int side[2] = {-1, -1};  // <hash>_l / _r side strips
        int xbox = -1;           // <stem>@xbox: Xbox button prompt version
        bool queued = false;     // handed to the prefetch worker
    };
    struct Decoded {             // a PNG read and premultiplied (any thread)
        int img = -1;
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        float mean[3] = {};
        bool ok = false;
    };
    struct Loader;               // prefetch worker thread (hd_assets.cpp)
    Loader* loader = nullptr;
    static void decode(const std::string& path, Decoded& out, void* wic_factory);
    ID3D11ShaderResourceView* make_texture(Decoded& d);
    bool take_decoded(int wait_for);   // textures for finished decodes; true once wait_for is done
    struct Region {
        int x, y, w, h;          // VRAM halfwords
        uint64_t key;
        int img = -1;            // generic image (any palette)
        bool any_specific = false;
    };
    // Mean colour of a region's texels under one palette (cached: palette
    // fades redraw the same region with a new palette every frame).
    struct PalMean { uint64_t key; uint32_t clut; float rgb[3]; bool any; };
    std::vector<PalMean> pal_means;
    bool dump_now = true;
    const PalMean& region_mean(const Region& r, const RState& s, const uint16_t* vram, uint32_t clut);
    bool enabled = false;
    bool dump = false, log = false;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    std::string dir;
    std::vector<Image> images;
    std::vector<std::pair<std::string, int>> by_name;   // sorted file stem -> image
    std::vector<std::pair<std::string, int>> xbox_alts; // base stem -> its @xbox image
    std::vector<std::pair<std::string, int>> named_imgs; // race_<name> / ui_<name> -> image
    std::vector<Region> regions;
    std::vector<std::string> dumped;                     // sorted names already written
    std::vector<std::string> drawn_log;                  // GT_HDLOG: draws already logged

    int find_image(const std::string& stem) const;
    ID3D11ShaderResourceView* load(int img);
    void drop_overlapping(int x, int y, int w, int h);
    void dump_region(const Region& r, const RState& s, const uint16_t* vram, const std::string& name);
};
