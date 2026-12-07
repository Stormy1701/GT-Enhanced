// Runtime UI drawn over the game's picture (toasts, the autosave card, runtime screens).
#pragma once
#include <string>
#include <vector>
#include "hud_hd.h"

extern std::vector<UiItem> g_ui;           // drawn over every presented frame (output pixels)
void ui_redraw();                          // present the last frame again with g_ui on top
float ui_text_width(const std::string& s, float cap);
float ui_text_width_font(const std::string& s, float cap, int font);   // 0 bold italic, 1 bold upright
void ui_output_size(int& w, int& h);

// Edge-triggered menu navigation (runtime screens such as Custom Race).
struct MenuInput {
    bool up, down, left, right, accept, back, toggle;   // toggle: the pad's View / Esc / F1
    bool key_toggle;    // Esc / F1 alone
    bool select_held;   // the pad's View / Select (or a wheel button mapped to it) is down
};
// Original Game's panel (Esc / F1, or Select held): back to the enhanced game,
// Quit Game. The game is paused while it is up (host_win32.cpp).
bool original_panel_update(const MenuInput& in);   // true while it is open
bool original_panel_open();
void ui_overlay_build();                   // fills g_ui: toasts, the autosave card (ingame_menu.cpp)
// ---- Custom Race screen (custom_race.cpp) ----
bool custom_race_panel_open();
bool custom_race_panel_update(const MenuInput& in);   // true while it stays open
void custom_race_panel_build();                       // appends to g_ui (also the "starting" card)
// Button prompt style in effect: 1 Xbox, 2 PlayStation (setting, or the pad used last).
int prompt_style();
int input_active_pad_type();               // 0 keyboard / none, 1 XInput, 2 PlayStation (HID)
void host_request_quit();
// A short message shown for a few seconds (e.g. "Progress saved").
void ui_toast(const std::string& text);
void ui_toast_tick();                      // per presented frame
// Autosave confirmation card in the lower right (autosave.cpp).
void ui_save_popup(const std::string& title, const std::string& detail);
