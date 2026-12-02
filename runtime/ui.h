// Runtime UI drawn over the game's picture (in-game settings menu, toasts).
#pragma once
#include <string>
#include <vector>
#include "hud_hd.h"

extern std::vector<UiItem> g_ui;           // drawn over every presented frame (output pixels)
void ui_redraw();                          // present the last frame again with g_ui on top
float ui_text_width(const std::string& s, float cap);
float ui_text_width_font(const std::string& s, float cap, int font);   // 0 bold italic, 1 bold upright
void ui_output_size(int& w, int& h);

// ---- in-game settings menu (ingame_menu.cpp) ----
struct MenuInput {
    bool up, down, left, right, accept, back, toggle;   // edge-triggered
};
bool ingame_menu_open();
// One step of the menu; returns true while it is open (the game is paused).
bool ingame_menu_update(const MenuInput& in);
void ingame_menu_build();                  // fills g_ui (empty when closed)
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
