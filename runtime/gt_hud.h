// HD race HUD for Gran Turismo (GTMAIN).
//
// The race HUD is drawn by a handful of element functions (lap counter,
// position, timers, records, tachometer). Each is hooked: while it runs, every
// character it prints is captured with the cell of its glyph sprite, and only
// those glyph sprites are unlinked again. The game's own shapes stay, and the
// windowed renderer draws the text in the original cells, colours and
// outline at output resolution (gt_hud_build). The game's own code still
// runs in full, so the emulated CPU time (and the race timing) is unchanged.
#pragma once
#include <cstdint>
#include <vector>

void gt_hud_reset();                 // new executable: nothing captured
void gt_hud_commit(uint64_t vblank); // a game frame ended: its HUD becomes the one shown
extern bool g_gt_hud_on;
// Set by the renderer: widescreen with hud=2, the race HUD elements move out
// to the screen edges (in the game's own coordinates).
extern bool g_gt_hud_edges;
// A GPU packet (24-bit address) one of the HUD elements wrote in the last two
// game frames: screen-space, never a 3D polygon (gpu.cpp).
bool gt_hud_screen_packet(uint32_t pkt);             // set by the renderer: HD HUD replaces the game's sprites

#ifndef GT_HEADLESS_ONLY
struct UiItem;
class HudOverlay;
// The HUD text of the last committed game frame as overlay items (output pixels).
// vx..vh: output rectangle of the 320x240 display; mode: video.hud (0
// stretched, 1 4:3 centred, 2 pulled to the screen edges). False: no HUD.
bool gt_hud_build(std::vector<UiItem>& out, const HudOverlay& font, float vx, float vy, float vw, float vh, int mode);
#endif

// GTOS front-end text (hook_front_text): the character a glyph sprite packet
// (24-bit address) prints, with the string's baseline (from the sprite's top)
// and cap height in native px.
bool gt_front_glyph(uint32_t pkt, char& ch, float& base, float& cap);
