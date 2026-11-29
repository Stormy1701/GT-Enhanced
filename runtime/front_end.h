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
};

// The screen being redrawn now (0 none). While non-zero the renderer drops
// the game's 2D primitives and clears to transparent.
enum FeScreen { FE_NONE, FE_ARCADE, FE_DIFFICULTY, FE_MAKER, FE_CAR, FE_COURSE, FE_CUSTOM, FE_LOADING, FE_TITLE,
                FE_GT_HOME, FE_HOLD, FE_TEXTSCR };
int fe_screen();
// Circle should reach the game as Triangle (Back) on this screen.
bool fe_circle_is_back();
// The emblem key (ui_logo_<key>) for a maker name as the screens spell it
// ("NISSAN", "HONDA / ACURA", "ASTON MARTIN" ...), nullptr if none.
const char* fe_maker_logo(const char* name);
// The frame's layers, for an output of out_w x out_h. False: draw the game as usual.
bool fe_build(std::vector<FeOp>& ops, int out_w, int out_h);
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
    float W, H, u;               // output size, unit
    float X0, X1;                // the 16:9 area across the output (bars outside on ultrawide)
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
    // align -1 left, 0 centre, 1 right; y = centre of the cap height. Returns the width.
    float text(const std::string& s, float x, float y, float cap, uint32_t c0, uint32_t c1, int align = -1,
               int font = 0, float outline = 0, float shadow = 0);
    float text_w(const std::string& s, float cap, int font = 0) const;
    void image(const std::string& name, float x0, float y0, float x1, float y1, uint32_t tint = 0xFFFFFFFF,
               float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1);
    void game(float sx0, float sy0, float sx1, float sy1, float dx0, float dy0, float dx1, float dy1);
    void sprite(float sx0, float sy0, float sx1, float sy1, float dx0, float dy0, float dx1, float dy1, int page = -1);
    void video(const std::string& course, float x0, float y0, float x1, float y1);   // remade course preview

    // components shared by every redrawn screen
    void backdrop(const char* image, float dim = 0);                 // full-output art (or a gradient)
    void header(const std::string& crumb, const std::string& title, const std::string& right = "");
    // footer prompts: pairs of (button 0 accept / 1 back / 2 left-right / 3 up-down / 4 start, label)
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
                   FAINT = rgba(96, 102, 118), ACCENT = rgba(255, 112, 28), ACCENT_D = rgba(214, 64, 10),
                   PANEL = rgba(14, 16, 22, 214), PANEL_D = rgba(6, 7, 10, 228);
}

// Custom Race in the redrawn style (custom_race.cpp): its screens, and the
// card shown while the race starts through the game's own screens.
bool custom_race_fe_build(FeCanvas& c);

// An HD course map (course_maps.cpp) fitted into the box: course = COURSE.DAT
// name ("arcade_" / "2p_" / "rev_" prefixes allowed); dim for a locked course.
// False when there is no outline for it.
bool fe_course_map(FeCanvas& c, const std::string& course, float x0, float y0, float x1, float y1, bool dim = false);

// The animated HD loading screen (GTMAIN's loading, Custom Race's set-up).
void fe_loading_screen(FeCanvas& c, const std::string& kicker, const std::string& title, const std::string& sub);
