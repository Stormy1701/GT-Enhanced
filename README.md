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
| Gran Turismo (Simulation) mode | Boots to the GT world map (needed BIOS `strstr`); licence centre and licence tests load and run (headless checks); the rest of GT mode is untested |
| 1440p internal resolution, true 16:9 | Working: 16:9 for gameplay only (races and replays, wider 3D field of view); every menu, car / course select and loading screen stays 4:3 |
| HD race HUD | Working (`hud_style=1`): the HUD keeps the original look, but every character (lap, position, timers, records, gear, speed, course name, countdown) is drawn at output resolution in its original colour and outline instead of the 320x240 bitmap font; the tachometer is redrawn from its exact geometry (smooth dial, numerals on their ticks, needle reading against the numerals) and the course name at the start is drawn smaller. With `hud=2` (default) the HUD sits at the sides of the 16:9 picture |
| Xbox / DualSense / DualShock 4 / keyboard | Presented to the game as a DualShock: left stick steers, rumble from the game's motors. With `analog_triggers=1` (default) gas and brake reach the car each from its own trigger, so both can be held at once (the game's own neGcon-style analogue path, `runtime/gt_controls.cpp`) |
| DualSense adaptive triggers | `trigger_effects=1`: brake (L2) resistance that hardens with speed, light throttle (R2) resistance that buzzes on the rev limiter; written, not yet felt on a pad |
| Racing wheels + force feedback | DirectInput wheels (`[wheel]` in the ini, Options > Racing Wheel): steering without dead zone, pedals as independent gas / brake, buttons bound per action like any input. Force feedback from the car's own motion (chassis read every physics tick): tyre self-aligning torque from the front slip angle (cornering weight that lightens past the grip peak, pulls into the counter-steer when the rear slides), braking load, jolts toward the side that was hit, scrapes / kerbs / bumps / the game's rumble as vibration, friction and damping at parking speed, a soft lock at `steer_lock`. Each part has its own strength; `min_force` for geared wheels, `ffb_invert` if it pushes the wrong way. Effects created on a Thrustmaster wheel; the feel is tuned from headless telemetry, not yet on a real rim |
| Borderless fullscreen | F11 / Alt+Enter or Options > Display > Display Mode; the choice is remembered and the mouse pointer is hidden |
| Interior view | `interior_view=1` (`[game]`): the game's in-car camera (R1 cycles the views) moves to the driver's seat (`interior_x/y/z`, metres; default left-hand drive, -0.36 m) and gets a car interior drawn at output resolution: headliner with a folded sun visor, a thick near A-pillar at the left with the side window, belt line and door mirror beyond it, glass running to the right edge, cowl and dashboard with a defroster slot, an instrument binnacle whose rev counter and speedometer follow the car, and the top of the steering wheel turning with your steering; the game's rear-view mirror (without its black frame lines) hangs from the headliner and the HUD stays on top. Looking back turns the eye to the car's centre line and shows the rear window instead: roof, C-pillars, parcel shelf, the rear seat's headrests (a race car: its roll cage). A race car's wheel has no gear display (the HUD shows the gear) `interior_view=0` gives back the original bumper-height view |
| HD distant hills | `hd_hills=1`: every 64x32 panel of a course's ring of distant mountains is drawn from an 8x remake (`tools/hd_hills.py`: smoothed colour, a fractal ridge line instead of 8-pixel steps, gullies / scree / snow streaks and forest speckle, seamless between panels). City skylines and cloud strips stay original |
| Stable braking | Working (`stable_braking=1`, Options > Game Settings > Braking; `--original-handling` turns it off): braking or lifting off with the wheel turned no longer snaps your car round towards the turn. The game's tyres have no load sensitivity and it brakes at ~1.9 g, so braking moved about a third of the rear's grip to the front; that forward shift is now halved for human-driven cars (the static balance, cornering roll transfer, acceleration squat and braking power stay the game's). Headless, full brake from 100 mph with 10% lock: yaw rate 0.04 -> 1.5 rad/s (spin) before, held near the coasting 0.2 after; straight-line braking within 2%. Replays stay exact while the setting is unchanged |
| Restart | "Restart" in the in-race pause menu for races, time trials and licence tests (`restart_option=1`), through the game's own rebuild-from-the-grid path (`runtime/gt_restart.cpp`) |
| Autosave | `autosave=1` under `[game]` (default): the save on memory card slot 1 is written as soon as the progress it holds changes (a race or licence result, buying or selling a car, buying or fitting parts, a game setting), in GT mode and Arcade mode alike, with a "Progress saved" card in the lower right (`runtime/autosave.cpp`). The game's save block is compared with the card once it has settled outside a race; it never writes before the save on the card has been loaded that session, so a new game cannot replace one. Debug: `GT_SAVELOG=1` logs what changed, `GT_SAVELOG=2` is a dry run |
| GT mode garage, entry checks, test drives | The garage list (`runtime/gt_garage.cpp`) sorts by recently used (the default; the car driven last is kept in `saves/garage_recent.txt`), last acquired, manufacturer, country, power, powertrain or weight (L1 / R1); picking a row hands GTMENU the car under the new cursor (hook on its list pick, 0x80011CF8), so the save keeps the game's own order. Race pages show whether the car in use can enter: a tick or a cross on every special event tile, and a card on the event page with the reason (the game's own tests from GTMENU 0x80021188 / 0x800214BC: drivetrain, country, the lightweight list, stock / racing-modified). Square (or Cross on ENTRY with a car that cannot enter) opens the garage with only the cars that can, sortable the same way; picking one makes it the car in use and returns to the event. At a dealer, Square on a car's page offers a test drive on Grand Valley East or the Test Course: a time trial in that car through the game's own start, after which the whole save block (garage, records, day) is put back, autosave having waited, and the game's pages are pressed through again from the town map back to the car. Debug: `GT_TDLOG=1`, `GT_GARAGE_TEST=1` (headless) |
| Custom Race | "Custom Race" third in the Arcade menu, under Time Trial (`runtime/custom_race.cpp`): any of the game's road cars and race cars (a race car only meets race cars, picked by power to weight from the player's car set, and gets a racing wheel in the interior view) on any of 22 circuits (every venue forwards and reversed, the Test Course and Sunset Coast Road), 1-50 laps, tyre wear (off / normal / fast: grip falls with distance, wheelspin and cornering load, down to 50% on a worn-out set, for every car; opponents corner and brake for the grip they have left), fuel (off / normal / fast: burned by distance and throttle, an empty tank coasts), automatic or manual, and opponents picked by power to weight (Easy slower, Matched equal, Hard quicker). The screens follow the Arcade's own order: difficulty (the rivals), car (by maker), the car's set-up (transmission, tyre wear, fuel), course (and laps), race; Back steps one screen back, and the cursor / select / back moves make the game's own menu sounds. The tyres are shown under the lap times and the fuel as a gauge beside the rev counter. Power and weight are read from the game's own car data the first time any race loads (`saves/car_table.txt`); the last settings are kept in `saves/custom_race.ini`. The runtime then starts a Single Race through the game's own screens and swaps in the car, course, laps and opponents; records are not kept. Headless: `GT_CUSTOM=car,course,laps,wear,difficulty,transmission` starts one when the item is picked |
| HD front end | New art drawn from scratch (as in Destruction Derby 2 Enhanced), `menu_art=1` (default): every front-end string is drawn in the HD vector font from the text GTOS prints (hook on its string printer 0x8002FDA4), so no bitmap font remains; `tools/hd_menu.py` draws the title screen's Arcade Mode / Simulation Mode / Replay Theater / Options (selected and dim) and the EASY / NORMAL / DIFFICULT banners as vector art, and replaces the Arcade menus' backdrop with a new 16:9 ray-marched scene (`tools/hd_scenes.py`: a start straight at golden hour, grandstand, pits, a city skyline with a lattice tower), its sides shown in the widescreen bars with the title bar continued across. The title screen's background is the game's movie and stays 4:3 |
| Redrawn Arcade front end | `front_end=1` under `[video]` (default, windowed): the Arcade menu, difficulty, manufacturer, car (colour, driving style, transmission) and course screens get a new 16:9 layout (`runtime/front_end.cpp`) over new backdrops drawn from scratch (`tools/hd_fe.py`: the start-straight scene, a showroom, a course "map table"). The game still runs every screen; cursors, cars and records are read from GTOS each frame. Its 2D layer is left out, the 3D car is kept and enlarged (its floor reflection stays, the black shadow fan under it is dropped), the preview video is re-placed into a panel and the course map is redrawn as vector strokes at output resolution (`runtime/course_maps.cpp`: start / finish line, the direction of the lap, a light running round it) from each course's section chain, baked into `runtime/course_maps.inc` by `tools/course_maps.py`. B (Circle, which GTOS also takes as OK) is handed to the game as Triangle on these screens, so it goes back as the prompts say. Car names, class, drivetrain and power come from the game's car screen and car table, weight from GTMAIN's car data. Custom Race is drawn with the same kit (difficulty, car list by maker, car set-up, course with its map, starting card). Hi-Fi keeps the game's own screens. Two-player battle (both players' cars on one split screen: the game's 3D cars, emblems and car names re-placed in two player panels), Options (all three configuration pages), Replay Theater and the memory card screens (Load / Save Game, Load Replay) are redrawn from what the game shows: every string in the HD font (letters the game lays out once into packets are turned back into text by their glyph table, GTOS 0x8005B704 / 0x80061004), its selection boxes and buttons as cards, over the new backdrops; the game runs each screen as before. GT mode's home (the town map, GTMENU) is redrawn the same way: a night town drawn from scratch (`tools/hd_fe.py gt_town`), the sixteen places as new icons where GTMENU keeps them (location table `*(0x800A7600)`, cursor 0x800A75FC, its gliding arrow), a panel for the place under the arrow, credits and day. GT mode's licence center, machine test and car wash are redrawn too (`runtime/gt_screens.cpp`, over new backdrops from `tools/hd_fe.py`: a chequered test apron, the test course's straight at dusk, a wash bay). GTMENU paints each of these screens as one 640x480 picture with every label baked in, so the new screens carry their own text and read only the live parts: the screen id (0x800A7854), its buttons and the button under the pointer (the town map's table and cursor), the times it prints and the car in the garage. Licence classes (B, A, International A cards), each class's eight tests with your times and total, the licence-required message, the machine test's three tests and each test's entry screen, and the car wash (the game's 3D car in the bay, WASH lit only when the car is dirty, bubbles and a banner after a wash). The briefing GTMAIN shows before each licence test (code, name, description, test car and time limit, AT / MT) is redrawn from the strings it prints, and so is the menu after a test: the test's code, name and award, the class's eight tests with their gold / silver / bronze medals, and Replay / Try Again / Try Session (with the test it starts from) / Save Replay / Records / Exit read from GTMAIN's list menu (0x8003B9F8) as it draws them. Records after a test (each session's eight best times, with left / right for the session) and the Save Replay memory card dialog (the game's 3D car in a panel, the dialog's title, messages and two choices) are redrawn too, through to the card's file list (its rows, what a new file needs, the card's free space as a meter) and the name entry (the name with its caret, the keys, END). The car dealers are redrawn as well (`runtime/gt_dealer.cpp`, over a new showroom at night, `tools/hd_fe.py fe_dealer`). GTMENU is a small page browser: each screen is a compiled page from `MENU_RAW.ARC` ("GTHTML", decompressed to 0x8009A754) listing its buttons and where each leads (another page, a car by its code, an action), so the new screens know every button's meaning from the page itself: each maker's front page (New Car / Used Car / Special Model / its works tuner, or New Car / Tune Up / Sell Car), the new car line-up (the cars from the car table: name, grade, price, power, with the game's thumbnail re-placed, and a panel for the car under the pointer), a car's page (the game's 3D car enlarged, colour, price, drivetrain, power, weight, Spec / Info / Buy, previous / next for used cars), Used Car's Buy / Sell, the used car list (rows and cursor read from what the game prints), the specifications and the buy dialogs (Will you buy? / You have bought / not enough credits). The tuning shops are redrawn too (over a new workshop, `tools/hd_fe.py fe_workshop`): each works tuner's or Tune Up hub with its eight categories, a category's parts, and each part with a drawing of it (HD remakes of the game's pictures drawn from scratch by `tools/hd_parts.py`: the hub's flat category pictograms, and each part page's line drawing rendered from a small 3D model of the part with hidden lines removed), its variants as chips (Sports / Semi-Racing / Racing, stages, clutch plates, stabilizer stiffness, tire type and compound), price or Purchased, power now and with the part, then Will you buy? / Fit it now? / installed with the power before and after. The part pages' names and descriptions are pictures in the game, so the new screens carry their own short texts. Selling the car in use (the 3D car, the price offered, Do you want to sell? / Sold) is redrawn as well. A car's Info page (its description) is redrawn as well: the game's 3D car, its numbers, and the description in two columns. The game's description pages are pictures with the text baked in, so `tools/hd_carinfo.py` reads that text from your disc into `hd/carinfo.txt` (Windows' own OCR engine); without that file the game's page is shown. The trade screens keep the game's look. The Test Results message before the menu keeps the game's screen, as do the other places (debug: `GT_DIRTY_CAR=1` dirties the car on the car wash screen, `GT_GTSCR_ALL=1` shows what any GTMENU screen draws, `GT_POST_AWARDS=3,2,1,0,...` sets the class's awards on the post-test menu) |
| Opening screens and loading | The publisher card and NOTICE (HD replacements of the boot EXE's two 640x480 pictures, with 16:9 side strips; the game's fades still apply) and the title screen (a redrawn front-end screen over the title movie: city backdrop, GT emblem, the four items with the game's cursor at GTOS 0x8004DACC) are drawn from scratch by `tools/hd_boot.py`. GTMAIN's "Loading..." (its loading task draws through 0x800288BC) becomes an animated HD loading screen (drifting light-trail backdrop, a rev counter that shifts up through the gears, tips); Custom Race shows the same screen from Start to the grid and mutes the game's menu sounds while the runtime presses through its screens |
| Open pit lanes and pit stops | `open_pits=1` under `[game]` (default; Options > Game Settings > Pit Lanes; `--closed-pits` turns it off): the courses keep their pit lanes but close the entry with a "PIT" block. Once per course, every collision wall that the game's own pit path (the end of AI line 3, then line 4, sampled every 2 m through the game's line interpolation) crosses is collapsed, and the block's vertices are lowered under the road (`runtime/gt_pits.cpp`; 2-5 walls per course, none on the Test Course). In Custom Race with tyre wear or fuel, driving into the pit lane holds the car to a 60 km/h limit and stops it at its box; the crew fits new tyres (4 s) and fills the tank (up to 6 s for an empty one), then the car is released (the countdown shows under the gauges). Opponents pit when their tyres pass their own wear limit (grip 70-54%, with two laps or more to go) or their fuel will not last to the finish, through the game's own pit-stop routine (0x80055030; its pit flag is set only around an opponent's call, so your car never triggers the GT mode pit menu); they slow to the pit limit before the lane, run down its middle, turn into their own box at the garage front (line 4's nodes are the boxes, one per grid slot), stand while the crew works (timed from when they actually stop) and rejoin at the pit limit. The game's walls block from one side only, so the lane gets two-sided walls of its own along the boxes: the pit wall's lane face (a car in the lane can no longer drive through it onto the track) and, where a course has none (High Speed Ring, Deep Forest), the garage fronts. A barrier slanting across the lane is opened over the lane's whole width (High Speed Ring's exit, whose invisible remainder used to stop cars near the pit wall), only blocks that stand on the ground are folded away (an overhead pit-exit light keeps its shape), and a lane fenced off along the track (Deep Forest) is opened along its entry and exit. The lane is found by its level too: where another part of the course passes under it (Special Stage Route 5), that road's walls and cars are left alone. In the lane an opponent steers gently and eases off the throttle while it turns, goes slower on worn tyres (55% grip: ~50 km/h), waits in its box while a car comes down the lane behind it, is eased off a lane wall it got wedged against, and gives its stops up if it gets stuck outside the lane's mouth. Headless (`GT_PITFORCE=<lap>` sends every opponent in on that lap): every opponent stops and rejoins on all eight courses with a pit lane, also on worn tyres, without a spin. A lane that crosses the finish line (High Speed Ring's) is followed through its own nodes past the lap's end, so its exit is opened too. The game's own pit requests (it sends every car in for the last lap of an Arcade race, along a line that ends in the pit entry) are dropped while the pits are open. Debug: `GT_PITLOG=1`, `GT_AUTOPILOT_LINE=3` (headless autopilot laps into the pits and stops) |
| Street-lamp glows | Night courses (SSR5, Clubman, SSR11): the lamp flares (GTMAIN 0x800267B4: six spikes and a hexagon whose tips wander as the view moves) are rewritten into one round radial glow per lamp, steady in size, kept in the game's ordering table and corrected for the 16:9 squeeze (`runtime/gt_lamps.cpp`; `GT_LAMPS=0` shows the game's flares) |
| Pop-up texts in HD | WRONG WAY and the other race messages, the replay's course title, the results (title, bars, order and gaps; in front of the interior cockpit) and the pause menu's Restart are drawn by the HD HUD |
| Rear-view mirror | `full_mirror=1`: the mirror draws the sky dome and the ring of distant hills too (the game gives it a flat sky colour), so it shows the HD sky and hills |
| High Speed Ring countryside | The course's HD sky carries a rendered 3D Japanese countryside in place of the game's distant hills: wooded foothills, terraced paddies and hamlets, hazy ranges and a snow-capped volcano at the end of the main straight (`tools/hd_countryside.py`, through `hd_sky.py`) |
| Music (XA-ADPCM streams: title, race) | Working |
| Geometry correction (wobble fix) | On (PGXP sub-pixel vertices, perspective-correct textures, and the camera's sub-unit position restored to scenery transforms); visual check in motion pending |
| Full-detail cars | Working (`full_detail_cars=1`): opponents keep their near model and wheels at any distance |
| Whole-track draw distance | Working (`full_track=1`): every track section is considered each frame, past the GTE's 32767-unit depth limit, with no extra emulated cost. The game keeps at most 64 sections in view per frame (Grand Valley's straights fill that), so the extra sections go in nearest to the camera first and what it drops is the farthest scenery (`GT_SECSTATS=1` logs the counts) |
| Smarter opponents | Working (`smart_ai=1`, Options > Game Settings > Opponents; `--original-ai` turns it off): opponents spread over the road instead of queuing on one line, brake earlier when off their line or in traffic, and race you - they pass on the side with room or ease off, leave room side by side and cover a faster car behind. Replays stay exact. Headless on four Arcade courses: car contacts 17 -> 2, pace within 1% |
| HD skies | Working (`hd_sky=1`, windowed build): each course's low-poly sky dome is replaced by an 8192x2304 panorama from `tools/hd_sky.py` (gradients measured from the original domes, plus new clouds, sun and halo, stars and city glow at night); the game's own ring of distant mountains / skyline still draws on top |

## Installing

Releases are one portable zip, `gtrecomp-<version>-Windows-x64.zip`, on the GitHub releases page; there is
no installer. You need your own disc image of Gran Turismo (USA) (Rev 1), SCUS-94194, as a .cue with its .bin, or as a .chd (`chdman createcd`).

**With RecompLauncher** (recommended): install the game from its page, pick your .cue (or .chd) when it asks and press
Play. Everything comes from `recomplauncher.json` in the zip:

- **Easy Setup**: the disc image is the one input (`--disc {input:game}`); the game starts straight into
  the title, with settings, saves, screenshots and the log in the game's `recompdata` folder (`--data`).
- **Checks your copy**: the launcher reads the disc's serial (`check.ids`) and compares the image with the
  Redump dump (`dumps`: CRC32 2b3845aa, 693668304 bytes) for the verified badge.
- **Setup step**: `gtrecomp.exe --prepare` (`runtime/prepare.cpp`) runs once after the pick and after every
  update, with no window. It checks the .cue and every track file (or the .chd), that the boot executable is the one this
  build was recompiled from (Rev 1), reads the whole image once to catch a damaged dump, and sets up the data
  folder; a wrong pick goes back to the launcher's disc row with the reason (`wrong-input`). It leaves
  `recompdata/cache/prepared.txt` and skips the work when nothing changed.
- **Settings in the launcher**: resolution, display mode, widescreen, HUD, draw distance, geometry
  correction, textures, HD presentation, controller, button prompts, vibration, triggers, wheel force feedback
  and the gameplay options, written to `gtrecomp.ini`.
- **Save backups**: `saves/` (the memory card, Custom Race and extra-course files) and `gtrecomp.ini`.
- **Mods**: texture packs in the `mods` folder beside the exe, opened from the game's page with *Open Mods
  Folder*. The manifest declares the loader (`"loader": "nrm"`, which installs `.rtz` packs) and the zip ships
  `portable.txt`, so the launcher puts mods in that folder; its Mods tab lists packs once the game has a
  GameBanana page whose id goes in `mods.gamebanana`. See below.

Started from RecompLauncher the game never checks for updates itself, starts full screen in Big Picture
mode (`RECOMPLAUNCHER_MODE`) and shows the button prompts of the pad the launcher saw (`RECOMPLAUNCHER_PAD`)
until another one is used.

**Without it**: unzip anywhere and run `gtrecomp.exe`; the startup window asks for the .cue or .chd once.

### Texture packs

A texture pack replaces any of the game's HD artwork by file name: a `.rtz` or `.zip` of PNGs, or a folder of
them, in `mods/` beside `gtrecomp.exe` (or in the data folder). The names are those in the `hd` folder
(`<hash>.png` for a picture the game uploads, `ui_*.png`, `race_*.png`, `sky_*.png`, `hill_*.png`, side
strips `<hash>_l.png` / `_r.png`); folders inside a pack don't matter. Packs load in name order and a later one
wins; a pack whose name starts with `-` is switched off. Original Game mode loads none.
Each pack is listed in `gtrecomp.log` with its image count (`runtime/hd_assets.cpp`, zips read by
`runtime/zip_read.cpp`).

## Building

Requirements: Python 3.12 (Pillow only for the debug tools), CMake, Ninja and clang (MinGW target).

```
py tools/setup.py "path/to/Gran Turismo (USA) (Rev 1).cue"
cmake -G Ninja -B build/bin -DCMAKE_BUILD_TYPE=Release
ninja -C build/bin
build/bin/gtrecomp.exe
```

A startup window comes up only when it is needed: on the first run (or when the disc image is missing or
the game turned it down) to pick the disc image, and when GitHub has a newer release (`[update] check=1`,
at most 2.5 s at startup; *Skip this version* writes `skip=`; copies RecompLauncher manages are not
checked). `--launcher` shows it any time, `--no-launcher` never. Every setting is on the game's own
**Options** screen (`runtime/options_pages.cpp`): after the game's Configuration 1 and 2 (Configuration 3
and Analog Setting 1P / 2P are left out) come Game Settings, Display, Picture Quality, Button Mapping and
Racing Wheel, in the game's own layout, page slide and sounds - Left / Right past
Configuration 2 or Configuration 1 brings them up, Cross edits a page, Up / Down rows, Left / Right
values, Triangle / Circle back. Game Settings also has vibration, button prompts and **Exit Game** (Cross
twice quits to the desktop); Display Mode switches between a window and borderless full screen (F11 too). Changes take effect at once (the resolution at the
next start) and are written to `gtrecomp.ini`. **Button Mapping** maps every PlayStation button plus
steering, gas and brake to a controller, keyboard and wheel input: Cross on a cell and press the input
(Esc keeps it, nothing for 6 s too), Square clears; the same input moves off any other button. It writes
the `[input]` bindings (`wheel.b<n>`, `wheel.hat_up`, `wheel.<axis>+/-` are wheel sources) and the
`[wheel]` axes. **Racing Wheel** shows the wheel, sets the steering lock, pedal direction, force direction
and each force feedback strength (16-step bars like the game's volume), and has test pushes to check the
force direction. **Game Settings > Cars & Courses: All Open**
(`unlock_all=1` under `[game]`, the default) makes every Arcade course and all ten
makers' cars selectable without touching the save: it only changes the answer of the game's course-unlock
check (`GTOS 0x80023C0C`) and the maker count; the Arcade menu then leaves out Bonus Items.

**Extra Arcade courses** (Options > Game Settings; `arcade_extra_courses=1` under `[game]`, `--no-extra-courses` to turn
them off) adds four courses the disc carries but the Arcade never offers, for single race, time trial and
2 player battle: 9 Special Stage Route 11 (`arcade_outbahn`), 10 Autumn Ring Mini (`arcade_mini`),
11 Sunset Coast Road (`end`, a 1.1 mile seaside loop at sunset that no executable names; the name is ours)
and 12 the Test Course (`speed`, GT mode's 3.3 mile machine-test oval; Custom Race has it too).
Missing menu art is made at run time: number badges 9-12, and course maps drawn from the track geometry.
Mini shows Autumn Ring's preview; the coast road and the Test Course have none. Like the other bonus courses
each opens once the course four places before it is cleared at all three difficulties (Autumn Ring, Deep
Forest, Special Stage Route 5, Grand Valley Speedway); with everything unlocked (the default) they are always
open and the Arcade menu no longer mentions winning for them. Their records and clear flags are kept in
`saves/ssr11_arcade.bin`, `saves/autumn_mini_arcade.bin`, `saves/sunset_coast_arcade.bin` and
`saves/test_course_arcade.bin`; the memory card save is unchanged (see `runtime/arcade_courses.cpp`).
Debug: `GT_ARCADE_COURSE=<COURSE.DAT name>` races any course in place of the one picked, e.g.
`arcade_rev_outbahn`, `rogotest`.

Settings are in `gtrecomp.ini` (written on first run): resolution, widescreen, HUD layout, PGXP, texture
filtering and every controller binding. In the game's options, set the controller to analog to get
proportional steering, throttle and brake.

**HD skies** are generated, not extracted: `py -3.12 tools/hd_sky.py build/bin/hd` writes `sky_<course>.png` for
every course (a few minutes; `--only end,testline` for some, `--size` for another resolution). Without them the
game's sky is drawn as before. `GT_SKYLOG=1` dumps the sky model of the course raced (`sky_<course>.bin`), and
`tools/sky_model.py` turns it into a reference panorama of the original sky.

**HD front-end art**: `py -3.12 tools/hd_menu.py --run build/bin/gtrecomp.exe "path/to/game.cue" build/bin/hd`
plays the title and Arcade screens windowed (about a minute; a window opens) with `GT_HDDUMP=1` to learn which
pictures exist, what each is and where its parts sit, then draws new art for them (nothing is resampled from the
game's pixels) and renders the backdrop scene (`--no-scene` skips that part).

**Redrawn front-end backdrops**: `py -3.12 tools/hd_fe.py build/bin/hd` writes `ui_fe_menu.png`, `ui_fe_garage.png`,
`ui_fe_course.png`, `ui_fe_loading.png` and `ui_gt_town.png` (about a minute); without them the redrawn screens sit on a plain gradient.
`py -3.12 tools/hd_boot.py build/bin/hd` draws the opening screens (publisher card, NOTICE, title backdrop, GT emblem) and
writes their `refmean.txt` entries.
`py -3.12 tools/hd_parts.py build/bin/hd` draws the tuning shops' pictures (`ui_parttile_*` category pictograms, `ui_partpic_*` part drawings).
`py -3 tools/hd_carinfo.py "<disc .cue>" build/bin/hd` reads the dealers' car descriptions from the disc's description pictures into `hd/carinfo.txt` (Windows OCR, `tools/winocr.ps1`; about 15 s). The text stays in your local asset folder.

**Course map outlines**: `py tools/course_maps.py` races every course once headless (a Custom Race, about three
minutes) and writes each course's section start points, in lap order, to `runtime/course_maps.inc`.

**HD distant hills** come from your own disc: `py -3.12 tools/hd_hills.py --run build/bin/gtrecomp.exe "path/to/game.cue" build/bin/hd`
races every course headless (about a minute), captures each hill panel as the game decodes it (`GT_HILLLOG=1`) and writes
`hill_<course>_<key>.png`; without them the original panels are drawn.

Debug: `GT_TELEMETRY=1` logs the player's car and controls, `GT_FAKE_TRIGGERS=F,GAS,BRAKE` (headless) holds analogue
gas / brake from frame F, `GT_FAKE_DRIVE=F:GAS:BRAKE:STEER,...` (headless) switches gas / brake (0-255) and wheel steering (-100..100 %) at each frame F, `GT_PAUSELOG=1` logs the pause menu, `GT_RAMDUMP=F1,F2` (headless) writes RAM snapshots. `GT_HOSTLOG=1` (windowed) logs host time per vblank (spikes over 12 ms, and a summary every 300).
`GT_AILOG=1` logs the opponents (state every 3 s, impacts; `=2` adds a per-tick trace of the cars each one sees),
`GT_AUTOPILOT=1` (headless) drives the player's car round the racing line so races finish into their replay.

Headless runs for testing: `gtrecomp.exe --headless --frames N --dump-every K --press start@5000+4,cross@5500+4`.

The test switches (`--headless`, `--press`, `--frames`, `--dump-every`, `--log`, `--unlock-tracks`,
`--shots`, `--test-func`, ...) and every `GT_*` debug variable above exist only in developer builds
(`-DGT_DEV_TOOLS=ON`, the default for a local build). **Releases** come from `tools/release.ps1`, which builds
with `-DGT_DEV_TOOLS=OFF`, refuses an exe that still contains them, and packs
`build/dist/gtrecomp-<version>-Windows-x64.zip` (the exe, `hd/`, `recomplauncher.json`, `portable.txt`, an empty
`mods/`); `-Publish` creates the GitHub release (`-Prerelease` for a RecompLauncher beta).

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
