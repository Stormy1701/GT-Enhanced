# Tyre wear and fuel: notes for Gran Turismo 2 Enhanced

Custom Race in Gran Turismo Enhanced had tyre wear and fuel use with working pit
stops (player and AI). They were switched off on 2026-12-02 (`kWearAndFuel =
false` in `runtime/custom_race.cpp`); the code is still in the tree so it can be
carried over to Gran Turismo 2 Enhanced, where the game has real pit stops of its
own. Setting `kWearAndFuel` back to `true` brings it back, but the set-up rows
(`O_WEAR` / `O_FUEL`, "Off / Normal / Fast") have to be added to the set-up page
again.

Addresses below are GT1 (USA Rev 1). GT2 will have its own, but the shapes
(per-car struct, wheel grip words, the pit state machine, racing lines) are
likely to look alike, so the list says what to look for.

## Where the code is

| What | File |
| --- | --- |
| Wear / fuel model, player pit service, HUD numbers | `runtime/custom_race.cpp` (`custom_race_tyres`, `pit_service`, `service_ticks`) |
| Opponents' pit calls, pit-lane driving, opening the pit entry | `runtime/gt_pits.cpp` |
| AI on worn tyres (brakes earlier, slower corners) | `runtime/gt_ai.cpp` (`custom_race_grip` callers) |
| Fuel gauge and tyre percent on the HUD | `runtime/gt_hud.cpp` (`fuel_gauge`, the tyre line under the lap times) |

## Tyre wear

- The car's grip lives per wheel at car + 156 / + 160 (stride 68 per wheel). Scale
  both before each physics tick (hook on the car-dynamics call, 30 Hz) and the
  car loses grip without any other change to the physics.
- Wear per tick = distance (m) x (1 + 2.5 x wheel slip + 0.08 x lateral g), slip
  from car + 180 + 68 x wheel, lateral acceleration car + 1928 (both 1/4096).
- `TYRE_LIFE_M` = 60 km (Normal) / 24 km (Fast) to a worn-out set. Grip falls
  linearly to 50 % worn out; below about 50 % the AI crawled or crashed, and
  testing at 45 % gave false "AI never pits" results.
- Restart the model when the race clock goes backwards (restart, replay) so
  replays stay exact: the wear is re-derived from the same inputs.
- AI on worn tyres: corner speed x sqrt(grip), brake-onset margin / grip.

## Fuel

- Burn per tick = distance x (0.25 + 0.75 x throttle) / `FUEL_LIFE_M` (40 km
  Normal, 14 km Fast at full throttle). Throttle = max of car + 16 / + 18 (1/4096).
- Dry tank: zero the throttle words every tick; the car coasts.
- Track each car's fuel per lap (lap counter car + 56) so the AI knows when to
  stop: in when fuel < a lap's use x (laps to go - 0.2) and < 1.5 laps' worth.

## Pit stops

- GT1's pit flag (0x800B6340) is only set for its one-car GT sessions; the pit
  entry is blocked by collision walls and a chevron block. `gt_pits.cpp` opens
  the walls crossed by the pit path (line 3 into line 4) and lowers the block's
  vertices. GT2 races have pits on, so that part should not be needed there.
- Lines: line 3 = the lap that branches into the pit entry; line 4 = the pit
  lane, whose nodes are the boxes (one per grid slot). Line 4 runs past the
  lap's end, so line lookups need to unwrap (the game's own lookup answers for
  another part of the course there).
- Per-car pit state at car + 1696 (setter 0x80054DE8): 1 head to the pit, 2 in
  the lane, 3 stopped, 4 leaving. The game's request 0x80054FAC sets state 1;
  Arcade sends every car to state 1 on the last lap, so drop the game's own
  requests while the pits are open.
- AI stop: the game's pit-lane driving needs its own wear rate word (0x80093E74)
  non-zero during the AI's call, or state 2 aborts to 4. Brake to 60 km/h by the
  lane, 4 m/s^2 to the box, hold for the service time once stopped (< 1 m/s).
- Player stop: "in the lane" = within 12 m of line 4 and 1 m nearer to it than to
  the racing line; hold to 60 km/h, brake to the box, service = 4 s tyres + up to
  6 s fuel, then release.
- Collision walls are one-sided (a pit wall only blocks track -> lane), so two-
  sided virtual walls were added along the pit wall and garage fronts.
- Courses with a road under the pit lane (SSR5) need a level check: only open
  walls / push cars at the lane's height.

## Debug switches (GT1 runtime)

`GT_WEAR_START`, `GT_FUEL_START` (start worn / part-empty), `GT_PITFORCE=<lap>`
(every AI in on that lap), `GT_PITLOG`, `GT_PITTRACE=<car>`, `GT_PITDUMP=file`,
`GT_AUTOPILOT_LINE=3`.
