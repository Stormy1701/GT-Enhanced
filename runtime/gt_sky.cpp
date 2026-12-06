// Race sky (GTMAIN). 0x8001C108 (view, ot, model) draws the course's sky
// with 0x8001A758 and then 0x8001A0E0. The sky is a model of its own
// ("@(#)GT-SKY" in the course data, at *(0x8008F260)): int16 vertices in
// world orientation (Y up) and polygon records that carry ready-made GPU
// packets, so the game only writes projected XY into them. Flat / Gouraud
// polygons make a low dome; 4-bit textured quads make the ring of distant
// mountains or skyline around the horizon. Everything is linked into the two
// deepest ordering-table entries: ot + 4 (the sky / ground fills from the
// packet arena, then the dome) and ot (the ring), with only the camera's
// rotation (view+64, row 2 negated for the GTE) and no translation.
//
// The HD sky (render_d3d11.cpp, hd/sky_<course>.png from tools/hd_sky.py)
// replaces the fills and the dome with one panorama looked up per pixel and
// keeps the ring. This hook records, per ordering table, the camera the sky
// was projected with, for when that list reaches the renderer.
//
// Debug: GT_SKYLOG=1 writes the model of the course raced to sky_<course>.bin
// (tools/sky_model.py turns it into a reference panorama).
#include "rt.h"
#include "gt_sky.h"
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <string>

std::string gt_course_name();
extern "C" uint32_t gte_cfc2(CPU*, int r);

namespace {
constexpr uint32_t SKY_MODEL_PTR = 0x8008F260;

struct Slot {
    uint32_t ot = 0;          // physical address of the ordering table's ring entry
    uint64_t frame = 0;       // vblank count when it was drawn
    GtSkyView view;
};
Slot slots[4];   // 0 / 1: the race view (one per ordering table), 2 / 3: the rear-view mirror
int next_slot, next_mirror_slot;

void record(Slot& s, uint32_t view, uint32_t ot, CPU* c);

std::string course_seen;
char sky_name[64];

// COURSE.DAT name -> the sky's file stem: the course itself without its
// variant prefix (arcade_, 2p_, hifi_, rev_); licence tests and test builds
// race on the courses they are cut from.
void update_name() {
    std::string n = gt_course_name();
    if (n == course_seen) return;
    course_seen = n;
    for (const char* p : {"arcade_", "2p_", "hifi_", "rev_"})
        if (n.rfind(p, 0) == 0) n = n.substr(strlen(p));
    if (n.rfind("rev_", 0) == 0) n = n.substr(4);
    static const struct { const char* from; const char* to; } alias[] = {
        {"HSR_lisence", "testline"}, {"DF_lisence", "test_in2"},   {"DF_lisence_2", "test_in2"},
        {"DF_lisence_3", "test_in2"}, {"TMt_lisence", "mountain"}, {"autumn_license", "autumn"},
        {"gv1_license", "circuit"},  {"gv2_license", "circuit"},   {"gv3_license", "circuit"},
        {"gv4_license", "circuit"},  {"rogotest", "mini"},
    };
    for (auto& a : alias)
        if (n == a.from) n = a.to;
    snprintf(sky_name, sizeof sky_name, "sky_%s", n.c_str());
    for (char* p = sky_name; *p; p++) *p = (char)tolower((unsigned char)*p);
}
}  // namespace

namespace {
void record(Slot& s, uint32_t view, uint32_t ot, CPU* c) {
    s.ot = ot & 0x1FFFFF;

    s.frame = c->cycles / CYCLES_PER_FRAME;
    // GTE rotation as 8006EAEC loads it: the view matrix with row 2 negated
    for (int k = 0; k < 9; k++) {
        float m = (float)(int16_t)mem_r16(view + 64 + 2 * k) / 4096.0f;
        s.view.m[k] = (k / 3 == 1) ? -m : m;
    }
    s.view.h = (float)(gte_cfc2(c, 26) & 0xFFFF);
    s.view.ofx = (float)(int32_t)gte_cfc2(c, 24) / 65536.0f;
    s.view.ofy = (float)(int32_t)gte_cfc2(c, 25) / 65536.0f;
    s.view.name = sky_name;
}
}  // namespace

extern "C" void hook_sky(CPU* c, RecompFunc orig) {
    uint32_t view = c->r[4], ot = c->r[5];
    orig(c);
    update_name();
    Slot& s = slots[next_slot];
    next_slot ^= 1;
    record(s, view, ot, c);

    static int logged = 0;
    if (dev_env("GT_SKYLOG") && logged < 1) {
        logged++;
        uint32_t model = mem_r32(SKY_MODEL_PTR);
        rt_log(0, "sky: course=%s (%s) ot=%08x model=%08x H=%.0f", gt_course_name().c_str(), sky_name, ot, model, s.view.h);
        if (FILE* f = fopen(("sky_" + gt_course_name() + ".bin").c_str(), "wb")) {
            for (uint32_t i = 0; i < 0x4000; i++) fputc(mem_r8(model + i), f);
            fclose(f);
        }
    }
}

// 0x8001A0E0 (view) the sky's two fills into the ordering table at view +772.
// The rear-view mirror (0x8002B694) calls only this, so its sky is a flat
// colour with no dome and no ring of hills / skyline. With full_mirror it
// first draws the dome and ring too (0x8001A758 (view, model), as 0x8001C108
// does for the race view) and records the mirror's camera, so the HD sky and
// hills replace them there as well. Free of emulated time (events frozen,
// cycles restored).
extern "C" void gtmain_8001a758(CPU* c);
void events_freeze(CPU* c);
void events_thaw(CPU* c);
constexpr uint32_t RA_MIRROR_SKY = 0x8002B7FCu, SKY_DEFAULT_MODEL = 0x800BFF9Cu;
extern "C" void hook_sky_fill(CPU* c, RecompFunc orig) {
    if (!g_cfg.full_mirror || c->r[31] != RA_MIRROR_SKY) { orig(c); return; }
    uint32_t view = c->r[4], r[32];
    std::copy(c->r, c->r + 32, r);
    uint32_t hi = c->hi, lo = c->lo;
    uint64_t cyc = c->cycles;
    events_freeze(c);
    c->r[5] = mem_r32(SKY_DEFAULT_MODEL);
    c->r[31] = RA_MIRROR_SKY;
    gtmain_8001a758(c);
    update_name();
    Slot& s = slots[2 + next_mirror_slot];
    next_mirror_slot ^= 1;
    record(s, view, mem_r32(view + 772), c);
    std::copy(r, r + 32, c->r);
    c->hi = hi; c->lo = lo;
    c->cycles = cyc;
    events_thaw(c);
    orig(c);
}

// "sky_<course>" for the course GTMAIN is loading or racing, or null.
const char* gt_sky_course_stem() {
    const char* mod = nullptr;   // the course index in RAM means nothing in the other executables
    dispatch_lookup(0x80010000u, &mod);
    if (!mod || strcmp(mod, "gtmain") != 0) return nullptr;
    update_name();
    if (strlen(sky_name) <= 4) return nullptr;
    return course_seen.empty() ? nullptr : sky_name;
}

bool gt_sky_view(uint32_t ot_entry, GtSkyView* out) {
    uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
    ot_entry &= 0x1FFFFF;
    for (const Slot& s : slots)
        if (s.ot && (ot_entry == s.ot || ot_entry == s.ot + 4) && now - s.frame <= 8 && s.view.h >= 1) {
            *out = s.view;
            return true;
        }
    return false;
}

// A new executable: no sky recorded.
void gt_sky_exec() {
    for (Slot& s : slots) s.ot = 0;
    course_seen.clear();
}
