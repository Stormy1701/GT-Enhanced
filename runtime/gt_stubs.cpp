// Gameplay state the shared renderer / input code asks about. GT has no
// DD2-style gameplay options yet; these keep the HD overlay paths idle.
#include "gameplay.h"
#include "rt.h"

bool g_look_back_held;
bool gameplay_menus_active() { return true; }
bool gameplay_front_end() { return !g_in_race; }

// Rumble comes from the game's own DualShock motor commands (sio_pad.cpp),
// so the host's per-frame feedback is idle.
void feedback_tick(Feedback& out) { out = Feedback{}; }
