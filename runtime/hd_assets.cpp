// HD replacement artwork: see hd_assets.h.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <unordered_map>
#include "hd_assets.h"
#include "zip_read.h"
#include "ui.h"
#include "rt.h"

namespace {

IWICImagingFactory* wic() {
    static IWICImagingFactory* f = [] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);   // RPC_E_CHANGED_MODE is fine: COM is up either way
        IWICImagingFactory* p = nullptr;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&p));
        return p;
    }();
    return f;
}

// A texture pack's PNG inside a zip (mods/*.rtz, *.zip) is named
// "zip:<local offset>:<packed size>:<size>:<method>:<zip path>" in Image::path.
bool zip_source(const std::string& src, std::string& zip, ZipEntry& e) {
    if (src.compare(0, 4, "zip:") != 0) return false;
    unsigned long long off = 0, cs = 0, us = 0;
    unsigned m = 0;
    int used = 0;
    if (sscanf(src.c_str() + 4, "%llu:%llu:%llu:%u:%n", &off, &cs, &us, &m, &used) != 4 || used <= 0) return false;
    zip = src.substr(4 + (size_t)used);
    e.local_offset = (uint32_t)off;
    e.csize = (uint32_t)cs;
    e.usize = (uint32_t)us;
    e.method = (uint16_t)m;
    return true;
}

std::string zip_source_name(const std::string& zip, const ZipEntry& e) {
    char head[96];
    snprintf(head, sizeof head, "zip:%u:%u:%u:%u:", e.local_offset, e.csize, e.usize, (unsigned)e.method);
    return head + zip;
}

// RGBA8 (straight alpha) from a PNG file, or from a PNG in a texture pack (zip_source).
bool read_png(const std::string& path, std::vector<uint8_t>& px, int& w, int& h, IWICImagingFactory* f = nullptr) {
    if (!f) f = wic();
    if (!f) return false;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* cv = nullptr;
    IWICStream* st = nullptr;
    std::vector<uint8_t> bytes;
    std::string zip;
    ZipEntry ze;
    bool opened;
    if (zip_source(path, zip, ze)) {
        opened = zip_read(zip, ze, bytes) && !bytes.empty() && SUCCEEDED(f->CreateStream(&st)) &&
                 SUCCEEDED(st->InitializeFromMemory(bytes.data(), (DWORD)bytes.size())) &&
                 SUCCEEDED(f->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec));
    } else {
        std::wstring wp = std::filesystem::path(path).wstring();
        opened = SUCCEEDED(f->CreateDecoderFromFilename(wp.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec));
    }
    bool ok = false;
    if (opened && SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                 WICBitmapPaletteTypeCustom))) {
        UINT uw, uh;
        cv->GetSize(&uw, &uh);
        w = (int)uw; h = (int)uh;
        px.resize((size_t)w * h * 4);
        ok = SUCCEEDED(cv->CopyPixels(nullptr, (UINT)w * 4, (UINT)px.size(), px.data()));
    }
    if (cv) cv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (st) st->Release();
    return ok;
}

// Every PNG the asset folder and the texture packs offer, by lower-case stem; a
// pack's image replaces the asset folder's (or an earlier pack's) of the same name.
//   <dir>/*.png                    the HD artwork that ships with the game
//   mods/<pack>/**/*.png           a texture pack unpacked into a folder
//   mods/*.rtz, mods/*.zip         a texture pack left as a zip (any folders inside)
// mods/ is looked for beside the exe (where RecompLauncher installs mods, with
// portable.txt there) and in the data folder (--data); packs load in name order,
// and one whose name starts with '-' or '.' is skipped (switched off).
std::vector<std::pair<std::string, std::string>> asset_files(const std::string& dir, bool with_mods, int& from_mods) {
    namespace fs = std::filesystem;
    std::vector<std::pair<std::string, std::string>> out;   // stem, source
    std::unordered_map<std::string, size_t> index;          // stem -> position in out
    auto lower = [](std::string v) {
        for (char& ch : v) ch = (char)tolower((unsigned char)ch);
        return v;
    };
    auto add = [&](const std::string& stem, const std::string& src, bool mod) {
        auto [it, fresh] = index.emplace(stem, out.size());
        if (fresh) out.push_back({stem, src});
        else out[it->second].second = src;
        from_mods += mod;
    };
    auto is_png = [&](const fs::path& p) { return lower(p.extension().string()) == ".png"; };
    std::error_code ec;
    for (fs::directory_iterator it(fs::path(dir), ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec) && is_png(it->path())) add(lower(it->path().stem().string()), it->path().string(), false);
    if (!with_mods) return out;
    std::vector<fs::path> roots{fs::path(dir).parent_path() / "mods"};
    fs::path here = fs::current_path(ec) / "mods";
    if (!ec && !fs::equivalent(here, roots[0], ec)) roots.push_back(here);
    for (const fs::path& root : roots) {
        std::vector<fs::path> packs;
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            std::string name = it->path().filename().string();
            if (name.empty() || name[0] == '-' || name[0] == '.') continue;
            std::string ext = lower(it->path().extension().string());
            if (it->is_directory(ec) || ext == ".rtz" || ext == ".zip") packs.push_back(it->path());
        }
        std::sort(packs.begin(), packs.end(), [&](const fs::path& a, const fs::path& b) {
            return lower(a.filename().string()) < lower(b.filename().string());
        });
        for (const fs::path& pack : packs) {
            int before = from_mods;
            if (fs::is_directory(pack, ec)) {
                for (fs::recursive_directory_iterator it(pack, ec), end; !ec && it != end; it.increment(ec))
                    if (it->is_regular_file(ec) && is_png(it->path())) add(lower(it->path().stem().string()), it->path().string(), true);
            } else {
                std::vector<ZipEntry> entries;
                if (!zip_list(pack.string(), entries)) {
                    rt_log(LOG_GPU, "HD assets: %s is not a zip this game can read", pack.string().c_str());
                    continue;
                }
                for (const ZipEntry& e : entries) {
                    fs::path p(e.name);
                    if (is_png(p)) add(lower(p.stem().string()), zip_source_name(pack.string(), e), true);
                }
            }
            rt_log(0, "texture pack %s: %d images", pack.string().c_str(), from_mods - before);
        }
    }
    return out;
}

bool write_png(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) {
    IWICImagingFactory* f = wic();
    if (!f) return false;
    std::vector<uint8_t> bgra(rgba);
    for (size_t i = 0; i < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
    std::wstring wp = std::filesystem::path(path).wstring();
    IWICStream* st = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    bool ok = false;
    if (SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(wp.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
        SUCCEEDED(fr->Initialize(nullptr))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        fr->SetSize((UINT)w, (UINT)h);
        fr->SetPixelFormat(&fmt);
        ok = SUCCEEDED(fr->WritePixels((UINT)h, (UINT)w * 4, (UINT)bgra.size(), bgra.data())) &&
             SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
    }
    if (fr) fr->Release();
    if (enc) enc->Release();
    if (st) st->Release();
    return ok;
}

uint64_t fnv64(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

std::string hex(uint64_t v, int digits) {
    char b[20];
    snprintf(b, sizeof b, "%0*llx", digits, (unsigned long long)v);
    return b;
}

inline uint16_t vr(const uint16_t* vram, int x, int y) { return vram[(y & 511) * 1024 + (x & 1023)]; }

int texels_per_hw(uint32_t depth) { return depth == 0 ? 4 : depth == 1 ? 2 : 1; }

uint32_t clut_hash(const RState& s, const uint16_t* vram) {
    if (s.tex_depth >= 2) return 0;
    int n = s.tex_depth == 0 ? 16 : 256;
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) {
        uint16_t c = vr(vram, (int)s.clut_x + i, (int)s.clut_y);
        h = (h ^ (c & 0xFF)) * 16777619u;
        h = (h ^ (c >> 8)) * 16777619u;
    }
    return h;
}

inline void c15_rgba(uint16_t c, uint8_t* o) {
    o[0] = (uint8_t)((c & 31) * 255 / 31);
    o[1] = (uint8_t)(((c >> 5) & 31) * 255 / 31);
    o[2] = (uint8_t)(((c >> 10) & 31) * 255 / 31);
    o[3] = c == 0 ? 0 : 255;   // colour 0 is transparent on textured primitives
}

}  // namespace

// An RGBA image written as a PNG.
bool hd_write_png(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) { return write_png(path, rgba, w, h); }

// Any thread (COM initialised there): an image file WIC can read (PNG, JPEG, GIF,
// BMP...) as RGBA8, straight alpha. Uses its own factory.
bool hd_read_image(const std::string& path, std::vector<uint8_t>& px, int& w, int& h) {
    IWICImagingFactory* f = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
    bool ok = read_png(path, px, w, h, f);
    f->Release();
    return ok;
}

// A BGRA image (any pitch) scaled to ow x oh and written as a JPEG (frame
// capture for tools/course_preview.py).
bool write_jpeg_scaled(const std::string& path, const uint8_t* bgra, int w, int h, int pitch, int ow, int oh, float quality) {
    IWICImagingFactory* f = wic();
    if (!f) return false;
    IWICBitmap* bm = nullptr;
    IWICBitmapScaler* sc = nullptr;
    IWICStream* st = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    IPropertyBag2* props = nullptr;
    bool ok = false;
    std::wstring wp = std::filesystem::path(path).wstring();
    if (SUCCEEDED(f->CreateBitmapFromMemory((UINT)w, (UINT)h, GUID_WICPixelFormat32bppBGR, (UINT)pitch, (UINT)(pitch * h),
                                           (BYTE*)bgra, &bm)) &&
        SUCCEEDED(f->CreateBitmapScaler(&sc)) &&
        SUCCEEDED(sc->Initialize(bm, (UINT)ow, (UINT)oh, WICBitmapInterpolationModeFant)) &&
        SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(wp.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, &props))) {
        PROPBAG2 opt{};
        opt.pstrName = (LPOLESTR)L"ImageQuality";
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = quality;
        props->Write(1, &opt, &v);
        WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
        ok = SUCCEEDED(fr->Initialize(props)) && SUCCEEDED(fr->SetSize((UINT)ow, (UINT)oh)) &&
             SUCCEEDED(fr->SetPixelFormat(&fmt));
        if (ok) {
            IWICFormatConverter* cv = nullptr;
            ok = SUCCEEDED(f->CreateFormatConverter(&cv)) &&
                 SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0,
                                          WICBitmapPaletteTypeCustom)) &&
                 SUCCEEDED(fr->WriteSource(cv, nullptr)) && SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
            if (cv) cv->Release();
        }
    }
    if (props) props->Release();
    if (fr) fr->Release();
    if (enc) enc->Release();
    if (st) st->Release();
    if (sc) sc->Release();
    if (bm) bm->Release();
    return ok;
}

bool HdAssets::init(ID3D11Device* d, ID3D11DeviceContext* c, const std::string& folder) {
    dev = d;
    ctx = c;
    dir = folder;
    const char* e = dev_env("GT_HDDUMP");
    dump = e && *e && *e != '0';
    e = dev_env("GT_HDLOG");
    log = e && *e && *e != '0';
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<std::pair<std::string, int>> sides;   // "<hash16>_l" / "_r" -> image
    int from_mods = 0;
    // (Original Game: no texture packs either)
    for (auto& [stem, src] : asset_files(dir, !g_cfg.original_game, from_mods)) {
        // Original Game: none of the replacement art, only the runtime's own
        // screen pictures (the Options screen's backdrop)
        if (g_cfg.original_game && stem.rfind("ui_", 0) != 0) continue;
        if (stem.size() == 18 && stem[16] == '_' && (stem[17] == 'l' || stem[17] == 'r')) {
            images.push_back({src});
            sides.push_back({stem, (int)images.size() - 1});
            continue;
        }
        // <stem>@xbox.png: the Xbox-prompt version of a controller-button glyph
        size_t at = stem.find("@xbox");
        if (at != std::string::npos && at + 5 == stem.size()) {
            images.push_back({src});
            xbox_alts.push_back({stem.substr(0, at), (int)images.size() - 1});
            continue;
        }
        // race_<name>.png / ui_<name>.png: artwork the renderer asks for by name (not an upload)
        if (stem.rfind("race_", 0) == 0 || stem.rfind("ui_", 0) == 0 || stem.rfind("sky_", 0) == 0 ||
            stem.rfind("hill_", 0) == 0 || stem.rfind("noring_", 0) == 0) {
            images.push_back({src});
            named_imgs.push_back({stem, (int)images.size() - 1});
            continue;
        }
        if (stem.size() != 16 && !(stem.size() == 25 && stem[16] == '_')) continue;
        images.push_back({src});
        by_name.push_back({stem, (int)images.size() - 1});
    }
    std::sort(by_name.begin(), by_name.end());
    int nsides = 0;
    for (auto& [stem, idx] : sides) {
        int i = find_image(stem.substr(0, 16));
        if (i < 0) continue;
        images[i].side[stem[17] == 'r'] = idx;
        nsides++;
    }
    if (nsides) rt_log(LOG_GPU, "HD assets: %d widescreen side strips", nsides);
    int nalt = 0;
    for (auto& [stem, idx] : xbox_alts) {
        int i = find_image(stem);
        if (i < 0) continue;
        images[i].xbox = idx;
        nalt++;
    }
    if (nalt) rt_log(LOG_GPU, "HD assets: %d Xbox button glyphs", nalt);
    if (FILE* rf = fopen((fs::path(dir) / "refmean.txt").string().c_str(), "r")) {
        char line[256], stem[64];
        float m[3];
        int n = 0;
        while (fgets(line, sizeof line, rf)) {
            if (sscanf(line, "%63s %f %f %f", stem, &m[0], &m[1], &m[2]) != 4 || stem[0] == '#') continue;
            for (char* q = stem; *q; q++) *q = (char)tolower((unsigned char)*q);
            int i = find_image(stem);
            if (i < 0) continue;
            images[i].has_ref = true;
            for (int k = 0; k < 3; k++) images[i].ref[k] = m[k];
            n++;
        }
        fclose(rf);
        rt_log(LOG_GPU, "HD assets: %d reference palette means", n);
    }
    if (dump) {
        fs::create_directories("hd_dump", ec);
        rt_log(LOG_GPU, "HD assets: dumping uploaded images to hd_dump/");
    }
    rt_log(LOG_GPU, "HD assets: %zu images in %s (%d from texture packs)", images.size(), dir.c_str(), from_mods);
    enabled = !images.empty() || dump || log;
    return enabled;
}

ID3D11ShaderResourceView* HdAssets::named(const char* stem) {
    for (auto& [s, idx] : named_imgs)
        if (s == stem) return load(idx);
    return nullptr;
}

int HdAssets::find_image(const std::string& stem) const {
    auto it = std::lower_bound(by_name.begin(), by_name.end(), std::make_pair(stem, -1));
    return it != by_name.end() && it->first == stem ? it->second : -1;
}

// ---- prefetch worker
//
// One Win32 thread decodes queued PNGs (WIC, its own factory) into Decoded
// buffers; the render thread makes the textures (D3D11 immediate context).
struct HdAssets::Loader {
    CRITICAL_SECTION cs;
    HANDLE wake = nullptr;
    std::vector<std::pair<int, std::string>> todo;   // image, path (FIFO)
    std::vector<Decoded> done;
    static DWORD WINAPI run(void* p) {
        Loader* l = (Loader*)p;
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWICImagingFactory* f = nullptr;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        for (;;) {
            WaitForSingleObject(l->wake, INFINITE);
            for (;;) {
                std::pair<int, std::string> job;
                EnterCriticalSection(&l->cs);
                bool any = !l->todo.empty();
                if (any) { job = std::move(l->todo.front()); l->todo.erase(l->todo.begin()); }
                LeaveCriticalSection(&l->cs);
                if (!any) break;
                Decoded d;
                d.img = job.first;
                HdAssets::decode(job.second, d, f);
                EnterCriticalSection(&l->cs);
                l->done.push_back(std::move(d));
                LeaveCriticalSection(&l->cs);
            }
        }
    }
};

void HdAssets::prefetch(const std::string& prefix) {
    if (!enabled) return;
    std::vector<std::pair<int, std::string>> jobs;
    for (auto& [s, idx] : named_imgs)
        if (s.compare(0, prefix.size(), prefix) == 0 && !images[idx].tried && !images[idx].queued) {
            images[idx].queued = true;
            jobs.push_back({idx, images[idx].path});
        }
    if (jobs.empty()) return;
    if (!loader) {
        loader = new Loader;
        InitializeCriticalSection(&loader->cs);
        loader->wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        HANDLE th = CreateThread(nullptr, 0, Loader::run, loader, 0, nullptr);
        if (th) {
            SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
            CloseHandle(th);
        }
    }
    EnterCriticalSection(&loader->cs);
    for (auto& j : jobs) loader->todo.push_back(std::move(j));
    LeaveCriticalSection(&loader->cs);
    SetEvent(loader->wake);
    rt_log(LOG_GPU, "HD assets: prefetching %zu images (%s*)", jobs.size(), prefix.c_str());
}

bool HdAssets::take_decoded(int wait_for) {
    if (!loader) return false;
    std::vector<Decoded> got;
    EnterCriticalSection(&loader->cs);
    if (wait_for >= 0) {
        got.swap(loader->done);   // everything finished (the wanted one may be among them)
    } else {
        // a frame's share: textures for up to ~4 Mpixels (one sky, or a batch of hill panels)
        size_t px = 0, n = 0;
        while (n < loader->done.size() && (n == 0 || px + loader->done[n].px.size() / 4 <= (4u << 20)))
            px += loader->done[n++].px.size() / 4;
        for (size_t i = 0; i < n; i++) got.push_back(std::move(loader->done[i]));
        loader->done.erase(loader->done.begin(), loader->done.begin() + (ptrdiff_t)n);
    }
    LeaveCriticalSection(&loader->cs);
    bool found = false;
    for (Decoded& d : got) {
        Image& im = images[d.img];
        im.queued = false;
        if (!im.tried) {
            im.tried = true;
            make_texture(d);
        }
        if (d.img == wait_for) found = true;
    }
    return found;
}

void HdAssets::pump() {
    if (loader) take_decoded(-1);
}

void HdAssets::decode(const std::string& path, Decoded& d, void* factory) {
    d.ok = read_png(path, d.px, d.w, d.h, (IWICImagingFactory*)factory);
    if (!d.ok) return;
    // Premultiplied alpha: mip levels and bilinear filtering then never
    // bleed the colour of transparent texels into the edges.
    std::vector<uint8_t>& px = d.px;
    double sum[4] = {};
    for (size_t i = 0; i < px.size(); i += 4) {
        for (int k = 0; k < 3; k++) {
            px[i + k] = (uint8_t)((px[i + k] * px[i + 3] + 127) / 255);
            sum[k] += px[i + k];
        }
        sum[3] += px[i + 3];
    }
    // mean colour of the visible artwork, for following palette fades
    for (int k = 0; k < 3; k++) d.mean[k] = sum[3] > 0 ? (float)(sum[k] / sum[3]) : 0.0f;
}

ID3D11ShaderResourceView* HdAssets::load(int idx) {
    Image& im = images[idx];
    if (im.tried) return im.srv;
    if (im.queued) {   // being prefetched: wait for the worker instead of decoding twice
        while (!take_decoded(idx)) Sleep(1);
        return im.srv;
    }
    im.tried = true;
    Decoded d;
    d.img = idx;
    decode(im.path, d, nullptr);
    return make_texture(d);
}

ID3D11ShaderResourceView* HdAssets::make_texture(Decoded& dd) {
    Image& im = images[dd.img];
    if (!dd.ok) {
        rt_log(LOG_GPU, "HD assets: cannot read %s", im.path.c_str());
        return nullptr;
    }
    std::vector<uint8_t>& px = dd.px;
    int w = dd.w, h = dd.h;
    for (int k = 0; k < 3; k++) im.mean[k] = dd.mean[k];
    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)w; td.Height = (UINT)h;
    td.MipLevels = 0; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex))) return nullptr;
    ctx->UpdateSubresource(tex, 0, nullptr, px.data(), (UINT)w * 4, 0);
    dev->CreateShaderResourceView(tex, nullptr, &im.srv);
    tex->Release();
    if (im.srv) ctx->GenerateMips(im.srv);
    im.w = w; im.h = h;
    rt_log(LOG_GPU, "HD assets: loaded %s (%dx%d)", im.path.c_str(), w, h);
    return im.srv;
}

void HdAssets::drop_overlapping(int x, int y, int w, int h) {
    regions.erase(std::remove_if(regions.begin(), regions.end(),
                                 [&](const Region& r) {
                                     return r.x < x + w && x < r.x + r.w && r.y < y + h && y < r.y + r.h;
                                 }),
                  regions.end());
}

void HdAssets::on_upload(int x, int y, int w, int h, const uint16_t* data, const uint16_t* vram) {
    if (!enabled) return;
    drop_overlapping(x, y, w, h);
    if (w * h < 64) return;   // palettes and other small blocks
    uint64_t key = 1469598103934665603ull;
    int wh[2] = {w, h};
    key = fnv64(key, wh, sizeof wh);
    key = fnv64(key, data, (size_t)w * h * 2);
    std::string stem = hex(key, 16);
    int img = find_image(stem);
    // any palette-specific variant (<hash>_<clut>)?
    auto it = std::lower_bound(by_name.begin(), by_name.end(), std::make_pair(stem + "_", -1));
    bool specific = it != by_name.end() && it->first.compare(0, 17, stem + "_") == 0;
    if (log)
        rt_log(LOG_GPU, "HD upload %4d,%3d %4dx%3d key %s%s", x, y, w, h, stem.c_str(),
               img >= 0 ? " [HD]" : specific ? " [HD/clut]" : "");
    if (img < 0 && !specific && !dump) return;
    regions.push_back({x, y, w, h, key, img, specific});
    // A full-screen 15-bit image (loading / title screen); also while the race
    // state is still set (the loading screen after a race), as it is never a
    // track texture.
    // ... and the smaller 15-bit pictures menus lay over the display (the
    // title screen's items, 336x40); movie macroblock strips are narrower
    if (dump && ((w >= 256 && h >= 200) || (w >= 128 && h >= 24 && dump_now))) {
        std::string name = "hd_dump/" + stem + ".png";
        if (!std::binary_search(dumped.begin(), dumped.end(), name)) {
            std::vector<uint8_t> px((size_t)w * h * 4);
            for (int i = 0; i < w * h; i++) {
                c15_rgba(data[i], &px[(size_t)i * 4]);
                px[(size_t)i * 4 + 3] = 255;
            }
            write_png(name, px, w, h);
            // the raw halfwords too: a picture for a 24-bit display uses all 16 bits
            if (FILE* f = fopen(("hd_dump/" + stem + ".raw").c_str(), "wb")) {
                uint16_t wh[2] = {(uint16_t)w, (uint16_t)h};
                fwrite(wh, 2, 2, f);
                fwrite(data, 2, (size_t)w * h, f);
                fclose(f);
            }
            dumped.insert(std::upper_bound(dumped.begin(), dumped.end(), name), name);
        }
    }
    (void)vram;
}

void HdAssets::on_copy(int sx, int sy, int dx, int dy, int w, int h) {
    if (!enabled) return;
    std::vector<Region> moved;
    for (const Region& r : regions)
        if (r.x >= sx && r.y >= sy && r.x + r.w <= sx + w && r.y + r.h <= sy + h) {
            Region m = r;
            m.x += dx - sx;
            m.y += dy - sy;
            moved.push_back(m);
        }
    drop_overlapping(dx, dy, w, h);
    regions.insert(regions.end(), moved.begin(), moved.end());
}

void HdAssets::on_overwrite(int x, int y, int w, int h) {
    if (enabled && !regions.empty()) drop_overlapping(x, y, w, h);
}

ID3D11ShaderResourceView* HdAssets::upload_image(int x, int y, int w, int h) {
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        if (it->x != x || it->y != y || it->w != w || it->h != h || it->img < 0) continue;
        ID3D11ShaderResourceView* srv = load(it->img);
        const Image& im = images[it->img];
        // only an image with the upload's own proportions is a 15-bit picture
        if (srv && std::abs((double)im.w / im.h - (double)w / h) < 0.02) return srv;
        return nullptr;
    }
    return nullptr;
}

void HdAssets::upload_sides(int x, int y, int w, int h, ID3D11ShaderResourceView* out[2], float texels[2]) {
    out[0] = out[1] = nullptr;
    texels[0] = texels[1] = 0;
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        if (it->x != x || it->y != y || it->w != w || it->h != h || it->img < 0) continue;
        const Image& im = images[it->img];
        for (int k = 0; k < 2; k++) {
            int si = im.side[k];
            out[k] = si >= 0 && im.w > 0 ? load(si) : nullptr;
            texels[k] = out[k] ? (float)images[si].w * (float)w / (float)im.w : 0.0f;
        }
        return;
    }
}

void HdAssets::dump_region(const Region& r, const RState& s, const uint16_t* vram, const std::string& name) {
    int tpw = texels_per_hw(s.tex_depth);
    int W = r.w * tpw, H = r.h;
    std::vector<uint8_t> px((size_t)W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint16_t wd = vr(vram, r.x + x / tpw, r.y + y), c;
            if (s.tex_depth == 0) c = vr(vram, (int)s.clut_x + ((wd >> ((x & 3) * 4)) & 15), (int)s.clut_y);
            else if (s.tex_depth == 1) c = vr(vram, (int)s.clut_x + ((wd >> ((x & 1) * 8)) & 255), (int)s.clut_y);
            else c = wd;
            c15_rgba(c, &px[((size_t)y * W + x) * 4]);
        }
    write_png(name, px, W, H);
    rt_log(LOG_GPU, "HD dump: %s (%dx%d, %d-bit)", name.c_str(), W, H, s.tex_depth == 0 ? 4 : s.tex_depth == 1 ? 8 : 15);
}

const HdAssets::PalMean& HdAssets::region_mean(const Region& r, const RState& s, const uint16_t* vram, uint32_t clut) {
    for (const PalMean& p : pal_means)
        if (p.key == r.key && p.clut == clut) return p;
    if (pal_means.size() > 4096) pal_means.clear();
    PalMean p{r.key, clut, {0, 0, 0}, false};
    int tpw = texels_per_hw(s.tex_depth), W = r.w * tpw;
    double sum[3] = {};
    int n = 0;
    for (int y = 0; y < r.h; y++)
        for (int x = 0; x < W; x++) {
            uint16_t wd = vr(vram, r.x + x / tpw, r.y + y), c;
            if (s.tex_depth == 0) c = vr(vram, (int)s.clut_x + ((wd >> ((x & 3) * 4)) & 15), (int)s.clut_y);
            else c = vr(vram, (int)s.clut_x + ((wd >> ((x & 1) * 8)) & 255), (int)s.clut_y);
            if (c == 0) continue;   // transparent
            uint8_t px[4];
            c15_rgba(c, px);
            for (int k = 0; k < 3; k++) sum[k] += px[k];
            n++;
        }
    for (int k = 0; k < 3; k++) p.rgb[k] = n ? (float)(sum[k] / n) : 0.0f;
    p.any = n > 0;
    pal_means.push_back(p);
    return pal_means.back();
}

bool HdAssets::lookup(const RState& s, const uint16_t* vram, Hit& out, float sx0, float sy0, float sx1, float sy1) {
    if (!enabled || regions.empty() || !s.textured) return false;
    if (s.tw_mask_x || s.tw_mask_y) return false;   // texture window: repeats inside the page
    int tpw = texels_per_hw(s.tex_depth);
    // texel rectangle the primitive samples, in VRAM halfwords
    int u0 = s.uv_u0, u1 = s.uv_u1, v0 = s.uv_v0, v1 = s.uv_v1;
    if (u1 < u0 || v1 < v0) return false;
    int hx0 = (int)s.tpx + u0 / tpw, hx1 = (int)s.tpx + (u1 - 1 + tpw) / tpw;   // inclusive, max edge tolerant
    int hy0 = (int)s.tpy + v0, hy1 = (int)s.tpy + v1;
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        const Region& r = *it;
        bool in_x = hx0 >= r.x && hx1 <= r.x + r.w, in_y = hy0 >= r.y && hy1 <= r.y + r.h;
        if (!in_x || !in_y) continue;
        int img = r.img;
        bool exact = s.tex_depth >= 2;   // the image was made from these very colours
        uint32_t ch = s.tex_depth < 2 ? clut_hash(s, vram) : 0;
        std::string stem;
        if (r.any_specific || dump) {
            stem = hex(r.key, 16);
            if (r.any_specific && s.tex_depth < 2) {
                int sp = find_image(stem + "_" + hex(ch, 8));
                if (sp >= 0) { img = sp; exact = true; }
            }
            if (dump && dump_now) {
                std::string name = "hd_dump/" + stem + (s.tex_depth < 2 ? "_" + hex(ch, 8) : std::string()) + ".png";
                if (!std::binary_search(dumped.begin(), dumped.end(), name)) {
                    dump_region(r, s, vram, name);
                    dumped.insert(std::upper_bound(dumped.begin(), dumped.end(), name), name);
                }
            }
        }
        if (log) {   // where each region is drawn (screen box, texel box) - for building assets
            char b[160];
            snprintf(b, sizeof b, "HD draw %016llx_%08x uv %3d,%3d-%3d,%3d at %6.1f,%6.1f-%6.1f,%6.1f",
                     (unsigned long long)r.key, ch, ((int)s.tpx - r.x) * tpw + u0, (int)s.tpy - r.y + v0,
                     ((int)s.tpx - r.x) * tpw + u1, (int)s.tpy - r.y + v1, sx0, sy0, sx1, sy1);
            std::string line = b;
            if (!std::binary_search(drawn_log.begin(), drawn_log.end(), line)) {
                drawn_log.insert(std::upper_bound(drawn_log.begin(), drawn_log.end(), line), line);
                rt_log(LOG_GPU, "%s", b);
            }
        }
        if (img < 0) return false;
        // Xbox prompts: same placement and tint, the Xbox glyph's pixels
        int pix = images[img].xbox >= 0 && prompt_style() == 1 ? images[img].xbox : img;
        ID3D11ShaderResourceView* srv = load(pix);
        if (!srv) return false;
        out.srv = srv;
        out.key = r.key;
        out.ou = (float)(((int)s.tpx - r.x) * tpw);
        out.ov = (float)((int)s.tpy - r.y);
        out.ku = 1.0f / (float)(r.w * tpw);
        out.kv = 1.0f / (float)r.h;
        // The game fades and flashes palette art by rewriting its palette
        // (the menu background fades to black that way): follow it by
        // scaling the HD image by the texels' mean colour under the current
        // palette relative to the HD image's own mean colour.
        out.tint[0] = out.tint[1] = out.tint[2] = 1.0f;
        for (int k = 0; k < 2; k++) {
            int si = images[img].side[k];
            out.side[k] = si >= 0 ? load(si) : nullptr;
            out.side_texels[k] = out.side[k] && images[img].w > 0
                                     ? (float)images[si].w * (float)(r.w * tpw) / (float)images[img].w : 0.0f;
        }
        const Image& im = images[img];
        if (!exact) {
            const PalMean& pm = region_mean(r, s, vram, ch);
            const float* base = im.has_ref ? im.ref : im.mean;
            for (int k = 0; k < 3; k++) {
                float t = base[k] > 4.0f ? pm.rgb[k] / base[k] : 1.0f;
                out.tint[k] = std::fabs(t - 1.0f) < 0.04f ? 1.0f : std::clamp(t, 0.0f, 2.0f);
            }
        }
        return true;
    }
    return false;
}
