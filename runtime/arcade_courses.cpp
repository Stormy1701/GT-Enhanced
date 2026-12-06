// Extra Arcade courses: Special Stage Route 11, Autumn Ring Mini and the
// sunset coast road, and the Test Course.
//
// The disc carries Arcade builds of SSR11 and Mini (COURSE.DAT "arcade_outbahn"
// and "arcade_mini", next to "arcade_rev_outbahn" and the 2P builds), but the
// Arcade course menu stops at the eight regular courses; only the Hi-Fi time
// trial (Arcade mode 6) reaches SSR11. COURSE.DAT also holds "end", a 1.1 mile
// loop of seaside road at sunset that no executable names, with no Arcade or
// 2P build and no map: GTMAIN's "arcade_" / "2p_" lookups fall back to the
// plain course for it (the 2P one already does). They are added as courses 9,
// 10 and 11 for single race, time trial and 2 player battle; the Test Course
// ("speed", the same: plain course only) as course 12.
//
// GTOS (course select). Everything the menu does is indexed by the cursor, and
// indices 8-10 run past each table:
//   - course menu 0x8004E2C4 {count, cursor, .., +8 items}: its 8 items
//     (0x8004E264, 12 bytes: flags, number badge, name) are copied to
//     extension RAM with the two extra ones, and the menu is pointed there;
//   - lengths 0x8004E244[8-11] land on item 0's three words and item 1's flags, unused once the
//     menu reads the copy (the originals are put back for the game);
//   - course file names 0x8004DC34[8-10] (the zero after the table, then the
//     Hi-Fi table) are laid over for the call that looks the course up;
//   - preview course id 0x8004E23C[i], picture 36 + i and course map
//     0x80078800 + 16 * i: SSR11 takes the Hi-Fi list's (course 8, picture
//     46, map 0x800787C0). Mini has none: it takes Autumn Ring's preview id
//     and picture (same venue). The coast road has neither (the panel is left
//     dark: no preview video, its still picture cleared). Their maps are drawn from the track geometry into the Hi-Fi
//     Clubman R5 and SSR5 map cells, which only Hi-Fi mode shows (put back when
//     Hi-Fi mode opens);
//   - number badges 9-11 are made in free cells of the badge sheet;
//   - records 0x8001AE8C reads slot i of an 8-slot table: the course's own
//     records are laid over that spot for the call.
// Each opens like the other bonus courses: when the course four places before
// it is cleared at every difficulty (SSR11: Autumn Ring, Mini: Deep Forest,
// coast road: Special Stage Route 5).
//
// GTMAIN (race). It maps the course to a slot of its own 8-course list
// (0x80091A88), and the slot indexes the save data (records, clear flags) and
// the per-course race parameters. None of these is in the list (-1), so each
// borrows the slot of a similar course (SSR11: Special Stage Route 5, the other
// city circuit; Mini: Autumn Ring; coast road: Deep Forest): the owner's save fields are put aside for
// the session and the course's own are put in their place. The save data
// travels between executables (and from the race to its results screen) in
// SPU RAM, read by 0x80069F1C and written by 0x8006A118; what goes out there
// always carries the owner's own fields. The extra courses' records and clear
// flags live in saves/<course>_arcade.bin; the memory card save is untouched.
#include "rt.h"
#include "render.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

const char* custom_race_course();   // custom_race.cpp: COURSE.DAT name of a Custom Race in GTMAIN, or null
const char* custom_race_title();
void custom_race_save_loaded();

namespace {

// GTOS
constexpr uint32_t OS_MODE = 0x80078881;          // 0 single race, 1 time trial, 2 2P battle, 6 Hi-Fi
constexpr uint32_t OS_PICKED = 0x8007888D;        // course menu index picked
constexpr uint32_t OS_MENU = 0x8004E2C4;          // course menu: +0 count, +1 cursor, +8 items
constexpr uint32_t OS_ITEMS = 0x8004E264;         // 8 x {u32 flags, u32 badge, u32 name}
constexpr uint32_t OS_NAMES = 0x8004DC34;         // course file names [8], then 0, then the Hi-Fi names
constexpr uint32_t OS_LENGTHS = 0x8004E244;       // length strings [8]
constexpr uint32_t OS_HIFI_ITEMS = 0x8004E2E4;    // Hi-Fi: Clubman R5, SSR5, SSR11
constexpr uint32_t OS_HIFI_LENGTHS = 0x8004E2D8;
constexpr uint32_t OS_MAPS = 0x80078800, OS_HIFI_MAPS = 0x800787A0;   // 16-byte map sprites
constexpr uint32_t OS_PICTURES = 0x80078890;      // -> picture archive: +16 + 12 * n {offset, ?, size}
constexpr uint32_t PIC_ARCADE = 36;               // course pictures 36 + i (Hi-Fi 44 + i)
constexpr uint8_t ITEM_LOCKED = 0x40;
constexpr int BASE_COURSES = 8;

// extension RAM
constexpr uint32_t EXT_ITEMS = EXT_ARCADE;                  // 10 menu items
constexpr uint32_t EXT_STRINGS = EXT_ARCADE + 0x100;        // 64 bytes per extra course
constexpr uint32_t EXT_SPRITES = EXT_ARCADE + 0x200;        // 16 bytes per sprite

// Arcade save fields per course slot (GTOS addresses; GTMAIN's copy is +SAVE_MAIN)
constexpr uint32_t SAVE_MAIN = 0x49FE0;
struct Field { uint32_t base, stride; };
constexpr Field F_A = {0x80080214, 56}, F_B = {0x80080E8C, 40},   // B: single race records
                F_C = {0x80080FCC, 180}, F_D = {0x80081788, 4};   // C: time trial records, D: clear flags
constexpr Field kFields[] = {F_A, F_B, F_C, F_D};
constexpr uint32_t REC_SIZE = 56 + 40 + 180 + 4;
constexpr uint32_t OFF_B = 56, OFF_C = 96;        // in a REC_SIZE buffer: A, B, C, D

// GTMAIN
constexpr uint32_t MAIN_SAVE_BUF = 0x800C4C30;    // save data block exchanged with SPU RAM
constexpr uint32_t MAIN_COURSE_FILE = 0x800B63EC; // COURSE.DAT index of the course raced
constexpr uint32_t EXT_MAIN_TITLE = EXT_ARCADE + 0x300;   // its long name, for courses without one
constexpr uint32_t MAIN_NAMES = 0x800C0C38, MAIN_NAME_COUNT = 0x800C0C2C;   // COURSE.DAT names (Pascal strings)

// Autumn Ring Mini's section start points (metres, X / Z), from the course geometry.
const int16_t kMiniPath[][2] = {
    {401, 136}, {401, 115}, {401, 95}, {399, 88}, {394, 82}, {380, 73}, {366, 64}, {362, 59}, {360, 54},
    {360, 34}, {360, 14}, {360, -6}, {361, -11}, {363, -15}, {384, -34}, {404, -53}, {409, -59}, {410, -66},
    {410, -97}, {410, -128}, {408, -141}, {403, -152}, {393, -161}, {382, -167}, {369, -169}, {344, -169},
    {320, -169}, {295, -169}, {270, -169}, {245, -169}, {221, -169}, {196, -169}, {171, -169}, {146, -169},
    {122, -169}, {110, -166}, {101, -158}, {98, -146}, {101, -135}, {109, -126}, {142, -108}, {175, -90},
    {196, -78}, {216, -66}, {236, -54}, {248, -42}, {253, -25}, {249, -8}, {237, 5}, {220, 16}, {203, 27},
    {193, 34}, {183, 41}, {178, 48}, {176, 56}, {178, 63}, {181, 69}, {189, 84}, {198, 97}, {209, 110},
    {221, 121}, {229, 126}, {236, 131}, {262, 146}, {289, 156}, {317, 161}, {346, 162}, {375, 159},
    {382, 156}, {390, 153}, {398, 146},
};

// The sunset coast road ("end").
const int16_t kEndPath[][2] = {
    {249, 143}, {235, 167}, {220, 189}, {202, 210}, {182, 229}, {160, 246}, {137, 261}, {112, 273}, {86, 283},
    {60, 290}, {32, 295}, {5, 297}, {-23, 296}, {-50, 293}, {-77, 286}, {-103, 277}, {-128, 266}, {-152, 252},
    {-174, 236}, {-195, 218}, {-214, 198}, {-231, 176}, {-245, 152}, {-257, 128}, {-267, 103}, {-274, 77},
    {-279, 50}, {-281, 23}, {-281, -4}, {-278, -31}, {-273, -58}, {-265, -84}, {-255, -109}, {-243, -133},
    {-228, -156}, {-212, -177}, {-193, -197}, {-173, -215}, {-151, -231}, {-128, -245}, {-103, -257},
    {-78, -266}, {-52, -273}, {-25, -278}, {2, -280}, {29, -279}, {56, -276}, {83, -270}, {108, -262},
    {133, -251}, {157, -238}, {179, -223}, {200, -205}, {219, -186}, {236, -165}, {251, -142}, {263, -118},
    {274, -93}, {281, -67}, {286, -40}, {289, -13}, {288, 14}, {286, 41}, {280, 68}, {272, 94}, {262, 119},
};

struct Path { const int16_t (*pts)[2]; int n; };
template <size_t N> constexpr Path path_of(const int16_t (&p)[N][2]) { return {p, (int)N}; }

constexpr uint8_t NO_PREVIEW = 0xFF;

struct Extra {
    const char* file;        // COURSE.DAT name without "arcade_"
    const char* title;       // menu name (nullptr: the Hi-Fi list's)
    const char* length;      // (nullptr: the Hi-Fi list's)
    int hifi;                // index in the Hi-Fi lists, -1 none
    uint8_t preview_id;      // course preview video (0x8004E23C values; 8 = SSR11), NO_PREVIEW none
    int picture;             // course picture, -1 none
    int slot;                // GTMAIN slot borrowed
    const char* rec_file;
    bool arcade_build;       // COURSE.DAT has "arcade_" + file
    Path path;               // map drawn from these (hifi < 0)
    int map_cell;            // into this Hi-Fi map cell
};
const Extra kExtras[] = {
    {"outbahn", nullptr, nullptr, 2, 8, 46, 6, "ssr11_arcade.bin", true, {}, -1},
    {"mini", "AUTUMN RING MINI", "0.780mi", -1, 4, 40, 4, "autumn_mini_arcade.bin", true, path_of(kMiniPath), 0},
    {"end", "SUNSET COAST ROAD", "1.119mi", -1, NO_PREVIEW, -1, 5, "sunset_coast_arcade.bin", false, path_of(kEndPath), 1},
    // the Test Course (GT mode's machine test oval): no Arcade build, no map cell (the redrawn
    // course screen and the HD HUD draw its map from the geometry)
    {"speed", "TEST COURSE", "3.257mi", -1, NO_PREVIEW, -1, 0, "test_course_arcade.bin", false, {}, -1},
};
constexpr int N_EXTRA = (int)(sizeof kExtras / sizeof kExtras[0]);

int8_t os_mode() { return (int8_t)mem_r8(OS_MODE); }
bool os_menu_extended() { return mem_r32(OS_MENU + 8) == EXT_ITEMS; }

// Extra course at a course menu index of the Arcade (not Hi-Fi) menu, or nullptr.
const Extra* os_extra(uint32_t index) {
    if (!g_cfg.arcade_extra || os_mode() == 6 || !os_menu_extended()) return nullptr;
    if (index < (uint32_t)BASE_COURSES || index >= (uint32_t)(BASE_COURSES + N_EXTRA)) return nullptr;
    return &kExtras[index - BASE_COURSES];
}
const Extra* os_cursor_extra() { return os_extra(mem_r8(OS_MENU + 1)); }

uint32_t ext_string(int k, int which) { return EXT_STRINGS + 64 * (uint32_t)k + 24 * (uint32_t)which; }
void put_string(uint32_t a, const char* s) {
    do mem_w8(a++, (uint8_t)*s); while (*s++);
}

// ---------------------------------------------------------------- records

struct Records {
    uint8_t data[REC_SIZE];
    bool loaded = false;
};
Records g_rec[N_EXTRA];
const char kMagic[8] = {'G', 'T', 'A', 'R', 'C', 'X', 'C', 1};
const char kMagicOld[8] = {'G', 'T', 'S', 'S', 'R', '1', '1', 1};

std::string rec_path(int k) { return g_cfg.save_dir + "/" + kExtras[k].rec_file; }

uint8_t* rec(int k) {
    Records& r = g_rec[k];
    if (r.loaded) return r.data;
    r.loaded = true;
    memset(r.data, 0, REC_SIZE);   // empty records and flags are all zero
    if (FILE* f = fopen(rec_path(k).c_str(), "rb")) {
        char m[8];
        uint8_t buf[REC_SIZE];
        if (fread(m, 1, 8, f) == 8 && (!memcmp(m, kMagic, 8) || !memcmp(m, kMagicOld, 8)) &&
            fread(buf, 1, REC_SIZE, f) == REC_SIZE)
            memcpy(r.data, buf, REC_SIZE);
        fclose(f);
    }
    return r.data;
}

void rec_save(int k) {
    std::string path = rec_path(k), tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return;
    bool ok = fwrite(kMagic, 1, 8, f) == 8 && fwrite(g_rec[k].data, 1, REC_SIZE, f) == REC_SIZE;
    ok = fclose(f) == 0 && ok;
    if (ok) { remove(path.c_str()); rename(tmp.c_str(), path.c_str()); }
    else remove(tmp.c_str());
}

// slot <-> buffer, all four fields
void slot_read(uint32_t delta, int slot, uint8_t* out) {
    for (const Field& f : kFields) {
        uint32_t a = f.base + delta + f.stride * (uint32_t)slot;
        for (uint32_t i = 0; i < f.stride; i++) *out++ = (uint8_t)mem_r8(a + i);
    }
}
void slot_write(uint32_t delta, int slot, const uint8_t* in) {
    for (const Field& f : kFields) {
        uint32_t a = f.base + delta + f.stride * (uint32_t)slot;
        for (uint32_t i = 0; i < f.stride; i++) mem_w8(a + i, *in++);
    }
}

// ---------------------------------------------------------------- VRAM art

// A rectangle of a 4-bit texture page at VRAM (bx, by), texel (u, v), w a multiple of 4.
struct Tex4 {
    int bx = 0, by = 0, u = 0, v = 0, w = 0, h = 0;
    std::vector<uint16_t> px;   // (w / 4) x h halfwords
    void read() { px.assign((size_t)(w / 4) * h, 0); g_renderer->vram_read(bx + u / 4, by + v, w / 4, h, px.data()); }
    void write() const { g_renderer->vram_write(bx + u / 4, by + v, w / 4, h, px.data(), false, false); }
    int get(int i, int j) const { return (px[(size_t)j * (w / 4) + i / 4] >> (4 * (i % 4))) & 15; }
    void set(int i, int j, int t) {
        uint16_t& p = px[(size_t)j * (w / 4) + i / 4];
        p = (uint16_t)((p & ~(15 << (4 * (i % 4)))) | (t << (4 * (i % 4))));
    }
    bool blank() const { return std::all_of(px.begin(), px.end(), [](uint16_t p) { return p == 0; }); }
};
Tex4 sprite_tex(uint32_t sprite, int w, int h) {
    uint32_t tp = mem_r32(sprite);
    Tex4 t;
    t.bx = (int)(tp & 15) * 64; t.by = (int)((tp >> 4) & 1) * 256;
    t.u = (int)mem_r8(sprite + 4); t.v = (int)mem_r8(sprite + 5); t.w = w; t.h = h;
    return t;
}
bool four_bit(uint32_t sprite) { return (mem_r32(sprite) & 0x180) == 0 && (mem_r8(sprite + 4) & 3) == 0; }
void copy_sprite(uint32_t dst, uint32_t src) {
    for (uint32_t i = 0; i < 16; i += 4) mem_w32(dst + i, mem_r32(src + i));
}

// Number badges: 16x16 sprites {u32 tpage, u8 u, u8 v, u16 clut, w, h, w, h}
// on a 4-bit page; the sheet has 1-8. 9 is the 6 turned half a turn; 10 is drawn
// in the same style (white digits, grey edges) on the 8's box. Each goes in a
// free cell of the sheet.
constexpr int BADGE_6 = 5, BADGE_8 = 7;           // items with those badges
constexpr int BADGE_CELL[N_EXTRA][2] = {{0xF0, 0xD0}, {0xF0, 0xE0}, {0xE0, 0xE0}, {0xE0, 0xD0}};

Tex4 badge_art(int k, uint32_t six, uint32_t eight) {
    Tex4 src = sprite_tex(k == 0 ? six : eight, 16, 16);
    src.read();
    Tex4 out = src;
    if (k == 0) {
        for (int j = 0; j < 16; j++)
            for (int i = 0; i < 16; i++) out.set(15 - i, 15 - j, src.get(i, j));
        return out;
    }
    // 10, 11, 12: the box (border rows, the striped ground of row 1), then the digits
    for (int j = 1; j < 15; j++)
        for (int i = 0; i < 16; i++) out.set(i, j, src.get(i, 1));
    const int second = 9 + k;   // 10, 11, 12
    auto ink = [second](int i, int j) {
        if (j < 2 || j > 13) return false;
        auto one = [&](int x) { return i == x + 1 || i == x + 2 || (i == x && j == 3); };
        if (one(3)) return true;
        if (second == 11) return one(8);
        if (second == 12)   // 2: top bar, right side, a diagonal, bottom bar
            return (j <= 3 && i >= 8 && i <= 11) || (j == 3 && i == 7) || (j >= 3 && j <= 7 && (i == 11 || i == 12)) ||
                   (j >= 8 && j <= 11 && (i == 19 - j || i == 20 - j)) || (j >= 12 && i >= 7 && i <= 12);
        if (j == 2 || j == 13) return i >= 8 && i <= 11;         // 0
        return i == 7 || i == 8 || i == 11 || i == 12;
    };
    for (int j = 1; j < 15; j++)
        for (int i = 1; i < 14; i++) {
            if (ink(i, j)) { out.set(i, j, 1); continue; }
            bool side = ink(i - 1, j) || ink(i + 1, j) || ink(i, j - 1) || ink(i, j + 1);
            bool corner = ink(i - 1, j - 1) || ink(i + 1, j - 1) || ink(i - 1, j + 1) || ink(i + 1, j + 1);
            if (side) out.set(i, j, 4);
            else if (corner) out.set(i, j, 6);
        }
    return out;
}

// Put `art` in the cell at (u, v) of the badge page when the cell is free (or
// already holds it); true when the cell holds it.
bool place_badge(uint32_t like, int u, int v, Tex4 art) {
    Tex4 cell = sprite_tex(like, 16, 16);
    cell.u = u; cell.v = v;
    if (cell.bx + (u + 16) / 4 > 1024) return false;
    cell.read();
    art.bx = cell.bx; art.by = cell.by; art.u = u; art.v = v;
    if (cell.px == art.px) return true;
    if (!cell.blank()) return false;
    art.write();
    return true;
}

// Course maps: 120x88 cells, 4-bit, palette of the Hi-Fi SSR11 map: 8-14 the
// track (dark to bright), 15 the start line, 1-4 the chequered flag. World X
// and Z both run backwards on screen, X drawn at 0.82 of the Z scale.
constexpr int MAP_W = 120, MAP_H = 88;
constexpr uint32_t MAP_SSR11 = OS_HIFI_MAPS + 16 * 2;   // palette and flag of the drawn maps
uint32_t map_cell(int cell) { return OS_HIFI_MAPS + 16 * (uint32_t)cell; }   // Hi-Fi Clubman R5 / SSR5 cells
std::vector<uint16_t> g_map_saved[2];                   // what the game had in those cells
bool g_map_drawn[2];
bool g_blank_picture;                                   // the picture being loaded is cleared

Tex4 draw_map(int cell, const Path& path, const Tex4& ssr11) {
    Tex4 t = sprite_tex(map_cell(cell), MAP_W, MAP_H);
    t.px.assign((size_t)(MAP_W / 4) * MAP_H, 0);
    const int n = path.n;
    std::vector<float> x(n), y(n);
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int i = 0; i < n; i++) {
        x[i] = -path.pts[i][0] * 0.82f;
        y[i] = -(float)path.pts[i][1];
        x0 = std::min(x0, x[i]); x1 = std::max(x1, x[i]); y0 = std::min(y0, y[i]); y1 = std::max(y1, y[i]);
    }
    const float cx = 58, cy = 40;
    float s = std::min(92.0f / (x1 - x0), 56.0f / (y1 - y0));
    for (int i = 0; i < n; i++) {
        x[i] = cx + (x[i] - (x0 + x1) / 2) * s;
        y[i] = cy + (y[i] - (y0 + y1) / 2) * s;
    }
    // smooth closed path (Catmull-Rom, 4 steps per section)
    std::vector<float> px, py;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 4; k++) {
            float u = k / 4.0f, u2 = u * u, u3 = u2 * u;
            int a = (i + n - 1) % n, b = i, c = (i + 1) % n, d = (i + 2) % n;
            auto cr = [&](const std::vector<float>& v) {
                return 0.5f * (2 * v[b] + (-v[a] + v[c]) * u + (2 * v[a] - 5 * v[b] + 4 * v[c] - v[d]) * u2 +
                               (-v[a] + 3 * v[b] - 3 * v[c] + v[d]) * u3);
            };
            px.push_back(cr(x)); py.push_back(cr(y));
        }
    const int m = (int)px.size();
    auto seg_dist = [](float qx, float qy, float ax, float ay, float bx, float by) {
        float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
        float u = l > 0 ? std::clamp(((qx - ax) * dx + (qy - ay) * dy) / l, 0.0f, 1.0f) : 0;
        return std::hypot(qx - ax - u * dx, qy - ay - u * dy);
    };
    for (int j = 0; j < MAP_H; j++)
        for (int i = 0; i < MAP_W; i++) {
            float d = 1e9f;
            for (int k = 0; k < m; k++)
                d = std::min(d, seg_dist(i + 0.5f, j + 0.5f, px[k], py[k], px[(k + 1) % m], py[(k + 1) % m]));
            int v = d < 0.7f ? 14 : d < 1.2f ? 13 : d < 1.6f ? 11 : d < 2.0f ? 9 : d < 2.4f ? 8 : 0;
            if (v) t.set(i, j, v);
        }
    // start: a white line across the track and an arrow along it on the outside,
    // the flag on the inside
    float sx = x[0], sy = y[0], dx = x[1] - x[0], dy = y[1] - y[0], dl = std::hypot(dx, dy);
    dx /= dl; dy /= dl;
    float nx = -dy, ny = dx;
    if ((sx + nx - cx) * nx + (sy + ny - cy) * ny < 0) { nx = -nx; ny = -ny; }   // away from the middle
    auto dot = [&](float fx, float fy) {
        int i = (int)std::floor(fx), j = (int)std::floor(fy);
        if (i >= 0 && i < MAP_W && j >= 0 && j < MAP_H) t.set(i, j, 15);
    };
    for (float k = -3; k <= 8; k += 0.5f) dot(sx + nx * k, sy + ny * k);
    for (float k = 0; k <= 6; k += 0.5f) dot(sx + nx * 8 + dx * k, sy + ny * 8 + dy * k);
    for (float k = 0; k <= 2; k += 0.5f) {
        dot(sx + nx * 8 + dx * (6 - k) + nx * k, sy + ny * 8 + dy * (6 - k) + ny * k);
        dot(sx + nx * 8 + dx * (6 - k) - nx * k, sy + ny * 8 + dy * (6 - k) - ny * k);
    }
    // the SSR11 map's flag: 12x8 at column 53, row 1
    int fx = (int)std::lround(sx - nx * 10 + dx * 8 - 6), fy = (int)std::lround(sy - ny * 10 + dy * 8 - 4);
    fx = std::clamp(fx, 0, MAP_W - 12); fy = std::clamp(fy, 0, MAP_H - 8);
    for (int j = 0; j < 8; j++)
        for (int i = 0; i < 12; i++) {
            int v = ssr11.get(53 + i, 1 + j);
            if (v) t.set(fx + i, fy + j, v);
        }
    return t;
}

void map_restore() {
    if (!g_renderer) return;
    for (int cell = 0; cell < 2; cell++) {
        if (!g_map_drawn[cell]) continue;
        Tex4 t = sprite_tex(map_cell(cell), MAP_W, MAP_H);
        t.px = g_map_saved[cell];
        t.write();
        g_map_drawn[cell] = false;
    }
}

// The course's map into its Hi-Fi map cell, its sprite at `sprite`; false if not drawn.
bool map_drawn(const Extra& e, uint32_t sprite) {
    const int cell = e.map_cell;
    if (!g_renderer || cell < 0 || cell > 1 || !four_bit(map_cell(cell)) || !four_bit(MAP_SSR11)) return false;
    if (!g_map_drawn[cell]) {
        Tex4 t = sprite_tex(map_cell(cell), MAP_W, MAP_H);
        t.read();
        g_map_saved[cell] = t.px;
        static Tex4 art[2];
        if (art[cell].px.empty()) {
            Tex4 ssr11 = sprite_tex(MAP_SSR11, MAP_W, MAP_H);
            ssr11.read();
            art[cell] = draw_map(cell, e.path, ssr11);
        }
        art[cell].write();
        g_map_drawn[cell] = true;
    }
    copy_sprite(sprite, map_cell(cell));
    mem_w16(sprite + 6, mem_r16(MAP_SSR11 + 6));   // the SSR11 map's palette
    return true;
}

// ---------------------------------------------------------------- GTMAIN session

int g_session = -1;          // GTMAIN racing kExtras[g_session] in a borrowed slot; -2 debug course, -1 none
uint8_t g_owner[REC_SIZE];   // the borrowed slot's own fields
uint8_t g_debug_rec[REC_SIZE];

uint8_t* session_fields() { return g_session >= 0 ? rec(g_session) : g_debug_rec; }
int session_slot() { return kExtras[g_session >= 0 ? g_session : 0].slot; }

void session_swap_in() {
    slot_read(SAVE_MAIN, session_slot(), g_owner);
    slot_write(SAVE_MAIN, session_slot(), session_fields());
}

std::string main_course_name(uint32_t index) {
    uint32_t p = mem_r32(MAIN_NAMES);
    int n = (int16_t)mem_r16(MAIN_NAME_COUNT);
    if (index >= (uint32_t)n || index > 255) return {};
    for (uint32_t i = 0; i < index; i++) p += mem_r8(p) + 1;
    std::string s;
    for (uint32_t k = 1, len = mem_r8(p); k < len; k++) s += (char)mem_r8(p + k);
    return s;
}

// The course a Custom Race (custom_race.cpp) or GT_ARCADE_COURSE names, or null.
const char* course_override_name() {
    if (const char* c = custom_race_course()) return c;
    return dev_env("GT_ARCADE_COURSE");
}

// Debug: GT_ARCADE_COURSE=<COURSE.DAT name> races that course in place of the
// Arcade single race / time trial course picked, in a borrowed slot with empty
// records that are not kept.
int debug_course_index() {
    const char* want = course_override_name();
    if (!want || !*want) return -1;
    int n = (int16_t)mem_r16(MAIN_NAME_COUNT);
    for (int i = 0; i < n && i < 256; i++)
        if (main_course_name((uint32_t)i) == want) return i;
    rt_log(0, "GT_ARCADE_COURSE: no course \"%s\" in COURSE.DAT", want);
    return -1;
}

}  // namespace

// GTMAIN: the COURSE.DAT name of the course being raced ("arcade_ssr5", "hifi_..."),
// empty outside GTMAIN.
std::string gt_course_name() { return main_course_name(mem_r8(MAIN_COURSE_FILE)); }

// A new executable starts with nothing swapped and the game's own VRAM.
void arcade_courses_exec() { g_session = -1; g_map_drawn[0] = g_map_drawn[1] = false; }

// GTMAIN: the course raced has no map sprite of its own (the HUD drops it).
bool arcade_course_without_map() { return g_session >= 0 && !kExtras[g_session].arcade_build; }

// 0x8006EA9C (course file) -> the course's long name (race start title, results
// screen). A course without an Arcade build has its file's own name ("END"): the
// menu name instead.
std::string g_race_course_name;   // the course being raced, for the HD results panel (gt_hud.cpp)
static void note_course_name(uint32_t file, uint32_t str) {
    if (file != mem_r8(MAIN_COURSE_FILE)) return;
    std::string n;
    for (uint32_t k = 0; k < 40; k++) {
        char ch = (char)mem_r8(str + k);
        if (!ch) break;
        n += ch;
    }
    g_race_course_name = n;
}
extern "C" void hook_course_long_name(CPU* c, RecompFunc orig) {
    uint32_t file = c->r[4];
    orig(c);
    struct Note { CPU* c; uint32_t f; ~Note() { note_course_name(f, c->r[2]); } } note{c, file};
    if (const char* t = custom_race_title(); t && file == mem_r8(MAIN_COURSE_FILE)) {
        put_string(EXT_MAIN_TITLE, t);
        c->r[2] = EXT_MAIN_TITLE;
        return;
    }
    if (!arcade_course_without_map() || file != mem_r8(MAIN_COURSE_FILE)) return;
    put_string(EXT_MAIN_TITLE, kExtras[g_session].title);
    c->r[2] = EXT_MAIN_TITLE;
}

// ------------------------------------------------------------------ GTOS

// 0x8001B344: course select setup (lock flags of courses 4-7 into the items).
extern "C" void hook_course_menu_setup(CPU* c, RecompFunc orig) {
    // item 0's three words and item 1's flags double as lengths[8-11]; give the game its own values back
    static uint32_t item0[4];
    bool extended = os_menu_extended();
    for (uint32_t i = 0; i < 4; i++) {
        if (!extended) item0[i] = mem_r32(OS_ITEMS + 4 * i);
        else mem_w32(OS_ITEMS + 4 * i, item0[i]);
    }
    orig(c);
    if (os_mode() == 6) { map_restore(); return; }
    if (!g_cfg.arcade_extra) {   // switched off on the Options screen after the menu was extended
        if (extended) {
            mem_w8(OS_MENU, (uint8_t)BASE_COURSES);
            mem_w32(OS_MENU + 8, OS_ITEMS);
            if (mem_r8(OS_MENU + 1) >= BASE_COURSES) mem_w8(OS_MENU + 1, BASE_COURSES - 1);
        }
        return;
    }
    for (uint32_t i = 0; i < BASE_COURSES * 12; i += 4) mem_w32(EXT_ITEMS + i, mem_r32(OS_ITEMS + i));
    uint32_t six = mem_r32(OS_ITEMS + BADGE_6 * 12 + 4), eight = mem_r32(OS_ITEMS + BADGE_8 * 12 + 4);
    for (int k = 0; k < N_EXTRA; k++) {
        const Extra& e = kExtras[k];
        int index = BASE_COURSES + k;
        // the course four places before opens it, cleared at all three difficulties
        bool open = g_cfg.unlock_all_tracks;
        if (!open) {
            uint32_t d = F_D.base + F_D.stride * (uint32_t)(index - 4);
            open = mem_r8(d) && mem_r8(d + 1) && mem_r8(d + 2);
        }
        uint32_t it = EXT_ITEMS + 12 * (uint32_t)index;
        mem_w32(it + 0, (mem_r32(OS_ITEMS + 7 * 12) & ~(uint32_t)ITEM_LOCKED) | (open ? 0 : ITEM_LOCKED));
        uint32_t badge = EXT_SPRITES + 16 * (uint32_t)k;
        if (g_renderer && four_bit(six) && four_bit(eight) &&
            place_badge(eight, BADGE_CELL[k][0], BADGE_CELL[k][1], badge_art(k, six, eight))) {
            copy_sprite(badge, eight);
            mem_w8(badge + 4, (uint8_t)BADGE_CELL[k][0]);
            mem_w8(badge + 5, (uint8_t)BADGE_CELL[k][1]);
            mem_w32(it + 4, badge);
        } else {
            mem_w32(it + 4, eight);
        }
        uint32_t title, length;
        if (e.hifi >= 0) {
            title = mem_r32(OS_HIFI_ITEMS + 12 * (uint32_t)e.hifi + 8);
            length = mem_r32(OS_HIFI_LENGTHS + 4 * (uint32_t)e.hifi);
        } else {
            put_string(title = ext_string(k, 0), e.title);
            put_string(length = ext_string(k, 1), e.length);
        }
        mem_w32(it + 8, title);
        mem_w32(OS_LENGTHS + 4 * (uint32_t)index, length);
    }
    mem_w8(OS_MENU, (uint8_t)(BASE_COURSES + N_EXTRA));
    mem_w32(OS_MENU + 8, EXT_ITEMS);
}

// 0x80012EEC: the picked course -> its COURSE.DAT index for the race.
extern "C" void hook_course_pick(CPU* c, RecompFunc orig) {
    uint32_t index = mem_r8(OS_PICKED);
    const Extra* e = os_extra(index);
    if (!e) { orig(c); return; }
    uint32_t a = OS_NAMES + 4 * index, keep = mem_r32(a), name = ext_string((int)(e - kExtras), 2);
    put_string(name, e->file);
    mem_w32(a, name);
    orig(c);
    mem_w32(a, keep);
}

// 0x80019758 (picture): course preview picture n into VRAM (n & 1 picks the buffer).
extern "C" void hook_course_picture(CPU* c, RecompFunc orig) {
    const Extra* e = os_cursor_extra();
    uint32_t n = c->r[4];
    if (!e || n != PIC_ARCADE + mem_r8(OS_MENU + 1)) { orig(c); return; }
    if (e->picture < 0) {
        // none: load a course picture for the same buffer with its pixels cleared (hook_archive_item).
        // Not n itself: past 46 the archive holds other, larger items (47 unpacks to 0x12E20 bytes and
        // overruns the picture buffer into the archive and the sound state behind it)
        c->r[4] = PIC_ARCADE + (n & 1);
        g_blank_picture = true;
        orig(c);
        g_blank_picture = false;
        return;
    }
    if (((uint32_t)e->picture & 1) == (n & 1)) { c->r[4] = (uint32_t)e->picture; orig(c); return; }
    // the other buffer: load n with its archive entry pointing at the picture
    uint32_t arc = mem_r32(OS_PICTURES), dst = arc + 16 + 12 * n, src = arc + 16 + 12 * (uint32_t)e->picture;
    uint32_t keep[3];
    for (uint32_t i = 0; i < 3; i++) { keep[i] = mem_r32(dst + 4 * i); mem_w32(dst + 4 * i, mem_r32(src + 4 * i)); }
    orig(c);
    for (uint32_t i = 0; i < 3; i++) mem_w32(dst + 4 * i, keep[i]);
}

// 0x8002BB54 (archive, n, dst): unpack archive item n (a TIM for pictures) into dst.
extern "C" void hook_archive_item(CPU* c, RecompFunc orig) {
    uint32_t dst = c->r[6];
    orig(c);
    if (!g_blank_picture || mem_r32(dst) != 0x10) return;
    uint32_t flags = mem_r32(dst + 4), img = dst + 8;
    if ((flags & 7) != 0 || !(flags & 8)) return;   // 4-bit pictures with a palette only
    mem_w16(dst + 20, 0x8000);                      // colour 0: black (opaque)
    img += mem_r32(dst + 8);                        // past the palette block
    uint32_t len = mem_r32(img);
    if (len < 12 || len > 0x10000) return;
    for (uint32_t i = 12; i < len; i += 4) mem_w32(img + i, 0);   // every pixel colour 0: a dark panel
}

// 0x80018B3C (course id): start the course preview video (ids as in 0x8004E23C); the
// previous one was stopped (0x80018CB4) when the cursor moved.
extern "C" void hook_course_preview(CPU* c, RecompFunc orig) {
    if (const Extra* e = os_cursor_extra()) {
        if (e->preview_id == NO_PREVIEW) {
            // none: leave it stopped, and clear its last frame (160x80, 16-bit at 448, 128)
            if (g_renderer) {
                std::vector<uint16_t> clear(160 * 80, 0);
                g_renderer->vram_write(448, 128, 160, 80, clear.data(), false, false);
            }
            return;
        }
        c->r[4] = e->preview_id;
    }
    orig(c);
}

// COURSE.DAT name (without "arcade_") of the Arcade course menu entry `index`
// (testline, mountain, ..., outbahn, mini, end), or "" (Hi-Fi menu / none).
std::string arcade_course_file(int index) {
    if (index < 0 || os_mode() == 6) return {};
    if (index < BASE_COURSES) {
        uint32_t s = mem_r32(OS_NAMES + 4 * (uint32_t)index);
        std::string r;
        if (s < 0x80010000u || s >= 0x80200000u) return r;
        for (uint32_t k = 0; k < 24; k++) {
            char ch = (char)mem_r8(s + k);
            if (!ch) break;
            r += ch;
        }
        return r;
    }
    const Extra* e = os_extra((uint32_t)index);
    return e ? e->file : "";
}

// 0x8001E500 (sprite, ot, x, y): draw a 16-byte sprite; course maps are 0x80078800 + 16 * course.
extern "C" void hook_menu_sprite(CPU* c, RecompFunc orig) {
    uint32_t s = c->r[4];
    if (s >= OS_MAPS + 16 * BASE_COURSES && s < OS_MAPS + 16 * (BASE_COURSES + N_EXTRA)) {
        uint32_t index = (s - OS_MAPS) / 16;
        const Extra* e = (s & 15) == 0 ? os_extra(index) : nullptr;
        if (e && e->hifi >= 0) c->r[4] = OS_HIFI_MAPS + 16 * (uint32_t)e->hifi;
        else if (e) {
            uint32_t sprite = EXT_SPRITES + 16 * (uint32_t)(N_EXTRA + (e - kExtras));
            if (!map_drawn(*e, sprite)) return;   // no map
            c->r[4] = sprite;
        }
    }
    orig(c);
}

// 0x8001AE8C (ot, x, y, ?, course, ...): total record / fastest lap panel.
extern "C" void hook_course_records(CPU* c, RecompFunc orig) {
    uint32_t index = mem_r32(c->r[29] + 16);
    const Extra* e = os_extra(index);
    if (!e) { orig(c); return; }
    int8_t mode = os_mode();
    const Field& f = mode == 1 ? F_C : F_B;
    const uint8_t* src = rec((int)(e - kExtras)) + (mode == 1 ? OFF_C : OFF_B);
    uint32_t a = f.base + f.stride * index;   // past the table: lay the course's records over it for the call
    uint8_t keep[180];
    for (uint32_t i = 0; i < f.stride; i++) { keep[i] = (uint8_t)mem_r8(a + i); mem_w8(a + i, src[i]); }
    orig(c);
    for (uint32_t i = 0; i < f.stride; i++) mem_w8(a + i, keep[i]);
}

// ------------------------------------------------------------------ GTMAIN

// 0x800275C0 (course): course file index of "arcade_" + the Arcade course's name.
extern "C" void hook_arcade_course_file(CPU* c, RecompFunc orig) {
    uint32_t course = c->r[4];
    orig(c);
    int dbg = debug_course_index();
    if (dbg >= 0) { c->r[2] = (uint32_t)dbg; return; }
    if ((int32_t)c->r[2] >= 0 || !g_cfg.arcade_extra) return;
    std::string name = main_course_name(course);   // no Arcade build: race the course itself
    for (const Extra& e : kExtras)
        if (!e.arcade_build && name == e.file) c->r[2] = course;
}

// While GTMAIN races an extra course (a "session", until the next executable),
// RAM holds the course's own fields in the borrowed slot; only the block written
// out to SPU RAM carries the owner's. The block also comes back in from SPU RAM
// (0x80069F1C), and the results screen's Try Again races on in the same GTMAIN.

// 0x8002753C (course file) -> slot in GTMAIN's 8-course list, -1 when absent.
extern "C" void hook_arcade_slot(CPU* c, RecompFunc orig) {
    uint32_t file = c->r[4];
    orig(c);
    bool debug = course_override_name() != nullptr;
    if (!debug && ((int32_t)c->r[2] >= 0 || !g_cfg.arcade_extra)) return;
    if (g_session == -1) {
        int extra = -2;
        if (!debug) {
            extra = -1;
            std::string name = main_course_name(file);
            for (int k = 0; k < N_EXTRA; k++)
                if (name == (kExtras[k].arcade_build ? std::string("arcade_") : std::string()) + kExtras[k].file)
                    extra = k;
            if (extra < 0) return;   // not one of ours
        }
        g_session = extra;
        memset(g_debug_rec, 0, REC_SIZE);
        session_swap_in();
        rt_log(0, "arcade: %s races in slot %d with its own records",
               extra >= 0 ? kExtras[extra].file : "debug course", session_slot());
    }
    c->r[2] = (uint32_t)session_slot();
}

// 0x80069F1C (buffer): save data block in from SPU RAM.
extern "C" void hook_load_from_spu(CPU* c, RecompFunc orig) {
    uint32_t buf = c->r[4];
    orig(c);
    if (g_session != -1 && buf == MAIN_SAVE_BUF) session_swap_in();
    if (buf == MAIN_SAVE_BUF) custom_race_save_loaded();
}

// 0x8006A118 (buffer): save data block out to SPU RAM (race end, for the results
// screen and the next executable).
extern "C" void hook_save_to_spu(CPU* c, RecompFunc orig) {
    bool ours = g_session != -1 && c->r[4] == MAIN_SAVE_BUF;
    if (ours) {
        slot_read(SAVE_MAIN, session_slot(), session_fields());
        if (g_session >= 0) rec_save(g_session);
        slot_write(SAVE_MAIN, session_slot(), g_owner);
    }
    orig(c);
    if (ours) slot_write(SAVE_MAIN, session_slot(), session_fields());
}
