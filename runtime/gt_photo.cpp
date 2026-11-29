// Photo mode was removed (2026-11-29): its free camera showed holes in the
// track near the camera (the game drops every polygon with a vertex behind
// the camera; its own cameras are placed so that rarely shows). The scene
// drawer hook stays (recomp/recomp.py HOOKS) as a plain pass-through.
#include "rt.h"

// 0x8002B8A0 (player) draws the 3D scene from the view at *(0x800B6668).
extern "C" void hook_race_scene(CPU* c, RecompFunc orig) { orig(c); }
