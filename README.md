# GT Enhanced (static recompilation)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

**GT Enhanced** is a native Windows version of *Gran Turismo* (PlayStation, 1997/1998),
made by statically recompiling the game's original MIPS code to C. The game runs at 1440p and up,
in true widescreen, with corrected geometry, the whole course drawn to the horizon, a redrawn HD
HUD, HD skies, redrawn Arcade and Simulation mode screens, an in-car cockpit view, modern
controllers and racing wheels with force feedback, and a set of optional gameplay changes. All
of it is set from the game's own Options screen.

**Preservation Mode** turns every one of those changes off and plays the game exactly as it was
on the PlayStation. It is one setting away, and one button press brings you back
([see below](#preservation-mode)).

![High Speed Ring in GT Enhanced: 16:9, HD HUD, HD sky, whole course drawn](docs/screenshots/race.jpg)

> **Bring your own disc.** This project contains no game data and downloads none. It runs from
> your own copy of the North American disc (**SCUS-94194**, *Gran Turismo (USA) (Rev 1)*) as a
> `.cue` / `.bin` or `.chd` image.
>
> This is an unofficial fan project. It is not made, endorsed or supported by Sony Interactive
> Entertainment or Polyphony Digital and has no connection with them. *Gran Turismo* is a
> trademark of its owners.

**[Download the latest release](https://github.com/Stormy1701/GT-Enhanced/releases/latest)**

---

## What's new in 0.9.5

- **2 Player Battle works:** plug in a second controller and it is player 2 on the split screen.
  The second pad you connect (Xbox pads first, then DualSense / DualShock 4) drives the second
  car with the same pad bindings as player 1, with its own rumble and a red light bar on a
  PlayStation pad. The keyboard and a racing wheel stay with player 1. A PlayStation pad that
  Steam Input or DS4Windows also shows as an Xbox pad isn't taken as a second player.
- **Split-screen HUD:** each half shows its own lap, position, tachometer and speed in HD, and the
  other player's wheels and shadow no longer jump sideways in widescreen.
- **Smoother races** on Special Stage Route 5, Special Stage Route 11 and Autumn Ring: busy frames
  that dropped the frame rate there are much cheaper to draw.
- **Smart AI** no longer steers towards the wall it's already running wide to, so opponents stop
  scraping the same corner every lap.
- **Crash reports:** if the game crashes, `gtrecomp.log` gets a report (with `gtrecomp_crash.dmp`
  and `ram_dump.bin` beside it) and the game tells you what to send.
- **Graphics start-up:** on PCs where the usual window mode isn't available, the game falls back to
  older ones instead of failing, and if Direct3D 11 can't start at all it says so instead of
  showing a black window.
- **Fixed:** the original licence briefing screen flashing up when you choose Try Again, and the
  GT World Cup description (it has six races).

### 0.9.41

- **Fixed: keyboard and d-pad steering.** The arrow keys and the d-pad (Steer Left / Steer Right)
  now steer the car in a race. The Steering row's Keyboard cell on **Driving Controls** shows and
  sets those two keys.

### 0.9.4

- **Jukebox and the European and Japanese race music:** add your European or Japanese disc
  (either or both) and their race music plays in Enhanced Mode. The new **Jukebox** page picks the
  music (the game's own, one region, every region, or your own playlist), shuffled or in order, and
  Cross on a song plays it right there so you can hear it before adding it.
- **Right-hand drive:** in the cockpit view, Japanese and British cars put you in the right-hand
  seat. The American cars (Chevrolet and Dodge) stay left-hand drive.
- **Metric units:** Options > Display > Units shows km/h on the race HUD and kg and cm on every
  car screen.
- **Driving and menu controls are separate:** a button can shift in a race and still confirm or go
  back in the menus. **Driving Controls** and **Menu Controls** replace the Button Mapping page,
  and any keyboard key can now be bound.
- **Fixed:** no cars on the Custom Race car page on a new install (the car list is now read in the
  background at the first start), and Custom Race choosing its opponents from the wrong set of cars.
- **Stutter reports:** `gtrecomp.log` now records the graphics card, driver, monitor refresh rate,
  resolution and the race's frame timing, to track down the race stutter some players see.

### 0.9.3

- **Shift on the pad's face buttons:** A shifts up and X shifts down while you drive (they stay
  Cross and Square in menus, pause and replays), and a wheel's paddles shift. The Button Mapping
  page now names each row by what it does in the game: Shift Up, E-Brake, Look Back and so on.
- **Bumper view is back:** with the cockpit on, R1 goes cockpit, bumper, then the two chase views.
- **Preservation Mode** now draws at the PlayStation's own 320x240, so the polygon wobble looks
  as it did on the console instead of sharpened by a high resolution.
- **Preservation+** gets three switches on its panel: the cockpit view, stable braking and the
  smarter opponents.
- **Fixed:** frame-rate drops on the GT League and championship screens (their trophies were
  rebuilt from thousands of shapes every frame); street-lamp glows smearing into streaks and
  distant lamps drawing as white triangles; buildings popping in and out on Special Stage
  Route 11 at night; SSR11's lower road showing through the bridge deck; the record name entry
  after a race falling back to a placeholder card.

### 0.9.2

- **Fixed:** races could crash ("call to unknown code address") with Draw Distance set to
  Original and Car Detail on Full. Busy frames such as the start grid overflowed the game's own
  128 KB of drawing room into its stack, on any course. Races now always use the larger buffers
  Whole Track already used; nothing changes on screen.

### 0.9.1

- **Preservation+:** the original game's menus and gameplay with races kept sharp (see
  [below](#preservation)).
- **News on the title screen:** announcements and update notes, with a full article reader.
- **Updates install themselves** from Options, checked against the release's SHA-256.
- **Fixed:** black seams across the track, black bars in the rear-view mirror in 16:9, and
  flashes of the original menus between redrawn screens.

### 0.9.0

The first public release. Arcade mode and Simulation (Gran Turismo) mode are both playable from
start to finish.

- **Graphics:** 1440p (up to 4K), true 16:9 in races, geometry correction, the whole course
  drawn with no pop-in, full-detail opponent cars, HD skies and distant hills.
- **HD presentation:** a redrawn race HUD, redrawn title, Arcade, Simulation, dealer, tuning,
  licence and Options screens, and an animated loading screen.
- **Cockpit view:** the in-car camera moves to the driver's seat, with a dashboard, working
  gauges and a steering wheel; the bumper view stays one R1 press away.
- **Controllers:** Xbox, DualSense and DualShock 4 pads with analogue gas and brake on the
  triggers, DualSense adaptive triggers, and DirectInput racing wheels with force feedback.
- **Gameplay:** Custom Race, four extra Arcade courses, smarter opponents, stable braking,
  Restart in the pause menu, autosave, garage sorting and dealer test drives.
- **Preservation Mode:** the original PS1 game, with every enhancement off.
- **Preservation+:** the original game, menus and gameplay, with races at up to 4K in true 16:9,
  the whole course drawn and no wobble.
- **RecompLauncher:** install, check your disc and update from
  [RecompLauncher](https://recomplauncher.com). Texture packs are supported.

---

## Contents

- [Installing](#installing)
- [Enhanced and original, side by side](#enhanced-and-original-side-by-side)
- [Preservation Mode](#preservation-mode)
- [Preservation+](#preservation)
- [Graphics](#graphics)
- [HD presentation](#hd-presentation)
- [Simulation mode](#simulation-mode)
- [Gameplay options](#gameplay-options)
- [Controls, controllers and wheels](#controls-controllers-and-wheels)
- [Options screen](#options-screen)
- [Texture packs](#texture-packs)
- [Keys and command line](#keys-and-command-line)
- [Where things are](#where-things-are)
- [Building from source](#building-from-source)
- [How it works](#how-it-works)

---

## Installing

Each release is one portable zip, `gtrecomp-<version>-Windows-x64.zip`. There is no installer.

**With [RecompLauncher](https://recomplauncher.com)** (recommended): install the game from its
page, pick your `.cue` or `.chd` when it asks, and press Play. The launcher:

- checks your copy: it reads the disc's serial and compares the image with the Redump dump;
- runs a one-time setup step (`gtrecomp.exe --prepare`) that checks every track file, makes sure
  the boot executable is Rev 1 and reads the whole image once to catch a damaged dump;
- keeps the most-used settings on the game's page, backs up your saves and settings, and
  installs texture packs into the game's `mods` folder;
- installs new releases itself.

**Without it:** unzip anywhere and run `gtrecomp.exe`. The first time, a small window asks for
your `.cue` or `.chd` file. If the disc folder sits next to the program, it's found by itself.
When a new release is out, the same window offers it at startup: **Install update** downloads
the release zip, checks it against the release's SHA-256, unpacks it over the program folder
(your settings, saves and mods stay) and starts the new version.

1. Make a disc image of your *Gran Turismo (USA)* disc (Rev 1, SCUS-94194) as `.cue` + `.bin`
   files, or as a `.chd` (`chdman createcd` from that `.cue`).
2. Unzip the release and start `gtrecomp.exe`.
3. Choose your `.cue` or `.chd` file. The game starts straight into the title screen.

**Requirements:** Windows 10 or 11, 64-bit, and a graphics card with a Direct3D 11 driver. A
controller or wheel is recommended; keyboard works too.

The program is not code-signed. If Windows SmartScreen says *"Windows protected your PC"*, choose
**More info**, then **Run anyway**.

---

## Enhanced and original, side by side

*Left: GT Enhanced with its defaults (1440p, 16:9, every enhancement on). Right: the
same moment in [Preservation Mode](#preservation-mode), the game as it was on PS1: 4:3, the
original HUD and screens, the game's own draw distance and handling. Every enhancement can also
be turned on or off on its own.*

| | Enhanced | Original (Preservation Mode) |
|---|---|---|
| Race | ![Enhanced race](docs/screenshots/race.jpg) | ![Original race](docs/screenshots/race_original.jpg) |
| Draw distance and sky | ![Enhanced banking](docs/screenshots/race_banking.jpg) | ![Original banking](docs/screenshots/race_banking_original.jpg) |
| Title | ![Enhanced title](docs/screenshots/title.jpg) | ![Original title](docs/screenshots/title_original.jpg) |
| Arcade menu | ![Enhanced Arcade menu](docs/screenshots/arcade_menu.jpg) | ![Original Arcade menu](docs/screenshots/arcade_menu_original.jpg) |
| Car select | ![Enhanced car select](docs/screenshots/car_select.jpg) | ![Original car select](docs/screenshots/car_select_original.jpg) |
| Course select | ![Enhanced course select](docs/screenshots/course_select.jpg) | ![Original course select](docs/screenshots/course_select_original.jpg) |
| Simulation mode town | ![Enhanced town map](docs/screenshots/town_map.jpg) | ![Original town map](docs/screenshots/town_map_original.jpg) |

| Area | Enhancement | Setting |
|---|---|---|
| Graphics | Internal resolution up to 4K (default 1440p) | Options > Display |
| | True 16:9 in races (a wider view, not stretched) | `widescreen` |
| | Geometry correction: no wobbling polygons or swimming textures | `pgxp` |
| | Whole course drawn, no pop-in | `full_track` |
| | Full-detail opponent cars at any distance | `full_detail_cars` |
| | HD skies and HD distant hills, also in the mirror | `hd_sky`, `hd_hills`, `full_mirror` |
| | Smooth or sharp textures | `texture_filter` |
| HD presentation | Race HUD redrawn at full resolution | `hud_style` |
| | Redrawn title, Arcade, Simulation, dealer, tuning, licence and Options screens | `menu_art` |
| | Cockpit interior for the in-car view | `interior_view` |
| Controls | Xbox, DualSense and DualShock 4 pads and keyboard, all remappable | Options > Driving Controls / Menu Controls |
| | Gas and brake each on its own analogue trigger | `analog_triggers` |
| | DualSense adaptive triggers | `trigger_effects` |
| | Racing wheels with force feedback | Options > Racing Wheel |
| Gameplay | Custom Race: any car, any course, any number of laps | Arcade menu |
| | Four extra Arcade courses | `arcade_extra_courses` |
| | Every Arcade course and maker open, without changing your save | `unlock_all` |
| | Smarter opponents | `smart_ai` |
| | Stable braking | `stable_braking` |
| | Restart in the pause menu | `restart_option` |
| | Metric units: km/h, kg and cm | `units` |
| | Jukebox: race music from the European and Japanese discs, or your own playlist | Options > Jukebox |
| | Autosave | `autosave` |
| The original game | Preservation Mode: every enhancement off | `original_game=1` |
| | Preservation+: the original game with HD 16:9 races | `original_game=2` |

---

## Preservation Mode

Preservation Mode is the game as it was on the PlayStation. Every enhancement is off:

- the game's own 4:3 picture and field of view, its own draw distance, and the PlayStation's
  wobbling polygons and affine textures, drawn at the PlayStation's own 320x240 (scaled up to
  fill the screen), so the wobble looks as it did on a PlayStation rather than sharpened by a
  higher resolution;
- the original HUD, title, menus, Simulation mode screens and Options screen, with none of the
  HD artwork and no texture packs;
- the original opponents, handling, course list and unlock rules, and the game's
  own memory card saves, with no autosave;
- the game's own speed units (mph) and controls, with no analogue trigger split or adaptive
  trigger effects.

What stays: the window or full screen setting and your controller, keyboard and wheel
bindings, so your controls keep working. For the game at your internal resolution, use
Preservation+. Your memory card is the same in both modes, so progress carries over either way.

| The original game, unchanged | Getting back |
|---|---|
| ![Original High Speed Ring](docs/screenshots/race_original.jpg) | ![The Preservation Mode panel](docs/screenshots/preservation_panel.jpg) |

**Turning it on:** Options > Game Settings > **Mode: Preservation**, then **Restart Now**. You
can also set `original_game=1` under `[game]` in `gtrecomp.ini`, or start the game with
`--preservation` for one run.

![Options > Game Settings with the game mode at the top](docs/screenshots/options_game.jpg)

**Getting back:** in Preservation Mode the Options screen is the game's own, so the way back is a
small panel of its own. Press **Esc** or **F1**, or hold the pad's **Select / View / Create**
button for a second. The game pauses and the panel offers **Enhanced Mode** (restarts with every
enhancement on), **Preservation+**, **Quit Game** and **Continue**. Progress since your last
memory card save is lost on a restart, as it would be on a PlayStation.

---

## Preservation+

Preservation+ sits between the two: everything is the game as it was on the PlayStation, its
title, menus, Simulation mode screens and Options screen, the original handling and opponents,
the original licence target times, the course list and the memory card saves, except the races
themselves, which get four things:

- the internal resolution, up to 4K;
- true 16:9: the game's own 3D view widened, with the original HUD moved out to the screen edges
  (`hud` in `gtrecomp.ini`);
- the whole course drawn, with no pop-in;
- geometry correction, so polygons and textures no longer wobble.

Each follows its own setting (`widescreen`, `full_track`, `pgxp`), on by default. Textures stay
sharp, the HUD and skies are the game's own, and the cars keep their own detail levels.

**Turning it on:** Options > Game Settings > **Mode: Preservation+**, then **Restart Now**, or
`original_game=2` under `[game]` in `gtrecomp.ini`, or `--preservation-plus` for one run. The way
back is the same panel as in Preservation Mode (**Esc**, **F1** or holding **Select**), which
offers Enhanced Mode and Preservation Mode.

**Game options:** the same panel also has three of Enhanced Mode's game options, each off (the
game's own) until you turn it on with Left / Right: **In-Car View** (the cockpit view from the
driver's seat, with the bumper view next in the R1 cycle), **Handling** (stable braking) and **Opponents** (the smarter AI). They change at
once and are remembered for Preservation+ (`plus_interior_view`, `plus_stable_braking`,
`plus_smart_ai` under `[game]`). The licence target times stay the original ones either way.

---

## Graphics

### Resolution and widescreen

The game draws into a scaled Direct3D 11 target: 1440p by default, choices from native
320 x 240 up to 4K. In races and replays, widescreen widens the game's own 3D projection, so you
see more of the course to the sides instead of a stretched picture. Menus, car and course select
and loading screens keep their 4:3 layout, filled out to 16:9 by the redrawn screens. The HUD
stays in 4:3 proportions, pulled to the screen edges by default (`hud=2`; `hud=1` keeps it
centred).

### Geometry correction

The PlayStation snaps every vertex to a whole pixel and maps textures without perspective, so
polygons jitter and textures swim. With `pgxp=1` vertices keep their sub-pixel positions,
textures are perspective-correct, and the camera's exact position is used for the scenery, so
roads and walls stay still as you drive.

### Draw distance and detail

- **Whole course** (`full_track=1`): each part of a course normally lists only the 11-22 sections
  visible from it. Every section is now considered each frame and the GTE's depth limit is
  lifted, so the course is drawn to the horizon. The game's own timing is unchanged.
- **Full-detail cars** (`full_detail_cars=1`): opponents keep their near model and wheels at any
  distance.

### Skies, hills and lights

- **HD skies** (`hd_sky=1`): each course's low-poly sky dome is replaced by a high-resolution
  panorama, with clouds, sun, stars and city glow matched to the original colours. High Speed
  Ring gets a rendered Japanese countryside with a snow-capped volcano at the end of the main
  straight.
- **HD distant hills** (`hd_hills=1`): the ring of distant mountains is redrawn with smooth
  colour and natural ridge lines.
- **Rear-view mirror** (`full_mirror=1`): the mirror shows the sky and hills too.
- **Street lamps:** the night courses' six-pointed lamp flares, and the lights on gantries and
  signs, become steady round glows.

---

## HD presentation

### Race HUD

With `hud_style=1` (default) every character of the race HUD (lap, position, timers, records,
gear, speed, course name, countdown) is drawn at output resolution in the game's own colours and
outline, instead of scaling the 320 x 240 bitmap font. The rev counter is redrawn from its exact
geometry. Race messages, results and the replay's course title are redrawn the same way.

### Cockpit view

The game's in-car camera (R1 cycles the views) moves to the driver's seat (`interior_view=1`)
and gets a car interior drawn at output resolution: headliner, A-pillars and door mirror, a
dashboard whose rev counter and speedometer follow the car, and a steering wheel that turns with
yours. Race cars get a racing wheel and a roll cage. Looking back shows the rear window.
Japanese and British cars are right-hand drive, so you sit on the right; the American cars
(Chevrolet and Dodge) keep the left-hand seat.
The game's own bumper view is still there: R1 goes cockpit, bumper, then the two chase views.

![The cockpit view](docs/screenshots/interior.jpg)

### Redrawn screens

The title, the Arcade menus (difficulty, maker, car, colour, transmission, course), Custom Race,
two-player battle, Replay Theater, memory card screens and the Options screen get new 16:9
layouts over backdrops drawn from scratch. The game still runs every screen: cursors, cars and
records are read from it each frame, and its 3D cars are kept. Every string is drawn with an HD
font. Course maps are redrawn as vector lines from each course's own track data, and the course
preview videos were remade from the recompiled game. Loading becomes an animated screen with
driving tips.

In Enhanced Mode the game's own menus are never shown, not even for a frame. Outside the race,
its replays and the movies, the game's picture is never put on screen. When no redrawn screen
covers it, the last redrawn screen stays up for a moment (page changes, the hand-off into a race).
After that the backdrop is shown, and after three seconds a card naming the screen. The game keeps
running behind it. Preservation and Preservation+ show the game's menus as before. Debug:
`GT_GATE=0` turns this off, `GT_GATELOG=1` logs where it steps in.

| Course select | Loading |
|---|---|
| ![Course select](docs/screenshots/course_select.jpg) | ![Loading screen](docs/screenshots/loading.jpg) |

---

## Simulation mode

Gran Turismo mode is playable from start to finish: licences, dealers, tuning, races and the
garage. Its screens are redrawn too. GTMENU draws most of them as one 640 x 480 picture with the
text baked in, so the new screens carry their own text and read only the live parts (credits,
day, cars, times and the button under the pointer) from the game.

| | Enhanced | Original (Preservation Mode) |
|---|---|---|
| Town map | ![Enhanced town map](docs/screenshots/town_map.jpg) | ![Original town map](docs/screenshots/town_map_original.jpg) |
| Dealer | ![Enhanced dealer](docs/screenshots/dealer.jpg) | ![Original dealer](docs/screenshots/dealer_original.jpg) |
| Used car list | ![Enhanced used car list](docs/screenshots/used_car_list.jpg) | ![Original used car list](docs/screenshots/used_car_list_original.jpg) |
| Car page | ![Enhanced car page](docs/screenshots/used_car.jpg) | ![Original car page](docs/screenshots/used_car_original.jpg) |
| Licence center | ![Enhanced licence center](docs/screenshots/licence.jpg) | ![Original licence center](docs/screenshots/licence_original.jpg) |

- **Town map:** a night town with the sixteen places as new icons, a panel for the place under
  the arrow, and your credits, day and car.
- **Dealers:** each maker's front page, the new and used car line-ups, every car's page with the
  game's 3D car enlarged, specifications, descriptions and the buy dialogs.
- **Tuning shops:** each category's parts, with new drawings of every part, its variants, price,
  and the power before and after.
- **Licence center, machine test and car wash:** each class's eight tests with your times and
  awards, the briefing before a test, and the menu and records after it.
- **Garage:** sort your cars by recently used, last acquired, maker, country, power, drivetrain
  or weight (L1 / R1). Race pages show whether the car in use can enter, and Square opens the
  garage with only the cars that can.
- **Test drives:** Square on a dealer's car page offers a test drive on Grand Valley East or the
  Test Course. Afterwards your save is put back as it was.

| Licence tests | Test briefing |
|---|---|
| ![Licence tests](docs/screenshots/licence_tests.jpg) | ![Test briefing](docs/screenshots/licence_briefing.jpg) |

---

## Gameplay options

All of these are on the Options screen's **Game Settings** page (and in `gtrecomp.ini`). Each
one is off in Preservation Mode.

- **Custom Race** (third in the Arcade menu): any road car or race car on any of 22 circuits
  (every venue forwards and reversed, the Test Course and Sunset Coast Road), 1-50 laps, any
  colour the car comes in, automatic or manual, and opponents picked by power to weight (Easy
  slower, Matched equal, Hard quicker).
- **Extra Arcade courses** (`arcade_extra_courses=1`): four courses the disc carries but the
  Arcade never offers: Special Stage Route 11, Autumn Ring Mini, Sunset Coast Road (a seaside
  loop at sunset that no menu names) and the Test Course. Their records are kept in their own
  files, so the memory card save is unchanged.
- **Cars & Courses: All Open** (`unlock_all=1`): every Arcade course and all ten makers' cars,
  without touching your save.
- **Smarter opponents** (`smart_ai=1`): opponents spread over the road instead of queuing on one
  line, brake earlier in traffic, and race you: they pass on the side with room, leave room side
  by side and cover a faster car behind. In testing, car contacts fell from 17 to 2 with the pace
  unchanged. Replays stay exact.
- **Stable braking** (`stable_braking=1`): braking or lifting off with the wheel turned no longer
  snaps your car round. The game moved about a third of the rear's grip to the front under
  braking; that shift is halved for your car. Straight-line braking is unchanged.
- **Restart** (`restart_option=1`): "Restart" in the in-race pause menu for races, time trials
  and licence tests.
- **Units** (`units=metric`, Options > Display): speed in km/h on the race HUD, weights in kg and
  car sizes in cm on every car screen (torque in kgm, engines in cc, as the Japanese release
  shows them). Power stays in HP. `imperial` keeps the US game's mph, lb and inches.
- **Jukebox** (Options > **Jukebox** and **Music Discs**): the European (SCES-00984) and Japanese
  (SCPS-10045) releases have different race music from the US game. Add either disc image, or
  both, on the **Music Discs** page (*Add or Remove Discs* opens the launcher) and their songs
  play in races and licence tests. **Music** picks Original (the game's own choice), one region,
  All Regions or My Playlist; **Play Order** is Shuffle or In Order. Every song of every installed
  disc can go in My Playlist, and Cross on a song plays it on the page first. Only the music is
  read from those discs; the game itself still runs from your US disc.
- **Autosave** (`autosave=1`): the save on memory card slot 1 is written as soon as your progress
  changes (a result, buying or selling a car, fitting parts), with a "Progress saved" card. It
  never writes before your save has been loaded, so a new game cannot replace one.

---

## Controls, controllers and wheels

- **Pads:** Xbox (XInput) pads, and the DualSense and DualShock 4 read directly over USB or
  Bluetooth, with no Steam Input or DS4Windows needed. The game sees an analogue DualShock: the
  left stick steers and rumble comes from the game's own motors.
- **Analogue gas and brake** (`analog_triggers=1`): each trigger drives its own pedal, so both can
  be held at once, through the game's own analogue (neGcon) path.
- **DualSense adaptive triggers** (`trigger_effects=1`): brake resistance that hardens with
  speed, and throttle resistance that buzzes on the rev limiter.
- **Racing wheels** (DirectInput: Logitech, Thrustmaster, Fanatec and others): steering without a
  dead zone, independent pedals, and force feedback from the car's own motion: the tyres' pull
  through corners that lightens past the grip limit, braking load, hits, kerbs and bumps, and a
  soft lock at the steering lock you set. Each part has its own strength on the **Racing Wheel**
  page, with test pushes to check the direction.
- **Remapping:** driving and the menus have separate bindings, so a button can shift in a race and
  still confirm or go back in the menus. Every driving action (steering, gas, brake, Shift Up / Down,
  E-Brake, Reverse, Change View, Look Back, Pause, Steer Left / Right) is set on the **Driving
  Controls** page and the menu buttons on the **Menu Controls** page, each for pad, keyboard (any
  key) and wheel. Older settings files are converted once: the driving actions keep their buttons
  and the menu buttons go back to their defaults.
- **Shifting:** by default the pad's A shifts up and X shifts down while you drive, and stay Cross
  and Square everywhere else; a wheel's paddles shift too.
- **Two players:** for Arcade's 2 Player Battle, the second pad connected (Xbox pads first, then
  PlayStation pads) is player 2 on controller port 2, with the same pad bindings and its own rumble.
  The keyboard and a wheel always belong to player 1.

**Default controls**

| PlayStation | Pad | Keyboard |
|---|---|---|
| Steer | Left stick | Left / Right |
| Gas / brake (analogue) | Right trigger / left trigger | |
| Cross / Circle / Square / Triangle | A / B / X / Y | Z / X / A / S |
| L1 / R1 | LB / RB | Q / W |
| Shift down / up (L2 / R2) | X / A while driving | E / R |
| Start / Select | Menu / View | Enter / Backspace |
| D-pad | D-pad | Arrow keys |

In the game's own Options, set the controller to analogue to get proportional steering.

---

## Options screen

Every setting is on the game's own **Options** screen, in its own layout, page slide and sounds.
After the game's Configuration 1 and 2 come **Game Settings**, **Display**, **Picture Quality**,
**Driving Controls**, **Menu Controls**, **Racing Wheel**, **Jukebox** and **Music Discs**: press
Left / Right past Configuration 2 to reach them.
Cross edits a page, Up / Down picks a row, Left / Right changes a value. Changes take effect at
once (the resolution at the next start) and are saved to `gtrecomp.ini`. Game Settings also has
vibration, button prompts and **Exit Game**.

The startup window comes up only when it's needed: on the first run to pick the disc image, and
when GitHub has a newer release (copies RecompLauncher manages are not checked).

---

## Texture packs

A texture pack replaces any of the game's HD artwork by file name: a `.rtz` or `.zip` of PNGs, or
a folder of them, in the `mods` folder beside `gtrecomp.exe`. The names are those in the `hd`
folder (`<hash>.png` for a picture the game uploads, `ui_*.png`, `race_*.png`, `sky_*.png`,
`hill_*.png`); folders inside a pack don't matter. Packs load in name order and a later one wins;
a pack whose name starts with `-` is switched off. Preservation Mode loads none. Each pack is
listed in `gtrecomp.log` with its image count.

---

## Keys and command line

| Key | Action |
|---|---|
| F11 / Alt+Enter | Window / borderless full screen |
| F12 | Screenshot (into `screenshots\`) |
| Tab (hold) | Fast-forward |
| Esc / F1 | Preservation Mode and Preservation+: the panel back to Enhanced Mode |

| Option | Effect |
|---|---|
| `--disc <file.cue\|file.chd>` | Start this disc image |
| `--data <folder>` | Keep the settings, saves, screenshots and log in this folder |
| `--preservation` | Preservation Mode for this run (`--original-game` also works) |
| `--preservation-plus` | Preservation+ for this run |
| `--launcher` / `--no-launcher` | Show / skip the startup window |
| `--original-ai`, `--original-handling`, `--no-extra-courses` | The game's own opponents, handling or course list for this run |
| `--no-widescreen`, `--no-pgxp`, `--no-filter`, `--no-full-track` | Turn an enhancement off for this run |
| `--skip-fmv` / `--play-fmv` | Skip or play the intro movie |

---

## Where things are

| Path | Contents |
|---|---|
| `gtrecomp.exe` | The game |
| `gtrecomp.ini` | All settings and controller bindings |
| `saves\card1.mcd` | Memory card 1 |
| `saves\` | Also Custom Race settings, extra-course records and the garage order |
| `screenshots\` | F12 screenshots |
| `hd\` | The HD artwork, skies and hills |
| `mods\` | Texture packs |
| `gtrecomp.log` | Log of the last run |

With `--data <folder>` (or under RecompLauncher, its `recompdata` folder) the ini, `saves\`,
`screenshots\` and the log go there instead; the program and `hd\` stay where they are.

---

## Building from source

Requirements: Python 3.12 (Pillow and numpy for the artwork tools), CMake, Ninja and clang (MinGW
target).

```
py tools/setup.py "path/to/Gran Turismo (USA) (Rev 1).cue"
cmake -G Ninja -B build/bin -DCMAKE_BUILD_TYPE=Release
ninja -C build/bin
build/bin/gtrecomp.exe
```

`tools/setup.py` extracts your disc, checks it is the NTSC-U Rev 1 release, unpacks the game's
compressed executables and runs the recompiler (`recomp/`), which writes the C sources to
`build/gen`. Everything derived from the disc stays in `build/`, which is never committed.

### HD artwork

The artwork in `hd\` is generated, not extracted. Each tool draws new art (nothing is resampled
from the game's pixels):

- `py -3.12 tools/hd_sky.py build/bin/hd`: the race skies (`sky_<course>.png`, a few minutes).
- `py -3.12 tools/hd_hills.py --run build/bin/gtrecomp.exe "<disc .cue>" build/bin/hd`: the
  distant hills, from panels captured as the game decodes them.
- `py -3.12 tools/hd_menu.py --run build/bin/gtrecomp.exe "<disc .cue>" build/bin/hd`: the title
  items and Arcade menu art, after a short windowed run that learns which pictures exist.
- `py -3.12 tools/hd_fe.py build/bin/hd`: the redrawn screens' backdrops.
- `py -3.12 tools/hd_boot.py build/bin/hd`: the opening screens.
- `py -3.12 tools/hd_parts.py build/bin/hd`: the tuning shops' part drawings.
- `py -3 tools/hd_carinfo.py "<disc .cue>" build/bin/hd`: the dealers' car descriptions, read
  from the disc's description pictures with Windows' own OCR (`hd/carinfo.txt`).
- `py tools/course_maps.py`: the course map outlines (`runtime/course_maps.inc`).

### Developer builds and releases

Local builds have test switches (`--headless`, `--press`, `--frames`, `--shots` and the `GT_*`
debug variables) behind `-DGT_DEV_TOOLS=ON`, the default. For example:
`gtrecomp.exe --headless --frames N --dump-every K --press start@5000+4,cross@5500+4`.

The version is `project(gtrecomp VERSION x.y.z)` in `CMakeLists.txt`. `tools/release.ps1` builds
with `-DGT_DEV_TOOLS=OFF`, refuses an exe that still contains the test switches, and packs
`build/dist/gtrecomp-<version>-Windows-x64.zip` (the exe, `hd\`, `recomplauncher.json`,
`portable.txt` and an empty `mods\`). `-Publish` creates the GitHub release (`-Prerelease` for a
RecompLauncher beta).

---

## How it works

- **Five executables.** `SCUS_941.94` (boot), `GTOS` (title, Arcade menus, replays), `GTMENU`
  (Simulation mode menus), `GTMAIN` (racing) and `GTEND` all load at `0x80010000` and are
  self-extracting ("PSLZ", a backwards LZ stream). `tools/pslz.py` unpacks them for the
  recompiler, and at run time each module is recognised by a code signature.
- **Switching executables.** The game copies a small trampoline onto the stack and runs it to load
  the next executable. The runtime spots that trampoline, unpacks the new image natively, and
  restarts on a fresh host stack (`runtime/hooks.cpp`).
- **Controller.** GT talks to the pad port directly (PsyQ libpad over SIO), so the runtime
  emulates the serial port and a DualShock, including analogue and config mode and the motors
  (`runtime/sio_pad.cpp`).
- **Draw distance.** A hook on the section drawer (`0x80025098`) swaps in the whole course for
  the duration of the call (the game's own frustum test still culls), projects past the GTE's
  depth limit, moves the GPU packet arenas to extension RAM, and charges only the original share
  of the CPU time, so race timing is unchanged.
- **HD HUD.** Each race HUD element is hooked: every character it prints is recorded with the
  cell of its glyph sprite, those sprites are unlinked from the ordering table, and the renderer
  draws the text in the same cells with a vector font (`runtime/gt_hud.cpp`).
- **Rendering.** A software rasterizer keeps authoritative native VRAM, and every primitive is
  also drawn by Direct3D 11 into a scaled render target. Widescreen widens the GTE projection
  itself, only while a course is being drawn.
- **Preservation Mode.** Every enhancement is a hook that wraps one of the game's functions. In
  Preservation Mode the generated wrappers call the game's own function straight away
  (`recomp/codegen.py`), and the runtime's own layers (HD art, redrawn screens, settings pages)
  stand aside. Preservation+ does the same, except for the handful of hooks the race picture needs
  (`KEEP_IN_PLUS` in `recomp/recomp.py`).
