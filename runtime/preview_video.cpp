// Remade course preview videos (preview_video.h): Media Foundation decode on a
// worker thread, frames handed to the renderer through a short queue.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>
#include <vector>
#include "preview_video.h"
#include "rt.h"

namespace {
using Clock = std::chrono::steady_clock;
struct Frame {
    double t = 0;                 // seconds from the start (loops keep counting)
    int w = 0, h = 0;
    std::vector<uint32_t> px;     // BGRA, alpha 255
};
constexpr size_t QUEUE = 6;
}  // namespace

struct PreviewVideo::Impl {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    std::string dir;
    std::map<std::string, bool> exists;

    // shared with the worker
    std::thread worker;
    std::mutex m;
    std::condition_variable cv;
    bool quit = false;
    std::string want;             // course requested
    uint64_t want_gen = 0;        // bumped on every (re)start
    std::deque<Frame> q;          // decoded frames of want_gen
    bool failed = false;          // want_gen's file could not be decoded

    // renderer side
    std::string shown;
    Clock::time_point start, last_call;
    bool started = false, have = false;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    int tw = 0, th = 0;

    std::string path(const std::string& course) const { return dir + "/preview_" + course + ".mp4"; }

    void run();
    void upload(const Frame& f);
};

namespace {

IMFSourceReader* open_reader(const std::string& path, int& w, int& h, LONG& stride) {
    std::wstring wp = std::filesystem::path(path).wstring();
    IMFAttributes* attr = nullptr;
    IMFSourceReader* r = nullptr;
    if (FAILED(MFCreateAttributes(&attr, 1))) return nullptr;
    attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    HRESULT hr = MFCreateSourceReaderFromURL(wp.c_str(), attr, &r);
    attr->Release();
    if (FAILED(hr)) return nullptr;
    r->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    r->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    IMFMediaType* mt = nullptr;
    bool ok = SUCCEEDED(MFCreateMediaType(&mt));
    if (ok) {
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        ok = SUCCEEDED(r->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt));
        mt->Release();
    }
    IMFMediaType* cur = nullptr;
    if (ok && SUCCEEDED(r->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) {
        UINT32 uw = 0, uh = 0;
        MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &uw, &uh);
        w = (int)uw; h = (int)uh;
        stride = (LONG)MFGetAttributeUINT32(cur, MF_MT_DEFAULT_STRIDE, (UINT32)(uw * 4));
        cur->Release();
        ok = w > 0 && h > 0;
    } else ok = false;
    if (!ok) { r->Release(); return nullptr; }
    return r;
}

}  // namespace

void PreviewVideo::Impl::run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    IMFSourceReader* r = nullptr;
    uint64_t gen = 0;
    int w = 0, h = 0;
    LONG stride = 0;
    double offset = 0, end = 0;   // loop offset; end of the last frame (this pass)
    int frames_this_pass = 0;
    for (;;) {
        std::string name;
        {
            std::unique_lock<std::mutex> lk(m);
            cv.wait(lk, [&] { return quit || want_gen != gen || (r && q.size() < QUEUE); });
            if (quit) break;
            if (want_gen != gen) { gen = want_gen; name = want; }
        }
        if (!name.empty()) {   // (re)start
            if (r) { r->Release(); r = nullptr; }
            if (mf) r = open_reader(path(name), w, h, stride);
            offset = end = 0;
            frames_this_pass = 0;
            if (!r) {
                std::lock_guard<std::mutex> lk(m);
                if (gen == want_gen) failed = true;
                rt_log(0, "preview video: cannot decode %s", path(name).c_str());
            }
            continue;
        }
        DWORD idx = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* s = nullptr;
        if (FAILED(r->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &idx, &flags, &ts, &s))) flags |= MF_SOURCE_READERF_ERROR;
        if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
            if (s) s->Release();
            if (frames_this_pass == 0 || (flags & MF_SOURCE_READERF_ERROR)) {   // nothing decodable: stop
                r->Release();
                r = nullptr;
                std::lock_guard<std::mutex> lk(m);
                if (gen == want_gen) failed = true;
                continue;
            }
            offset += end;   // loop
            end = 0;
            frames_this_pass = 0;
            PROPVARIANT pv;
            PropVariantInit(&pv);
            pv.vt = VT_I8;
            pv.hVal.QuadPart = 0;
            r->SetCurrentPosition(GUID_NULL, pv);
            continue;
        }
        if (!s) continue;
        LONGLONG dur = 0;
        s->GetSampleDuration(&dur);
        Frame f;
        f.t = offset + (double)ts / 1e7;
        f.w = w; f.h = h;
        f.px.resize((size_t)w * h);
        IMFMediaBuffer* b = nullptr;
        if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) {
            BYTE* data = nullptr;
            DWORD len = 0;
            if (SUCCEEDED(b->Lock(&data, nullptr, &len))) {
                LONG as = stride < 0 ? -stride : stride;
                if ((DWORD)as * (DWORD)h <= len) {
                    for (int y = 0; y < h; y++) {
                        const uint32_t* src = (const uint32_t*)(data + (size_t)as * (size_t)(stride < 0 ? h - 1 - y : y));
                        uint32_t* dst = f.px.data() + (size_t)y * w;
                        for (int x = 0; x < w; x++) dst[x] = src[x] | 0xFF000000u;
                    }
                }
                b->Unlock();
            }
            b->Release();
        }
        s->Release();
        end = std::max(end, (double)(ts + (dur > 0 ? dur : 333333)) / 1e7);
        frames_this_pass++;
        std::lock_guard<std::mutex> lk(m);
        if (gen == want_gen) q.push_back(std::move(f));
    }
    if (r) r->Release();
    if (mf) MFShutdown();
    CoUninitialize();
}

void PreviewVideo::Impl::upload(const Frame& f) {
    if (!tex || tw != f.w || th != f.h) {
        if (srv) { srv->Release(); srv = nullptr; }
        if (tex) { tex->Release(); tex = nullptr; }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = (UINT)f.w;
        td.Height = (UINT)f.h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DYNAMIC;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex))) { tex = nullptr; return; }
        if (FAILED(dev->CreateShaderResourceView(tex, nullptr, &srv))) { tex->Release(); tex = nullptr; srv = nullptr; return; }
        tw = f.w; th = f.h;
    }
    D3D11_MAPPED_SUBRESOURCE mp;
    if (FAILED(ctx->Map(tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
    for (int y = 0; y < f.h; y++) memcpy((uint8_t*)mp.pData + (size_t)y * mp.RowPitch, f.px.data() + (size_t)y * f.w, (size_t)f.w * 4);
    ctx->Unmap(tex, 0);
    have = true;
}

void PreviewVideo::init(ID3D11Device* dev, ID3D11DeviceContext* ctx, const std::string& dir) {
    if (p) return;
    p = new Impl;
    p->dev = dev;
    p->ctx = ctx;
    p->dir = dir;
}

PreviewVideo::~PreviewVideo() {
    if (!p) return;
    if (p->worker.joinable()) {
        { std::lock_guard<std::mutex> lk(p->m); p->quit = true; }
        p->cv.notify_all();
        p->worker.join();
    }
    if (p->srv) p->srv->Release();
    if (p->tex) p->tex->Release();
    delete p;
}

bool PreviewVideo::has(const std::string& course) {
    if (!p || course.empty()) return false;
    auto it = p->exists.find(course);
    if (it != p->exists.end()) return it->second;
    std::error_code ec;
    bool e = std::filesystem::exists(std::filesystem::path(p->path(course)), ec);
    p->exists[course] = e;
    return e;
}

ID3D11ShaderResourceView* PreviewVideo::frame(const std::string& course) {
    if (!has(course)) return nullptr;
    Impl& d = *p;
    Clock::time_point now = Clock::now();
    if (course != d.shown || now - d.last_call > std::chrono::milliseconds(200)) {   // (re)start
        d.shown = course;
        d.started = d.have = false;
        {
            std::lock_guard<std::mutex> lk(d.m);
            d.want = course;
            d.want_gen++;
            d.q.clear();
            d.failed = false;
        }
        if (!d.worker.joinable()) d.worker = std::thread([&d] { d.run(); });
        d.cv.notify_all();
    }
    d.last_call = now;
    Frame show;
    bool got = false;
    {
        std::lock_guard<std::mutex> lk(d.m);
        if (d.failed) return nullptr;
        if (!d.q.empty() && !d.started) {
            d.start = now - std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(d.q.front().t));
            d.started = true;
        }
        double t = std::chrono::duration<double>(now - d.start).count();
        while (d.started && !d.q.empty() && d.q.front().t <= t) {
            show = std::move(d.q.front());
            d.q.pop_front();
            got = true;
        }
    }
    if (got) {
        d.cv.notify_all();
        d.upload(show);
    }
    return d.have ? d.srv : nullptr;
}
