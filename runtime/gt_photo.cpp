// Photo mode was removed (2026-11-29): its free camera showed holes in the
// track near the camera (the game drops every polygon with a vertex behind
// the camera; its own cameras are placed so that rarely shows). The scene
// drawer hook stays (recomp/recomp.py HOOKS): it tells the HUD which half
// of the split screen is being drawn.
#include "rt.h"

void gt_hud_viewport(int player);   // gt_hud.cpp: which half of the split screen the HUD is drawn for

// 0x8002B8A0 (player) draws the 3D scene from the view at *(0x800B6668):
// player 0 the whole screen, 1 / 2 a half of the 2 Player Battle's split screen.
extern "C" void hook_race_scene(CPU* c, RecompFunc orig) {
    gt_hud_viewport((int)c->r[4]);
    orig(c);
    gt_hud_viewport(0);
}
