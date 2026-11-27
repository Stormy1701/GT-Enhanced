# Gran Turismo — Enhanced (static recompilation)

A native Windows build of *Gran Turismo* (PlayStation, NTSC-U **SCUS-94194**, Rev 1), made by statically
recompiling the game's MIPS code to C, with the same family of enhancements as the sibling
*Destruction Derby 2 Enhanced* project, whose recompiler and PS1 runtime this project is built on.

> **Bring your own disc.** No game data is included or downloaded. Everything derived from your
> disc image is written to `build/`, which is never committed.

## Status

| Area | State |
|---|---|
| Boot, intro movie, title | Working |
| Arcade mode (menus, car / course select, race) | Working, headless and windowed |
| Gran Turismo (Simulation) mode | Next (lives in `GTMENU.EXE`) |
| 1440p internal resolution, true 16:9 | Working: 16:9 for gameplay only (races and replays, wider 3D field of view); every menu, car / course select and loading screen stays 4:3 |
| HD race HUD | Working (`hud_style=1`): the HUD keeps the original look, but every character (lap, position, timers, records, gear, speed, course name, countdown) is drawn at output resolution in its original colour and outline instead of the 320x240 bitmap font; the tachometer is redrawn from its exact geometry (smooth dial, numerals on their ticks, needle reading against the numerals) and the course name at the start is drawn smaller. With `hud=2` (default) the HUD sits at the sides of the 16:9 picture |
| Xbox / DualSense / DualShock 4 / keyboard | Presented to the game as a DualShock: left stick steers, triggers drive gas / brake on the right stick, rumble from the game's motors |
| Music (XA-ADPCM streams: title, race) | Working |
| Geometry correction (wobble fix) | On (PGXP sub-pixel vertices, perspective-correct textures, and the camera's sub-unit position restored to scenery transforms); visual check in motion pending |
| Full-detail cars | Working (`full_detail_cars=1`): opponents keep their near model and wheels at any distance |
| Whole-track draw distance | Working (`full_track=1`): every track section is considered each frame, past the GTE's 32767-unit depth limit, with no extra emulated cost |
| HD skies | Working (`hd_sky=1`, windowed build): each course's low-poly sky dome is replaced by an 8192x2304 panorama from `tools/hd_sky.py` (gradients measured from the original domes, plus new clouds, sun and halo, stars and city glow at night); the game's own ring of distant mountains / skyline still draws on top |

## Building

Requirements: Python 3.12 (Pillow only for the debug tools), CMake, Ninja and clang (MinGW target).

```
py tools/setup.py "path/to/Gran Turismo (USA) (Rev 1).cue"
cmake -G Ninja -B build/bin -DCMAKE_BUILD_TYPE=Release
ninja -C build/bin
build/bin/gtrecomp.exe
```

At startup a launcher window picks the disc image and the main settings (Game / Video / System);
`--no-launcher` or `show=0` under `[launcher]` skips it. **System > Testing > Unlock all Arcade courses**
(`unlock_all_tracks=1` under `[dev]`, or `--unlock-tracks`) makes all eight Arcade courses selectable
without touching the save: it only changes the answer of the game's course-unlock check (`GTOS 0x80023C0C`).

**Extra Arcade courses** (Game tab; `arcade_extra_courses=1` under `[game]`, `--no-extra-courses` to turn
them off) adds three courses the disc carries but the Arcade never offers, for single race, time trial and
2 player battle: 9 Special Stage Route 11 (`arcade_outbahn`), 10 Autumn Ring Mini (`arcade_mini`) and
11 Sunset Coast Road (`end`, a 1.1 mile seaside loop at sunset that no executable names; the name is ours).
Missing menu art is made at run time: number badges 9-11, and course maps drawn from the track geometry.
Mini shows Autumn Ring's preview; the coast road has none. Like the other bonus courses each opens once the
course four places before it is cleared at all three difficulties (Autumn Ring, Deep Forest, Special Stage
Route 5). Their records and clear flags are kept in `saves/ssr11_arcade.bin`, `saves/autumn_mini_arcade.bin`
and `saves/sunset_coast_arcade.bin`; the memory card save is unchanged (see `runtime/arcade_courses.cpp`).
Debug: `GT_ARCADE_COURSE=<COURSE.DAT name>` races any course in place of the one picked, e.g.
`arcade_rev_outbahn`, `rogotest`.

Settings are in `gtrecomp.ini` (written on first run): resolution, widescreen, HUD layout, PGXP, texture
filtering and every controller binding. In the game's options, set the controller to analog to get
proportional steering, throttle and brake. The pad's Back / View / Create button opens the in-game
settings menu.

**HD skies** are generated, not extracted: `py -3.12 tools/hd_sky.py build/bin/hd` writes `sky_<course>.png` for
every course (a few minutes; `--only end,testline` for some, `--size` for another resolution). Without them the
game's sky is drawn as before. `GT_SKYLOG=1` dumps the sky model of the course raced (`sky_<course>.bin`), and
`tools/sky_model.py` turns it into a reference panorama of the original sky.

Headless runs for testing: `gtrecomp.exe --headless --frames N --dump-every K --press start@5000+4,cross@5500+4`.

## How it works

- **Five executables.** `SCUS_941.94` (boot), `GTOS` (title, Arcade menus, replays), `GTMENU` (GT mode
  menus), `GTMAIN` (racing) and `GTEND` all load at `0x80010000` and are self-extracting ("PSLZ", a
  backwards LZ stream). `tools/pslz.py` unpacks them for the recompiler. At run time each module is
  recognised by a code signature.
- **Switching executables.** The game copies a small trampoline onto the stack and runs it to load the
  next executable. The runtime spots that trampoline, unpacks the new image natively, and restarts on a
  fresh host stack (`runtime/hooks.cpp`).
- **Controller.** GT talks to the pad port directly (PsyQ libpad over SIO), so the runtime emulates the
  serial port and a DualShock, including analog and config mode and the motors (`runtime/sio_pad.cpp`).
  Its interrupt handler runs from the kernel's priority chains, which the HLE kernel implements.
- **Draw distance.** GT draws each course as ~100 sections, and every section carries a precomputed list
  of the 11-22 sections visible from it. A hook on the section drawer (`0x80025098`) swaps in the whole
  course for the duration of the call (the game's own frustum test still culls), projects past the GTE's
  depth limit, moves the GPU packet arenas to extension RAM, and charges only the original share of the
  CPU time so race timing is unchanged.
- **HD HUD.** Each race HUD element (timers, records, lap counter, position, tachometer) is hooked:
  every character it prints is recorded with the cell of its glyph sprite, and only those sprites are
  unlinked from the ordering table again. The game's own boxes, dial and needle stay, and the renderer
  draws the text in the same cells with a vector font (`runtime/gt_hud.cpp`). The game's code still
  runs in full, so race timing is unchanged. Widescreen follows the track drawer: the projection
  widens only while a track is being drawn.
- **Rendering.** A software rasterizer keeps authoritative native VRAM, and every primitive is also drawn
  by Direct3D 11 into a scaled render target. Widescreen widens the GTE projection itself.
