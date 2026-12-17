// Gran Turismo specific runtime glue: executable switching and per-frame
// patches.
//
// GT is split into five executables (SCUS_941.94 boot, GTOS, GTMENU, GTMAIN,
// GTEND), all linked at 0x80010000. Each is a small stub plus an in-place,
// backwards LZ stream ("PSLZ", see tools/pslz.py). To switch, the running
// executable reads the next one into a buffer, copies a 256-byte trampoline
// onto the stack and calls it; the trampoline moves the file to its load
// address and calls BIOS Exec, whose stub then decompresses and jumps to
// 0x80010000.
//
// Code on the stack cannot be recompiled, so the dispatcher hands calls to
// that trampoline to exec_trampoline() below, which performs the whole
// sequence natively and unwinds to the top-level loop in main.cpp. Each
// executable then starts on a fresh host stack.
#include "rt.h"
#include "pgxp.h"
#include "gt_hud.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <csetjmp>
#include <cstring>
#include <vector>

bool g_in_race;
float g_pad_throttle = 1.0f, g_pad_brake = 1.0f;   // analogue travel from the pad layer (input.cpp)

// ------------------------------------------------------------------ PSLZ

// Decompress a PSLZ executable already copied to its load address. `stub_pc`
// is its header entry point (lui/ori a0 -> PSLZ header). Returns the real
// entry point, or 0 when there is no PSLZ header.
uint32_t pslz_unpack(uint32_t stub_pc, uint32_t* out_size) {
    uint32_t w0 = mem_r32(stub_pc), w1 = mem_r32(stub_pc + 4);
    if ((w0 & 0xFFFF0000u) != 0x3C040000u || (w1 & 0xFFFF0000u) != 0x34840000u) return 0;
    uint32_t hdr = ((w0 & 0xFFFF) << 16) | (w1 & 0xFFFF);
    if (mem_r32(hdr) != 0x5A4C5350u) return 0;   // "PSLZ"
    uint32_t dst_end = mem_r32(hdr + 4), size = mem_r32(hdr + 8), src_end = mem_r32(hdr + 12);
    uint32_t entry = mem_r32(hdr + 24);
    uint8_t* ram = g_ram;
    uint32_t s = src_end & 0x1FFFFF, o = dst_end & 0x1FFFFF;
    for (;;) {
        uint32_t flags = ram[s--];
        for (int k = 0; k < 8 && s < o; k++, flags >>= 1) {
            uint32_t v1 = ram[s--];
            if (!(flags & 1)) { ram[o--] = (uint8_t)v1; continue; }
            uint32_t v0 = ram[s--];
            uint32_t n = v1 + 3;
            if (v0 & 0x80) v0 = ((v0 & 0x7F) << 8) | ram[s--];
            uint32_t p = o + v0 + 1;
            while (n--) ram[o--] = ram[p--];
        }
        if (!(s < o)) break;
    }
    if (out_size) *out_size = size;
    return entry;
}

// ------------------------------------------------------------------ exec

ExecRequest g_exec;
jmp_buf g_exec_jmp;
bool g_exec_armed;

// First words of the relocatable exec trampoline (identical in all five
// executables): addiu sp,-168; sw s0,152(sp); move s0,a0; sw s1,156(sp).
static const uint32_t kTrampoline[4] = {0x27BDFF58u, 0xAFB00098u, 0x00808021u, 0xAFB1009Cu};

bool is_exec_trampoline(uint32_t target) {
    uint32_t p = target & 0x1FFFFFFFu;
    if (p >= 0x200000) return false;
    for (int i = 0; i < 4; i++)
        if (mem_r32(target + 4 * i) != kTrampoline[i]) return false;
    return true;
}

static const char* module_at_entry() {
    const char* name = nullptr;
    dispatch_lookup(0x80010000u, &name);
    return name ? name : "?";
}

// GTMAIN was started from the Arcade menus (GTOS), not GT Mode (GTMENU):
// its shared screens (results, name entry) say which. GTMAIN restarting
// itself keeps it.
static bool g_gtmain_arcade = false;
bool gtmain_from_arcade() { return g_gtmain_arcade; }

// a0 = buffer holding a PS-X EXE file, a1 = initial stack pointer.
[[noreturn]] void exec_trampoline(CPU* c) {
    const char* from = module_at_entry();
    uint32_t buf = c->r[4], stack = c->r[5];
    if (mem_r32(buf) != 0x582D5350u)   // "PS-X"
        rt_fatal("exec: buffer %08x holds no PS-X EXE", buf);
    uint32_t pc = mem_r32(buf + 0x10), gp = mem_r32(buf + 0x14);
    uint32_t taddr = mem_r32(buf + 0x18), tsize = mem_r32(buf + 0x1C);
    uint32_t bss = mem_r32(buf + 0x28), bss_size = mem_r32(buf + 0x2C);
    memmove(g_ram + (taddr & 0x1FFFFF), g_ram + ((buf + 0x800) & 0x1FFFFF), tsize);
    for (uint32_t i = 0; i < bss_size; i += 4) mem_w32(bss + i, 0);
    uint32_t size = 0;
    uint32_t entry = pslz_unpack(pc, &size);
    if (!entry) entry = pc;   // not compressed
    g_exec = {entry, gp, stack ? stack : 0x801FFF00u, 1, 0};
    // a new executable: no race on screen until it draws a track
    extern uint64_t gt_track_vblank_reset();
    gt_track_vblank_reset();
    void arcade_courses_exec();
    arcade_courses_exec();
    void gt_sky_exec();
    gt_sky_exec();
    void gt_controls_exec();
    gt_controls_exec();
    void gt_restart_exec();
    gt_restart_exec();
    void custom_race_exec(const char* mod);
    custom_race_exec(module_at_entry());
    if (!strcmp(module_at_entry(), "gtmain") && strcmp(from, "gtmain")) g_gtmain_arcade = !strcmp(from, "gtos");
    rt_log(LOG_BIOS, "exec: %08x+%x stub %08x -> %s entry %08x (%x bytes) gp=%08x sp=%08x", taddr, tsize, pc,
           module_at_entry(), entry, size, gp, g_exec.sp);
    if (!g_exec_armed) rt_fatal("exec outside the top-level loop");
    longjmp(g_exec_jmp, 1);
}

// ------------------------------------------------------------------ track draw distance
//
// GTMAIN draws the track as ~100 sections. *(0x800BC1D8) is the course
// table: +4 low half = section count, +12 = section pointers. Each section
// has, at +160, a precomputed visibility list (u16 count, then u16 entries:
// section index in the low 14 bits, a 2-bit class above). draw_sections
// (0x80025098) takes the current section's (*(0x8008F760)) list, frustum
// tests each listed section's bounding box and draws the survivors, so only
// the next few hundred metres of track ever appear.
//
// With full_track, the current section's list is swapped for the whole
// course for the duration of the call: its own entries first, then every
// other section nearest first (minus the ones extra_section_hidden drops).
// The game's frustum test still drops what is behind the camera. The list
// marks its farthest sections class 3 (the top 2 bits): for those the game
// draws only their scenery objects (0x8002720C), not the road, so the far end
// of a straight showed a gap and its gantries popped in as their sections
// moved up a class (B-1's run up to the 100 m board). They become class 2.
constexpr uint32_t COURSE_TABLE = 0x800BC1D8, CUR_SECTION = 0x8008F760;
constexpr uint32_t SEC_VIS_LIST = 160;

static int course_sections(uint32_t tab) {
    int n = (int)(mem_r32(tab + 4) & 0xFFFF);
    if (n <= 0 || n > 1024) return 0;
    for (int i = 0; i < n; i++) {
        uint32_t p = mem_r32(tab + 12 + 4 * i);
        if (p < 0x80010000u || p >= 0x80200000u) return 0;
    }
    return n;
}

// Section bounding box (draw_sections' own frustum test): at +68 (+108 when
// mirrored) four int32 (x, z) corners, then int32 y min / max at +32 / +36
// (1 unit = 1/65536 m). The view keeps the camera at +44/+48/+52 and its
// rotation at +64.
//
// Y points up. A section the game never lists for the current one is
// skipped when it lies wholly behind the camera, or when it lies wholly
// below the camera (or its floor LOWER_LEVEL under it) and is within
// NEAR_SKIP of the camera in plan view: a
// lower level of the course passing under this spot (SSR11's pit straight is
// a bridge over a later part of the lap, whose lamp tops end 13 cm under its
// deck). Its polygons average to depths near the deck's own, so they get
// sorted in front of the road the car is on: street lights straddling the
// camera plane hid the bottom of the picture, and the sections just ahead
// (wholly in front of the camera) put their supports and kerbs on the deck.
// The game's own lists never hold such sections; a level above the camera
// (driving under the bridge) is kept.
constexpr double NEAR_SKIP = 64.0 * 65536.0, LOWER_LEVEL = 8.0 * 65536.0;

static bool extra_section_hidden(uint32_t view, uint32_t sec, bool mirror) {
    uint32_t b = sec + (mirror ? 108 : 68);
    double r[3];
    for (int k = 0; k < 3; k++) r[k] = (int16_t)mem_r16(view + 64 + 12 + 2 * k);   // view-depth row
    double cx = (int32_t)mem_r32(view + 44), cy = (int32_t)mem_r32(view + 48), cz = (int32_t)mem_r32(view + 52);
    int back = 0;
    double x0 = 1e300, x1 = -1e300, z0 = 1e300, z1 = -1e300;
    for (int i = 0; i < 8; i++) {
        double x = (int32_t)mem_r32(b + 8 * (i & 3)), z = (int32_t)mem_r32(b + 8 * (i & 3) + 4);
        double y = (int32_t)mem_r32(b + ((i & 4) ? 36 : 32));
        if (r[0] * (x - cx) + r[1] * (y - cy) + r[2] * (z - cz) <= 0) back++;
        x0 = std::min(x0, x); x1 = std::max(x1, x);
        z0 = std::min(z0, z); z1 = std::max(z1, z);
    }
    if (back == 8) return true;
    // below: its top under the camera, or its floor far under it (the lower
    // road's lamps reach to just under the deck, above a bumper camera)
    if ((int32_t)mem_r32(b + 36) >= cy && (int32_t)mem_r32(b + 32) >= cy - LOWER_LEVEL) return false;
    double dx = std::max({0.0, x0 - cx, cx - x1}), dz = std::max({0.0, z0 - cz, cz - z1});
    return dx * dx + dz * dz < NEAR_SKIP * NEAR_SKIP;
}

// draw_sections sorts the listed sections into three lists of 64 (in view,
// crossing the view's edges, far) and drops whatever does not fit. With the
// whole course listed the in-view list fills wherever the view is long or
// wide (SSR11's city: ~75 sections in view), and which far sections missed
// out changed as the camera moved: buildings across the track popped in and
// out. After it returns, the sections it dropped are drawn here with its own
// test (0x8006EB94 on the box's eight corners, as it sets them up) and its
// own drawers: 0x80010154 in view, 0x80011DA0 crossing the edges. The GTE
// still holds its view set-up. The packets go on from the view's pointer
// (+952), which it has just copied to the arena's bump pointer.
extern "C" void gtmain_8006eb94(CPU* c);
extern "C" void gtmain_80010154(CPU* c);
extern "C" void gtmain_80011da0(CPU* c);
constexpr uint32_t PKT_BUMP = 0x800BFE7Cu;

static int section_class(CPU* c, uint32_t view, uint32_t sec, bool mirror) {
    uint32_t b = sec + (mirror ? 108 : 68);
    int32_t cx = (int32_t)mem_r32(view + 44), cy = (int32_t)mem_r32(view + 48), cz = (int32_t)mem_r32(view + 52);
    for (uint32_t i = 0; i < 8; i++) {
        int32_t v[3] = {(int32_t)mem_r32(b + 8 * (i & 3)) - cx, (int32_t)mem_r32(b + ((i & 4) ? 36 : 32)) - cy,
                        (int32_t)mem_r32(b + 8 * (i & 3) + 4) - cz};
        uint32_t m = 0;
        for (int32_t x : v) m |= (uint32_t)(x < 0 ? -x : x);
        int lz = 0;
        while (lz < 32 && !(m & (0x80000000u >> lz))) lz++;
        int sh = 19 - lz;
        for (int k = 0; k < 3; k++) {
            int32_t x = sh >= 0 ? v[k] >> sh : (int32_t)((uint32_t)v[k] << -sh);
            mem_w16(view + 184 + 8 * i + 2 * (uint32_t)k, (uint16_t)x);
        }
    }
    c->r[4] = view; c->r[5] = view + 184; c->r[6] = 8; c->r[31] = 0x8002530Cu;
    gtmain_8006eb94(c);
    uint32_t r = c->r[2];
    return (r & 0x1F) ? 2 : ((r >> 16) & 0x3F) ? 1 : 0;   // 0 in view, 1 crossing, 2 out
}

static void draw_overflow(CPU* c, uint32_t view, bool mirror, const std::vector<uint16_t>& ents) {
    static const bool off = dev_env("GT_NOOVERFLOW") != nullptr;   // debug: the game's 64-section cap
    if (off) return;
    uint32_t tab = mem_r32(COURSE_TABLE);
    int n = course_sections(tab);
    int count[2] = {0, 0};
    std::vector<std::pair<int, uint32_t>> late;
    for (uint16_t e : ents) {
        if ((e & 0x3FFF) >= (uint32_t)n || (e >> 14) == 3) continue;
        uint32_t sec = mem_r32(tab + 12 + 4 * (uint32_t)(e & 0x3FFF));
        int k = section_class(c, view, sec, mirror);
        if (k < 2 && ++count[k] > 64) late.push_back({k, sec});
    }
    for (auto& [k, sec] : late) {
        c->r[4] = view; c->r[5] = sec; c->r[6] = mirror ? 1u : 0u;
        c->r[31] = k ? 0x800254D8u : 0x8002550Cu;
        if (k) gtmain_80011da0(c); else gtmain_80010154(c);
    }
    if (!late.empty()) mem_w32(PKT_BUMP, mem_r32(view + 952));
    static const bool log = dev_env("GT_SECSTATS") != nullptr;
    static int worst = 0;
    if (log && (int)late.size() > worst) rt_log(0, "secstats: overflow %d (in view %d, crossing %d)", worst = (int)late.size(), count[0], count[1]);
}

// Vblank of the last track draw: the race (or its replay) is on screen.
static uint64_t track_vblank = ~0ull;
static uint64_t vblank_now(CPU* c) { return c->cycles / CYCLES_PER_FRAME; }

namespace {
struct HookProf { int k; uint64_t t0; explicit HookProf(int k_) : k(k_), t0(prof_now()) {} ~HookProf() { prof_add(k, t0); } };
}
extern "C" void hook_draw_sections(CPU* c, RecompFunc orig) {
    HookProf prof(3);
    track_vblank = c->cycles / CYCLES_PER_FRAME;
    uint32_t tab = mem_r32(COURSE_TABLE);
    int n = (tab >= 0x80010000u && tab < 0x80200000u) ? course_sections(tab) : 0;
    uint32_t cur = mem_r32(CUR_SECTION);
    if (!g_cfg.full_track || !n || cur >= (uint32_t)n) { orig(c); return; }
    uint32_t sec = mem_r32(tab + 12 + 4 * cur);
    uint32_t list = mem_r32(sec + SEC_VIS_LIST);
    if (list < 0x80010000u || list >= 0x80200000u) { orig(c); return; }
    std::vector<uint16_t> ents;
    std::vector<bool> have((size_t)n, false);
    int cnt = (int)mem_r16(list);
    for (int k = 0; k < cnt && k < 256; k++) {
        uint16_t e = (uint16_t)mem_r16(list + 2 + 2 * k);
        if ((e & 0x3FFF) < (uint32_t)n) have[e & 0x3FFF] = true;
        if ((e >> 14) == 3) e = (uint16_t)((e & 0x3FFF) | 0x8000);   // far: draw the road too (class 2)
        ents.push_back(e);
    }
    // The rest of the course, nearest to the camera first. draw_sections keeps
    // at most 64 sections in each of its three lists (in view / crossing the
    // edges / the rest) and drops the ones after that, so what it drops when a
    // long view fills a list (Grand Valley's straights) is the farthest scenery.
    uint32_t view = c->r[4];
    bool mirror = c->r[6] != 0;
    double cx = (int32_t)mem_r32(view + 44), cz = (int32_t)mem_r32(view + 52);
    std::vector<std::pair<double, uint16_t>> extra;
    for (int i = 0; i < n; i++) {
        if (have[(size_t)i]) continue;
        uint32_t si = mem_r32(tab + 12 + 4 * (uint32_t)i);
        if (extra_section_hidden(view, si, mirror)) continue;
        uint32_t b = si + (mirror ? 108 : 68);
        double d = 1e300;
        for (int k = 0; k < 4; k++)
            d = std::min(d, std::hypot((int32_t)mem_r32(b + 8 * k) - cx, (int32_t)mem_r32(b + 8 * k + 4) - cz));
        extra.push_back({d, (uint16_t)i});
    }
    std::sort(extra.begin(), extra.end());
    for (auto& e : extra) ents.push_back(e.second);
    mem_w16(EXT_SECLIST, (uint32_t)ents.size());
    for (size_t k = 0; k < ents.size(); k++) mem_w16(EXT_SECLIST + 2 + 2 * (uint32_t)k, ents[k]);
    mem_w32(sec + SEC_VIS_LIST, EXT_SECLIST);
    // The extra sections must not cost emulated time, or the game (which
    // runs its simulation against the CPU budget) slows down: keep only the
    // share of the cycles that the original list stands for. The whole course
    // can take several vblanks of emulated time, so events stay frozen while
    // it draws; otherwise vblank interrupts land mid-draw, the game counts
    // them and drops simulation steps even though the time is given back.
    // The GTE projects past its 32767-unit depth limit (gte.cpp g_gte_far).
    extern bool g_gte_far;
    uint64_t c0 = c->cycles;
    events_freeze(c);
    static const bool stats = dev_env("GT_SECSTATS") != nullptr;   // debug: the game's own count print (class lists)
    if (stats) mem_w8(0x8008FC28, 1);
    g_gte_far = true;
    orig(c);
    uint32_t flags = c->r[2];
    draw_overflow(c, view, mirror, ents);
    c->r[2] = flags;   // (the sections' object flags: the course objects drawn next)
    g_gte_far = false;
    static unsigned stat_n;
    if (stats && ++stat_n % 20 == 0) {
        uint32_t fr = c->r[29] - 920;   // the call's frame: the print's arguments are still there
        int cls[4] = {};
        std::string c3;
        for (int k = 0; k < cnt; k++) {
            cls[ents[(size_t)k] >> 14]++;
            if (ents[(size_t)k] >> 14 == 3) c3 += " " + std::to_string(ents[(size_t)k] & 0x3FFF);
        }
        rt_log(0, "secstats: sec %u list %d (class 0-3: %d %d %d %d;%s) extra %d -> in %d crossing %d other %d", cur, cnt,
               cls[0], cls[1], cls[2], cls[3], c3.c_str(), (int)ents.size() - cnt, (int)mem_r32(fr + 16), (int)mem_r32(fr + 20),
               (int)mem_r32(fr + 24));
    }
    uint64_t used = c->cycles - c0;
    if (!ents.empty()) c->cycles = c0 + used * (uint64_t)cnt / ents.size();
    events_thaw(c);
    mem_w32(sec + SEC_VIS_LIST, list);
}

// GPU packets go to one of two 128 KB arenas (bases 0x800BFE88[2], size
// 0x800BFE78) through a bump pointer at 0x800BFE7C with its limit at
// 0x800BFE80; set_buffer (0x8007029C, a0 = 0/1) selects one each frame.
// Nothing checks the limit, and the second arena ends 18 KB below the stack:
// the race loop's vblank task (0x8006F154, a list node in its frame) is
// overwritten when a frame overflows it (crash in 0x8007B588). The whole track
// needs several times 128 KB, and full-detail cars alone take Deep Forest II's
// start past it (147 KB), so both arenas always move to 1 MB in extension RAM.
constexpr uint32_t PKT_PTR = 0x800BFE7C, PKT_END = 0x800BFE80;

// Debug: GT_FRAMELOG logs, every 300 game frames, how many took 1/2/3/4+
// vblanks (the race runs at a steady 2; more means the race slows down).
static void frame_log(CPU* c) {
    static const bool on = dev_env("GT_FRAMELOG") != nullptr;
    if (!on) return;
    static uint64_t last;
    static unsigned hist[5], n;
    uint64_t v = c->cycles / CYCLES_PER_FRAME;
    hist[v - last < 4 ? v - last : 4]++;
    last = v;
    if (++n % 300) return;
    extern unsigned g_xa_underruns;
    rt_log(0, "framelog vblank=%llu frames of 1:%u 2:%u 3:%u 4+:%u xa_underrun=%u", (unsigned long long)v, hist[1], hist[2], hist[3], hist[4], g_xa_underruns);
    g_xa_underruns = 0;
    for (unsigned& h : hist) h = 0;
}

// The vblank the track was last drawn (~0: not since GTMAIN started).
void gt_lamps_commit();   // gt_lamps.cpp

uint64_t gt_track_last_vblank() { return track_vblank; }

uint64_t gt_track_vblank_reset() {
    track_vblank = ~0ull;
    pgxp_set_ws_active(false);
    gt_hud_reset();
    return 0;
}

extern "C" void hook_prim_buffer(CPU* c, RecompFunc orig) {
    uint32_t i = c->r[4] & 1;
    frame_log(c);
    // A new game frame starts. Widescreen is for gameplay only: the frame is
    // projected 16:9 while the track was drawn in the last few frames (races
    // run at 30 fps; a short margin rides over a frame without the track).
    // Menus, car select (which also draw 3D) and loading screens stay 4:3.
    uint64_t now = c->cycles / CYCLES_PER_FRAME;
    pgxp_set_ws_active(g_cfg.widescreen && track_vblank != ~0ull && now - track_vblank <= 8);
    gt_hud_commit(now);
    gt_lamps_commit();
    orig(c);
    uint32_t base = EXT_PRIM + i * EXT_PRIM_SIZE;
    mem_w32(PKT_PTR, base);
    mem_w32(PKT_END, base + EXT_PRIM_SIZE);
}

// ------------------------------------------------------------------ car detail
//
// The car drawer (0x800219AC) draws the body through 0x8006CB7C, which picks
// a model with 0x80070810: a u16 count at +0, then {s32 distance limit, model}
// pairs from +4, nearest first; it returns the first entry whose limit lies
// beyond the car's distance, or -1 past the last (not drawn). Each wheel is
// drawn by 0x8006D2A4 with a detail level 0-4 the car drawer derives from
// the same distance. With full_detail_cars, cars the game draws at all use
// model 0 and wheel level 0; the game's own far cut-off is kept.
constexpr uint32_t RA_CAR_BODY_LOD = 0x8006CC90, RA_CAR_WHEEL = 0x80021D14;
constexpr uint32_t RA_OBJECT_LOD = 0x8002F388;   // 0x8002F254: one course object (draw_sections' flag-bit groups)

static int car_lod_natural = -2;   // body model the game picked for the car being drawn

// Course objects the game would have culled by distance must not cost
// emulated time either (Grand Valley East went from 2 to 3 vblanks a frame):
// hook_course_objects runs the pass with events frozen and gives back the
// cycles from each rescued object's model pick to the next pick (its
// transform, frustum test and draw), or to the end of the pass.
static bool obj_pass;
static uint64_t obj_slice_start, obj_rescued_cycles;
static bool obj_slice_open;

static void obj_slice_close(CPU* c) {
    if (obj_slice_open) obj_rescued_cycles += c->cycles - obj_slice_start;
    obj_slice_open = false;
}

extern "C" void hook_course_objects(CPU* c, RecompFunc orig) {
    HookProf prof(4);
    if (!g_cfg.full_track) { orig(c); return; }
    events_freeze(c);
    obj_pass = true;
    obj_rescued_cycles = 0;
    obj_slice_open = false;
    orig(c);
    obj_slice_close(c);
    obj_pass = false;
    c->cycles -= obj_rescued_cycles;
    events_thaw(c);
}

extern "C" void hook_model_lod(CPU* c, RecompFunc orig) {
    uint32_t ra = c->r[31], table = c->r[4];
    orig(c);
    // Course objects (distance boards, gantries, the start gantry; drawn
    // after draw_sections for the flag bits of the sections it listed) have
    // one model and nothing past its limit, so with the whole track drawn
    // the Test Course's gantries still popped in a few hundred metres out.
    // With full_track they keep their farthest model; 0x8002F254's own
    // frustum test still drops what is off screen.
    if (ra == RA_OBJECT_LOD && obj_pass) {
        obj_slice_close(c);
        if ((int32_t)c->r[2] < 0 && mem_r16(table) > 0) {
            c->r[2] = mem_r16(table) - 1u;
            obj_slice_open = true;
            obj_slice_start = c->cycles;
        }
    }
    if (ra == RA_CAR_BODY_LOD) car_lod_natural = (int32_t)c->r[2];
    if (g_cfg.full_detail_cars && ra == RA_CAR_BODY_LOD && (int32_t)c->r[2] > 0) c->r[2] = 0;
}

// A full-detail car costs the emulated CPU two to three times the model the
// game picked (measured ~60k vs ~25k cycles for its farthest model), which
// pushes busy race frames past two vblanks and slows the race. Cars that were
// upgraded are charged a third of their cycles, with events frozen while they
// draw so no vblank lands in the uncharged part (see hook_draw_sections).
extern "C" void hook_car_draw(CPU* c, RecompFunc orig) {
    HookProf prof(5);
    if (!g_cfg.full_detail_cars) { orig(c); return; }
    car_lod_natural = -2;
    uint64_t c0 = c->cycles;
    events_freeze(c);
    orig(c);
    if (car_lod_natural > 0) c->cycles = c0 + (c->cycles - c0) / 3;
    events_thaw(c);
}

// GTOS 0x80023C0C (course) -> 1 when that Arcade course can be picked. Courses
// 0-3 always can; 4-7 unlock from the clear flags in the system data
// (0x80081778 + 4 * course). The 8-11 queries gate other rewards and are left
// alone. Testing option: only the answer changes, nothing is written to the save.
extern "C" void hook_course_unlocked(CPU* c, RecompFunc orig) {
    uint32_t course = c->r[4];
    orig(c);
    if (g_cfg.unlock_all_tracks && course < 8) c->r[2] = 1;
}

extern "C" void hook_wheel_lod(CPU* c, RecompFunc orig) {
    if (g_cfg.full_detail_cars && c->r[31] == RA_CAR_WHEEL) c->r[6] = 0;
    orig(c);
}

// ------------------------------------------------------------------ scenery precision
//
// Track scenery is drawn per section by 0x8002720C: 0x80026E78 (view, section)
// loads the GTE transform, then 0x800267B4 draws the section's objects.
// The translation is built from a camera term the section drawer computes
// once per frame into view+896: LLM (the view matrix at view+64) times
// (camera - base) >> 8, base = camera & ~0xFFFFF (view+884). The shift drops
// the camera's sub-unit position and the GTE truncates the product, so as the
// camera glides every object steps by whole units, several pixels at 1440p
// close to the car (walls and trees wobbling). view+42 is the scale shift the
// object was given for its distance (rotation and translation >> shift).
//
// After the game builds the transform, the exact camera term replaces the
// truncated one in the translation handed to geometry correction; the game's
// own integer results are untouched.
void gte_precise_tr(const double* tr);

extern "C" void hook_object_xform(CPU* c, RecompFunc orig) {
    uint32_t view = c->r[4];
    orig(c);
    if (!g_cfg.pgxp) return;
    int sh = (int16_t)mem_r16(view + 42);
    if (sh < 0 || sh > 15) return;
    double cam_p[3];
    for (int i = 0; i < 3; i++) {
        double t = 0;
        int64_t ti = 0;
        for (int j = 0; j < 3; j++) {
            int32_t d = (int32_t)mem_r32(view + 44 + 4 * j) - (int32_t)mem_r32(view + 884 + 4 * j);
            int16_t m = (int16_t)mem_r16(view + 64 + 2 * (3 * i + j));
            t += m * (d / 256.0);
            ti += (int64_t)m * (int16_t)(d >> 8);
        }
        cam_p[i] = t / 4096.0;
        // only when view+896 really is this term (other callers set up differently)
        if ((int32_t)(ti >> 12) != (int32_t)mem_r32(view + 896 + 4 * i)) return;
    }
    double tr[3];
    for (int i = 0; i < 3; i++)
        tr[i] = (int32_t)mem_r32(view + 84 + 4 * i) + ((int32_t)mem_r32(view + 896 + 4 * i) - cam_p[i]) / (1 << sh);
    gte_precise_tr(tr);
}

// ------------------------------------------------------------------ per frame

void custom_race_vblank();
void fe_vblank();
void hooks_vblank() { custom_race_vblank(); fe_vblank(); }


