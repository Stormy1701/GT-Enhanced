// "Restart" in the in-race pause menu (races, time trials and licence tests).
//
// GTMAIN's pause menu (setup 0x8002CE30, input 0x8002CF4C, drawn by
// 0x8002D198) shows the item ids in the zero-terminated list at
// *(0x8008FC38) (set per race type by 0x8002CE14), with their names in the
// pointer table at 0x8008FC3C. Confirming an item dispatches on its id
// (1 Continue, 2 Pit in, 3 Exit, 4/5 Start qualify / finals, 6 Skip
// qualify, 7 Ghost) and most store an exit code at 0x800B63F0 that ends
// the race loop. The game has no retry, but "Pit in" (exit code 5) already
// rebuilds the race from the grid after its car-settings screen
// (0x8003A168, called from the race function's pit path at 0x8002BD68): when that screen
// returns 0 the cars, timers and course are set up again and the race
// starts over with the countdown.
//
// The pit path then rebuilds everything from the grid (0x800205D0 and back
// to the race setup at 0x8002BBB4) only for race types 1 and 5 (mode byte
// 0x800CB825, read at 0x8002BE14); others, licence tests among them, just
// re-run the race loop, which leaves the camera on the replay view. For a
// restart the mode byte reads 1 for that one test (set after 0x8002E3E4
// returns to 0x8002BE14, put back as 0x800205D0 starts).
//
// Restart is a new item id 8, inserted before Exit. While it is the
// selected item it is "Pit in" to the input handler; a confirmed restart
// then skips the settings screen. Its name sits in extension RAM and is
// placed in the table's slot 8 only while the menu code runs (the word
// after the table belongs to other data).
#include "rt.h"
#include "trophies.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
constexpr uint32_t MENU_LIST_PTR = 0x8008FC38u, MENU_NAMES = 0x8008FC3Cu;
constexpr uint32_t MENU_CURSOR = 0x8008FC35u;
constexpr uint32_t EXIT_CODE = 0x800B63F0u;
constexpr uint32_t EXT_PAUSE = 0x809F8000u;            // list copy (16 bytes) + name
constexpr uint32_t EXT_PAUSE_NAME = EXT_PAUSE + 0x20;
constexpr uint32_t EXT_PHOTO_NAME = EXT_PAUSE + 0x30;  // "Photo mode" (replays, gt_photo.cpp)
constexpr uint8_t ID_CONTINUE = 1, ID_PIT = 2, ID_EXIT = 3, ID_RESTART = 8, ID_PHOTO = 9;
bool restart_pending;
int restart_full = -1;   // saved mode byte while the pit path is steered to the full set-up
constexpr uint32_t RACE_MODE = 0x800CB825u;
constexpr uint32_t RA_PIT_MODE_TEST = 0x8002BE14u;
}  // namespace
bool g_pause_restart = true;   // option (input.cpp: game.restart_option)
namespace {

struct NamePatch {
    uint32_t saved, saved_photo;
    NamePatch() {
        saved = mem_r32(MENU_NAMES + 4 * ID_RESTART);
        saved_photo = mem_r32(MENU_NAMES + 4 * ID_PHOTO);
        mem_w32(MENU_NAMES + 4 * ID_RESTART, EXT_PAUSE_NAME);
        mem_w32(MENU_NAMES + 4 * ID_PHOTO, EXT_PHOTO_NAME);
    }
    ~NamePatch() {
        mem_w32(MENU_NAMES + 4 * ID_PHOTO, saved_photo);
        mem_w32(MENU_NAMES + 4 * ID_RESTART, saved);
    }
};

void put_name(uint32_t at, const char* name) {
    for (size_t i = 0; i <= strlen(name); i++) mem_w8(at + (uint32_t)i, (uint8_t)name[i]);
}

bool list_has(uint32_t list, uint8_t id) {
    for (int i = 0; i < 16; i++) {
        uint8_t v = (uint8_t)mem_r8(list + i);
        if (!v) return false;
        if (v == id) return true;
    }
    return false;
}
}  // namespace


bool gt_photo_replay();   // gt_photo.cpp: replay playback

// Insert Restart before Exit in the current item list (a copy in extension
// RAM). A replay gets Continue / Photo mode / Exit instead (gt_photo.cpp).
void add_restart() {
    uint32_t list = mem_r32(MENU_LIST_PTR);
    if ((list < 0x80010000u || list >= 0x80200000u) && list != EXT_PAUSE) return;
    put_name(EXT_PAUSE_NAME, "Restart");
    put_name(EXT_PHOTO_NAME, "Photo mode");
    if (gt_photo_replay()) {
        if (list == EXT_PAUSE && mem_r8(list) == ID_CONTINUE && mem_r8(list + 1) == ID_PHOTO) return;
        const uint8_t items[] = {ID_CONTINUE, ID_PHOTO, ID_EXIT, 0};
        for (int i = 0; i < 4; i++) mem_w8(EXT_PAUSE + i, items[i]);
        mem_w32(MENU_LIST_PTR, EXT_PAUSE);
        return;
    }
    // the race's own items (the copy may still hold the last replay's or race's extras)
    uint8_t ids[16];
    int k = 0;
    for (int i = 0; i < 15; i++) {
        uint8_t v = (uint8_t)mem_r8(list + i);
        if (!v) break;
        if (v != ID_RESTART && v != ID_PHOTO) ids[k++] = v;
    }
    bool want = g_pause_restart && std::find(ids, ids + k, ID_EXIT) != ids + k;
    if (list != EXT_PAUSE && (!want || list_has(list, ID_RESTART))) return;
    int n = 0;
    for (int i = 0; i < k; i++) {
        if (want && ids[i] == ID_EXIT) mem_w8(EXT_PAUSE + n++, ID_RESTART);
        mem_w8(EXT_PAUSE + n++, ids[i]);
    }
    mem_w8(EXT_PAUSE + n, 0);
    mem_w32(MENU_LIST_PTR, EXT_PAUSE);
}

// 0x8002CE14 (list or 0 = default {Continue, Exit}): the race type picks its pause items.
// (The Arcade never calls it: the pointer's initial value is that default.)
extern "C" void hook_pause_list(CPU* c, RecompFunc orig) {
    orig(c);
    restart_pending = false;
    add_restart();
}

// 0x8002CE30 () lays the menu box out from its item names.
extern "C" void hook_pause_layout(CPU* c, RecompFunc orig) {
    add_restart();
    NamePatch p;
    orig(c);
}

// Lay the box out again for the current items (the replay's menu opening).
extern "C" void gtmain_8002ce30(CPU* c);
void events_freeze(CPU* c);
void events_thaw(CPU* c);
void gt_pause_relayout(CPU* c) {
    uint32_t r[32];
    std::copy(c->r, c->r + 32, r);
    uint32_t hi = c->hi, lo = c->lo;
    uint64_t cyc = c->cycles;
    events_freeze(c);
    uint8_t open = (uint8_t)mem_r8(0x800B6408u), cur = (uint8_t)mem_r8(MENU_CURSOR);
    gtmain_8002ce30(c);   // through hook_pause_layout (it also closes the menu: put back)
    mem_w8(0x800B6408u, open);
    mem_w8(MENU_CURSOR, cur);
    std::copy(r, r + 32, c->r);
    c->hi = hi, c->lo = lo;
    c->cycles = cyc;
    events_thaw(c);
}

// For 0x8002D198 (the menu drawer, gt_hud.cpp's hook): names in place while it prints.
void pause_draw_names(bool on) {
    static uint32_t saved, saved_photo;
    if (on) {
        saved = mem_r32(MENU_NAMES + 4 * ID_RESTART);
        saved_photo = mem_r32(MENU_NAMES + 4 * ID_PHOTO);
        mem_w32(MENU_NAMES + 4 * ID_RESTART, EXT_PAUSE_NAME);
        mem_w32(MENU_NAMES + 4 * ID_PHOTO, EXT_PHOTO_NAME);
    } else {
        mem_w32(MENU_NAMES + 4 * ID_PHOTO, saved_photo);
        mem_w32(MENU_NAMES + 4 * ID_RESTART, saved);
    }
}

bool gt_photo_pause_input(CPU* c, RecompFunc orig);   // gt_photo.cpp: replay pause + photo mode

// 0x8002CF4C () pause / menu input, once per frame of the race.
extern "C" void hook_pause_input(CPU* c, RecompFunc orig) {
    uint32_t list = mem_r32(MENU_LIST_PTR);
    int cur = (int8_t)mem_r8(MENU_CURSOR);
    static const bool plog = getenv("GT_PAUSELOG") != nullptr;
    if (plog) {
        static int last = -9;
        int open = (int8_t)mem_r8(0x800B6408u);
        if (open * 100 + cur != last)
            rt_log(0, "pause input: open=%d cursor=%d list=%08x [%d %d %d %d %d]", open, cur, list, mem_r8(list), mem_r8(list + 1),
                   mem_r8(list + 2), mem_r8(list + 3), mem_r8(list + 4));
        last = open * 100 + cur;
    }
    if (gt_photo_pause_input(c, orig)) return;
    bool on_restart = list == EXT_PAUSE && cur >= 0 && cur < 16 && mem_r8(list + cur) == ID_RESTART;
    if (!on_restart) { orig(c); return; }
    uint8_t code0 = (uint8_t)mem_r8(EXIT_CODE);
    mem_w8(list + cur, ID_PIT);
    orig(c);
    mem_w8(list + cur, ID_RESTART);
    if (mem_r8(EXIT_CODE) == 5 && code0 != 5) {
        restart_pending = true;
        rt_log(0, "pause: restart");
        trophy_unlock("take_two");
    }
}

// 0x8003A168 (car) the pit car-settings screen; 0 = done, race set up again.
extern "C" void hook_pit_settings(CPU* c, RecompFunc orig) {
    if (restart_pending) {
        restart_pending = false;
        restart_full = 0x100;   // armed: steer the next mode test
        c->r[2] = 0;
        return;
    }
    orig(c);
}

// 0x8002E3E4 () the last set-up call before the pit path's mode test.
extern "C" void hook_pit_resetup(CPU* c, RecompFunc orig) {
    uint32_t ra = c->r[31];
    orig(c);
    if (restart_full == 0x100 && ra == RA_PIT_MODE_TEST) {
        restart_full = (int)mem_r8(RACE_MODE);
        mem_w8(RACE_MODE, 1);
    }
}

// 0x800205D0 () race teardown before the full set-up.
extern "C" void hook_race_teardown(CPU* c, RecompFunc orig) {
    if (restart_full >= 0 && restart_full < 0x100) mem_w8(RACE_MODE, (uint8_t)restart_full);
    restart_full = -1;
    orig(c);
}

void gt_restart_exec() {
    restart_pending = false;
    restart_full = -1;
}
