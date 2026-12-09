// The Arcade front end redrawn (front_end.cpp): the Arcade menu, difficulty,
// manufacturer, car (colour, driving style, transmission) and course screens
// get a new 16:9 layout over new backdrop art (tools/hd_fe.py), and Custom
// Race (custom_race.cpp) is drawn with the same kit, as one more of them.
//
// The game still runs every screen: its cursors, lists and data are read
// from GTOS RAM each frame. On a redrawn screen the renderer leaves out the
// game's whole 2D layer, clears the frame to transparent so only its 3D car
// remains, and composes the frame from the ops fe_build returns: images,
// vector shapes and text, the game's 3D layer (a rectangle of it, placed
// anywhere) and game sprites (the course map, the course preview video)
// re-placed into the layout.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "hud_hd.h"

struct FeOp {
    enum Kind : uint8_t { UI, IMAGE, GAME, SPRITE, VIDEO } kind = UI;
    std::vector<UiItem> ui;      // UI: shapes / text, all in one font
    int font = 0;                // UI: 0 bold italic, 1 bold upright
    std::string image;           // IMAGE: hd/ui_<image>.png (skipped when missing); VIDEO: course name
                                 //   (hd/preview_<name>.mp4, preview_video.h; skipped when missing)
    uint32_t tint = 0xFFFFFFFF;  // IMAGE: colour multiplier (0xAABBGGRR, alpha = opacity)
    float s[4] = {0, 0, 1, 1};   // IMAGE: uv rect; GAME / SPRITE: source rect in native display px
    float d[4] = {};             // destination rect, output px
    int page = -1;               // SPRITE: only sprites textured from this VRAM texture page x (x / 64)
    bool clip = false;           // SPRITE: every sprite over the source rect, cut to the destination
                                 //   (else only sprites centred in it, drawn whole)
    float skip[4] = {};          // SPRITE: small sprites (<= 40 px) whose top left is in this rect (source
                                 //   units) are left out: the game's pointer gliding over the area
};

// The screen being redrawn now (0 none). While non-zero the renderer drops
// the game's 2D primitives and clears to transparent.
enum FeScreen { FE_NONE, FE_ARCADE, FE_DIFFICULTY, FE_MAKER, FE_CAR, FE_COURSE, FE_CUSTOM, FE_LOADING, FE_TITLE,
                FE_GT_HOME, FE_HOLD, FE_TEXTSCR, FE_GTSCR, FE_GTBRIEF, FE_GTRESULT, FE_GTPRIZE, FE_GTRPRIZE, FE_GTCHAMP, FE_GTNEWCAR, FE_GTPOST, FE_GTRECORDS, FE_GTCARD, FE_GTFILES, FE_GTKEYS, FE_GTPRE,
                FE_KEEP,     // FE_KEEP: the last GTMENU screen held while the game swaps pages
                FE_FADE };   // FE_FADE: the last GTOS menu screen fading out while the game slides its window away
int fe_screen();
// Circle should reach the game as Triangle (Back) on this screen.
bool fe_circle_is_back();
// The emblem key (ui_logo_<key>) for a maker name as the screens spell it
// ("NISSAN", "HONDA / ACURA", "ASTON MARTIN" ...), nullptr if none.
const char* fe_maker_logo(const char* name);
// The frame's layers, for an output of out_w x out_h. False: draw the game as usual.
bool fe_build(std::vector<FeOp>& ops, int out_w, int out_h);
// Enhanced Mode: the game's own frame must not be shown now, though no redrawn
// screen covers it (the title, Arcade menus, GT Mode and GTMAIN's 2D screens;
// not the race, replays or movies). depth24: a 24-bit (movie) display; scene3d:
// the frame draws a 3D scene. Off in Preservation / Preservation+ and with the
// front end off. Debug: GT_GATE=0 / 1 / 2 (gate the race too), GT_GATELOG=1 logs it as it changes.
bool fe_gate_hides_game(bool depth24, bool scene3d);
// What is shown in the game's place: the last redrawn frame for a short gap,
// then the backdrop, then a card naming the screen. drew: the game drew anything
// (else black, as the game shows it, unless a redrawn frame is being held).
bool fe_gate_build(std::vector<FeOp>& ops, int out_w, int out_h, bool drew);
// A front-end string the game printed (GTOS string printer, gt_hud.cpp): font, native x, y.
void fe_note_text(int font, int x, int y, const char* s);
// The same string with where the game drew it: glyph box (native px), cap height, colour (0xBBGGRR).
void fe_note_string(const char* s, int x0, int y0, int x1, int y1, int cap, uint32_t bgr);
// An untextured 2D box the game drew on a redrawn screen (native px, colour 0xBBGGRR).
void fe_note_box(float x0, float y0, float x1, float y1, uint32_t bgr, bool semi);
// A textured 2D sprite the game drew on a redrawn screen: its texture key (tpage / clut /
// texel rect) and native rect.
void fe_note_sprite(const char* key, float x0, float y0, float x1, float y1, int u, int v, int w, int h, uint32_t bgr);
// The renderer finished a frame that drew something (the strings seen become current).
void fe_frame_done();
// A VRAM upload of w x h (the title screen's items mark the title).
void fe_note_upload(int w, int h);

// ---- drawing kit (output px; one "unit" u = height / 1080) ------------------
struct FeCanvas {
    std::vector<FeOp>* ops;
    float W, H, u;               // layout size, unit. H is the output height, or less on an
                                 //   output narrower than 16:9 (a windowed game), where the
                                 //   layout is a 16:9 band across the middle of the output
    float X0, X1;                // the 16:9 area across the output (bars outside on ultrawide)
    float OY = 0;                // output rows above the layout band (0 at 16:9 and wider);
                                 //   the whole output is y -OY .. H + OY in layout px
    uint64_t t;                  // vblanks, for animation
    const char* brand = "GRAN TURISMO  ARCADE";   // footer, bottom left
    explicit FeCanvas(std::vector<FeOp>& o, int w, int h);

    // layers: shapes, then italic text, then upright text (each a separate op)
    void layer();
    void shape(const UiItem& it);
    void rect(float x0, float y0, float x1, float y1, uint32_t c0, uint32_t c1);
    void rrect(float x0, float y0, float x1, float y1, float r, uint32_t c0, uint32_t c1);
    void quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, uint32_t c0, uint32_t c1,
              float feather = 0);
    // parallelogram leaning right by `lean` px over its height
    void slant(float x0, float y0, float x1, float y1, float lean, uint32_t c0, uint32_t c1, float feather = 0);
    void line(float x0, float y0, float x1, float y1, float w, uint32_t c);
    void disc(float x, float y, float r, uint32_t c0, uint32_t c1);
    void stroke(const std::vector<float>& pts, bool closed, float w, uint32_t c, float feather = 1.1f);
    void ring(float cx, float cy, float r, float w, uint32_t c);
    void rrect_line(float x0, float y0, float x1, float y1, float r, float w, uint32_t c);
    void box_line(float x0, float y0, float x1, float y1, float w, uint32_t c);
    // align -1 left, 0 centre, 1 right; y = centre of the cap height. Returns the width.
    float text(const std::string& s, float x, float y, float cap, uint32_t c0, uint32_t c1, int align = -1,
               int font = 0, float outline = 0, float shadow = 0);
    float tracked_text(const std::string& s, float x, float y, float cap, float track, uint32_t c0, uint32_t c1,
                       int align = -1, int font = 1);
    float text_w(const std::string& s, float cap, int font = 0) const;
    void image(const std::string& name, float x0, float y0, float x1, float y1, uint32_t tint = 0xFFFFFFFF,
               float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1);
    void game(float sx0, float sy0, float sx1, float sy1, float dx0, float dy0, float dx1, float dy1);
    void sprite(float sx0, float sy0, float sx1, float sy1, float dx0, float dy0, float dx1, float dy1, int page = -1,
                bool clip = false, const float* skip = nullptr);
    void video(const std::string& course, float x0, float y0, float x1, float y1);   // remade course preview

    // components shared by every redrawn screen
    void backdrop(const char* image, float dim = 0);                 // full-output art (or a gradient)
    void header(const std::string& crumb, const std::string& title, const std::string& right = "");
    // footer prompts: pairs of (button 0 accept / 1 back / 2 left-right / 3 up-down / 4 start / 5 square / 6 L1 R1, label)
    void footer(const std::vector<std::pair<int, std::string>>& prompts);
    void button(int which, float cx, float cy, float r);
    // a list card: selected / locked state, accent colour stripe at the left
    void card(float x0, float y0, float x1, float y1, bool sel, bool locked, uint32_t accent);
    // 0..1 bar with `steps` segments
    void meter(float x0, float y0, float x1, float y1, float v, int steps, uint32_t on);
    // left / right arrows around a value (carousel)
    void arrows(float cx, float cy, float half_w, float size, bool on);
    // a label / value row in a stats panel
    void stat(float x0, float x1, float y, const std::string& label, const std::string& value, float cap);
    // a car maker's emblem (hd/ui_logo_<key>.png, square, tools/hd_logos.py) centred on (cx, cy)
    void logo(const char* key, float cx, float cy, float size, uint32_t tint = 0xFFFFFFFF);
};

namespace fe {
constexpr uint32_t rgba(int r, int g, int b, int a = 255) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}
constexpr uint32_t WHITE = rgba(255, 255, 255), SOFT = rgba(214, 220, 232), DIM = rgba(150, 158, 174),
                   FAINT = rgba(96, 102, 118), ACCENT = rgba(224, 146, 0), ACCENT_D = rgba(172, 108, 0),
                   PANEL = rgba(8, 8, 8, 240), PANEL_D = rgba(0, 0, 0, 250),
                   GT_BLACK = rgba(0, 0, 0), GT_AMBER = rgba(224, 146, 0), GT_AMBER_HI = rgba(255, 186, 32),
                   GT_AMBER_DIM = rgba(142, 92, 0), GT_AMBER_BG = rgba(38, 22, 0, 235),
                   GT_RULE = rgba(216, 216, 216), GT_SILVER = rgba(186, 186, 186), GT_GREY = rgba(126, 126, 126),
                   GT_CREDITS = rgba(238, 218, 24);
}

// Custom Race in the redrawn style (custom_race.cpp): its screens, and the
// card shown while the race starts through the game's own screens.
bool custom_race_fe_build(FeCanvas& c);

// An HD course map (course_maps.cpp) fitted into the box: course = COURSE.DAT
// name ("arcade_" / "2p_" / "rev_" prefixes allowed); dim for a locked course.
// False when there is no outline for it.
bool fe_course_map(FeCanvas& c, const std::string& course, float x0, float y0, float x1, float y1, bool dim = false);

// ---- what the game drew on a redrawn screen (front_end.cpp) ----------------
// Native display px (GTOS 320 x 240, GTMENU 640 x 480), colours 0xBBGGRR.
struct FeString { std::string s; int x0, y0, x1, y1, cap; uint32_t bgr; };   // a string: glyph box, cap height
struct FeBox { float x0, y0, x1, y1; uint32_t bgr; bool semi; };            // an untextured box
struct FeSprite { std::string key; float x0, y0, x1, y1; int u, v, w, h; uint32_t bgr; };   // a textured sprite
const std::vector<FeString>& fe_strings();
const std::vector<FeBox>& fe_boxes();
const std::vector<FeSprite>& fe_sprites();
// The character a sprite of this texel rect is in the running program's fonts, 0 if none.
char fe_glyph_char(int u, int v, int w, int h);
// Word wrap to a width (upright face); upper case.
std::vector<std::string> fe_wrap(const std::string& s, float cap, float width);
std::string fe_upper(std::string s);
// GT mode: the car in use (GTMENU garage), credits as the game writes them ("12,345 Cr.").
struct FeGtCar {
    bool ok = false;
    std::string name, grade, code;   // code: 5 letters, the first the maker ("n18sn")
    const char* logo = nullptr;
    int count = 0;                   // fe_gt_current_car: cars in the garage
    int id = -1, kg = 0, ps = 0;
    uint32_t price = 0;              // new, credits
    int drive = -1;                  // car table +138: 0 FR, 1 FF, 2 4WD, 3 MR
    bool race = false;               // car table +417: a race car (the special models)
};
FeGtCar fe_gt_current_car();
FeGtCar fe_gt_car(int id);                  // GTMENU car data, 0..177
int fe_gt_car_id(const std::string& code);  // by code, -1 if none
std::string fe_credits_text(uint32_t cr);

// GT mode's own screens redrawn (gt_screens.cpp): the licence centre, machine
// test and car wash. gt_screen_redrawn: the GTMENU screen id (0x800A7854) is one of them.
bool gt_screen_redrawn(uint32_t id);
// The dealers (gt_dealer.cpp): GTMENU's page now is a dealer page that is redrawn.
bool gt_dealer_page();
bool gt_dealer_showroom();   // ... and one with the game's 3D car (a car's info page)
bool gt_dealer_build(FeCanvas& c);
// Pages whose new layout is not the game's (a tune shop's part list, a part page) move
// the pointer the new way: dir 0 up, 1 right, 2 down, 3 left -> the button to go to,
// -1 for the game's own move. gt_dealer_frame (per frame) places the pointer as one opens.
int gt_dealer_nav(int dir);
void gt_dealer_frame();
void gt_put_pointer(int i);   // gt_screens.cpp: button i under the pointer, the pointer on it
// GTMENU's page now (a compiled GTHTML page, gt_dealer.cpp): its name ("GTF-GT-S"),
// its links, the button table matched to them (btn[i] = link of button i) and the
// link under the pointer. False when there is no page or the table is not its own yet.
struct FeGtLink { bool circle; float x0, y0, x1, y1; std::string to; };
struct FeGtPage { std::string name; std::vector<FeGtLink> links; std::vector<int> btn; int sel = -1; };
bool fe_gt_page(FeGtPage& p);
// My Home and the race screens (gt_race.cpp): HOME, GARAGE, GARAGE-CAR, GTF (Go Race),
// the GT League, special events, spot races, time trial, their entry pages and RACE-INFO.
bool gt_race_page();
// My Home's pointer moves (GARAGE, COLLECTION, the rail): the button to go to, -1 not My Home.
int gt_race_nav(int dir);
bool gt_save_button(int i);   // button i opens Load & Save or the memory card battle (taken out: the pointer is kept off it)
void gt_race_frame();         // per frame, GTMENU's page set-up
// The licence screens' trophy (gt_screens.cpp), award 0 none .. 3 gold, s = its height.
void gt_fe_trophy(FeCanvas& c, int award, float cx, float cy, float s);
// The Collection (My Home's TRADE button): takes the pad (active-low bytes) while it is up.
bool gt_collection_pad(uint8_t& lo, uint8_t& hi);
bool gt_collection_open();
bool gt_race_showroom();   // ... one with the game's 3D car (a garage car)
bool gt_race_build(FeCanvas& c);
// GT mode's garage, sorted; event eligibility; dealer test drives (gt_garage.cpp).
int gt_dealer_info_entry();   // gt_dealer.cpp: the car on a car's info page (u16: id | colour << 12), -1 none
// Can garage car `idx` enter the event whose ENTRY link is `entry` (CHAMP_SFF, SPECIAL_JA, SPOT_HIGH ...)?
// GTMENU's own tests; `why` gets the event's rule when it cannot.
bool gt_entry_ok(const std::string& entry, int idx, std::string* why = nullptr);
std::string gt_entry_rule(const std::string& entry);   // the event's rule as text, "" for none
void gt_garage_build(FeCanvas& c, bool on_list);       // the GARAGE page's list (rail and frame drawn by the caller)
int gt_garage_car_index();                             // the GARAGE-CAR page's car (garage index), -1 none
void gt_event_car(FeCanvas& c, const std::string& entry, float x0, float y0, float x1, float y1);   // the car in use's card
bool gt_event_pick_open();                             // an event's garage of the cars that can enter is up
void gt_event_pick_draw(FeCanvas& c);
bool gt_testdrive_open();                              // a dealer car page's test drive course choice is up
void gt_testdrive_draw(FeCanvas& c);
bool gt_testdrive_active();                            // a test drive is on (autosave waits)
bool gt_garage_pad(uint8_t& lo, uint8_t& hi);          // the pad (active-low): true when it is all ours
void gt_garage_frame();                                // GTMENU's page set-up, every frame
void gt_garage_vblank();                               // every frame
struct CPU;
void gt_garage_cpu(CPU* c);                            // GTMENU's input hook: start a test drive
// One of GTMENU's menu sounds (0x800123BC: 0 the pointer move, 5 select) for a
// move of ours, played from GTMENU's input hook (gt_garage_cpu) on its CPU.
void gt_menu_se(int id);
// The licence that the event the game's message (screen 0x292) came from needs: 0 B, 1 A,
// 2 International A; -1: the message is not from a race page.
int gt_race_licence_needed(uint32_t prev_screen);
// Parts of the licence screens shared with the race screens (gt_screens.cpp).
void gt_lic_badge(FeCanvas& c, int cls, float cx, float cy, float s, bool dim = false);
// metal 0 ghost, 1 bronze, 2 silver, 3 gold, 4 red; s = height, centred on (cx, cy)
void gt_hd_trophy(FeCanvas& c, int metal, float cx, float cy, float s, int alpha = 255);
void fe_gt_exit_icon(FeCanvas& c, float x, float y, float r, int a = 255);   // the Simulation Home screen's EXIT badge
int gt_cursor();
// The licence screens' parts (gt_screens.cpp): backdrop + header + credits / day /
// car in use, and the EXIT (button `first`) + shortcut rail down the left.
void gt_frame(FeCanvas& c, const char* art, float dim, const std::string& crumb, const std::string& title);
void gt_rail(FeCanvas& c, int first, bool shortcuts);
// The selected rail button's name tag, drawn over the rest of the page (fe_build, last).
void gt_rail_flush(FeCanvas& c);
void gt_screen_build(FeCanvas& c);
void gt_screens_vblank();
// The licence test briefing GTMAIN shows before each test (its strings come
// through gt_hud.cpp's string hook): up now, and drawn the new way.
bool gt_brief_active();
bool gt_brief_holding();          // ... held after Back until GTMENU is back
bool gt_result_active();           // GTMAIN: "Test Results" right after a licence test
void gt_result_build(FeCanvas& c);
bool gt_prize_active();            // GTMAIN: "GOLD PRIZE!" (silver, bronze) after a test passed
void gt_prize_build(FeCanvas& c);
// GTMAIN: the prize money after a GT mode race (and the car won at a championship's end).
struct RacePrize { int flags = 0, kind = 0, place = 0, left = 0, total = 0, first = 0, timer = 0; };
bool gt_race_prize_active();
bool gt_champion_active();         // GTMAIN: "You Are The Series Champion!"
bool gt_new_car_active();          // GTMAIN: "You Have a New Car!" after it
void gt_race_prize_build(FeCanvas& c);
void gt_champion_build(FeCanvas& c);
void gt_new_car_build(FeCanvas& c);
void gt_brief_build(FeCanvas& c);
bool gt_post_active();             // GTMAIN: the menu after a licence test
void gt_post_build(FeCanvas& c);
bool gt_records_active();          // GTMAIN: the records after a licence test
void gt_records_build(FeCanvas& c);
bool gt_card_active();             // GTMAIN: the memory card dialog (Save Replay)
void gt_card_build(FeCanvas& c);
bool gt_files_active();            // GTMAIN: its file list
void gt_files_build(FeCanvas& c);
bool gt_keyboard_active();         // GTMAIN: its name entry
void gt_keyboard_build(FeCanvas& c);
// GTMAIN's menus before a race (gt_prerace.cpp): the time trial menu, QUALIFY / FREE SESSION,
// SETTINGS and ENTRY LIST, with the questions over them (Start Qualify? Transmission).
bool gt_prerace_active();
void gt_prerace_build(FeCanvas& c);
void gt_prerace_menu(uint32_t ra, uint32_t menu);                       // gt_screens.cpp hooks feed these
void gt_prerace_big(uint32_t caller, int x, int y, const std::string& s);
void gt_prerace_text(uint32_t ra, int x, int y, const std::string& s);   // gt_hud.cpp
void gt_prerace_choice(const std::string& a, const std::string& b, int cur);
std::string gt_prerace_car();   // the car the car settings are for ("S13 SILVIA '88 Q's")
// A course name as GTMAIN / GTMENU print it ("GRAND VALLEY EAST") as its COURSE.DAT name, nullptr if unknown.
const char* fe_gt_course_file(const std::string& name);

// A GTOS text screen (Options, Replay Theater ...) laid out from its native
// 320 x 240 strings and boxes: backdrop, header (the biggest string near the
// top is the title), a panel and the content mapped into it. The mapping used
// and the panel come back.
struct FeTextPanel {
    float k = 1, cx = 0, u = 1;               // output px per native px, centre x
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;     // the panel, output px
    float X(float x) const { return cx + (x - 160.0f) * k; }
    float Y(float y) const { return 200 * u + (y - 44.0f) * k; }
};
FeTextPanel fe_text_panel(FeCanvas& c, const std::vector<FeString>& strs, const std::vector<FeBox>& boxes, const char* crumb,
                          const char* art, const std::string& fallback_title);

// The game's Options screen gets more pages after its own five (options_pages.cpp):
// the settings that used to be in the launcher.
bool options_pages_active();                          // one of them is up
void options_pages_draw(FeCanvas& c);
bool options_pages_pad(uint8_t& lo, uint8_t& hi);     // sio_pad.cpp: true when the pad is the page's (active-low bytes)
void options_pages_frame();                           // host frame: input capture, flushing settings
// A game page's printed strings and boxes before they are laid out (kept for a
// flip to ours; ours sliding out beside it on a flip back).
void options_pages_game_strings(FeCanvas& c, std::vector<FeString>& strs, std::vector<FeBox>& boxes);

// The animated HD loading screen (GTMAIN's loading, Custom Race's set-up).
void fe_loading_screen(FeCanvas& c, const std::string& kicker, const std::string& title, const std::string& sub);
