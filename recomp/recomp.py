#!/usr/bin/env python3
"""Gran Turismo (NTSC-U, SCUS-94194, Rev 1) static recompiler driver.

Usage: recomp.py <extract_root> <out_dir>

<extract_root>/unpacked/ must hold the decompressed executables written by
tools/setup.py (tools/pslz.py). All five executables load at 0x80010000 and
replace each other in RAM, so each module is recognised at run time by a
signature: bytes of its own code where every module differs.
"""
import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(__file__))
from analyze import Module, analyze           # noqa: E402
from codegen import generate                  # noqa: E402

EXES = [
    # (module name, file)
    ("boot", "SCUS_941.94"),   # boot: loads GTOS.EXE
    ("gtos", "GTOS.EXE"),      # title, attract, replays, mode dispatch
    ("gtmenu", "GTMENU.EXE"),  # front-end menus (arcade + GT mode)
    ("gtmain", "GTMAIN.EXE"),  # racing
    ("gtend", "GTEND.EXE"),    # ending / credits
]

# Enhancement hooks per module: runtime/hooks.cpp wraps these functions.
HOOKS = {
    "boot": {},
    "gtos": {
        0x80023C0C: "hook_course_unlocked",  # (course) -> 1 if the Arcade course is selectable (0-3 always)
        # Extra Arcade courses: SSR11 and Autumn Ring Mini (runtime/arcade_courses.cpp)
        0x8001B344: "hook_course_menu_setup",  # () course select setup: lock flags of courses 4-7
        0x80012EEC: "hook_course_pick",        # () picked course -> its COURSE.DAT index
        0x80019758: "hook_course_picture",     # (n) course preview picture n into VRAM (36 + course, Hi-Fi 44 + i)
        0x8002BB54: "hook_archive_item",       # (archive, n, dst) unpack an archive item (course pictures are TIMs)
        0x80018B3C: "hook_course_preview",     # (course id) course preview
        0x8001E500: "hook_menu_sprite",        # (sprite, ot, x, y) 16-byte menu sprite (course maps among them)
        0x8001AE8C: "hook_course_records",     # (ot, x, y, ?, course, ...) total record / fastest lap panel
        # Custom Race (runtime/custom_race.cpp)
        0x80022A18: "hook_menu_draw",          # (menu) draw a menu list (Arcade menu gets "Custom Race")
        0x80022AF0: "hook_menu_input",         # (menu, pad) -> item picked, -1 none, -2 back
        0x8001813C: "hook_showroom_draw",      # (?, ?, ?, ?, [sp+16] colour, +20 angle, +24 570, +28 flags: 1 reflection, 2 shadow)
        0x80018274: "hook_showroom_car",       # (maker, car, slot) car screen: unpack + show the car's model / texture
        0x8002FDA4: "hook_front_text",         # (font, x, y, ?, string) print a menu string (HD front-end text, gt_hud.cpp)
        # Redrawn front end (runtime/front_end.cpp)
        0x8001F178: "hook_fe_small_text",      # (ot, x, y, string, ?) small-font string (course records panel)
        0x8001E338: "hook_fe_time_text",       # (ot, x, y, string) a record time
        0x800114DC: "hook_title_input",        # () title screen input, per frame (front_end.cpp plays Quit Game's cursor sound here)
        0x8001CCA0: "hook_options_input",      # () Options screen input, per frame (options_pages.cpp plays its sounds here)
    },
    "gtmenu": {
        0x80028B18: "hook_gt_map_input",       # (pad, ?) GT mode town map: per-frame input (front_end.cpp HD town map)
        0x80011CF8: "hook_gt_list_pick",       # (row) a list row picked: garage -> 0x80016EB8 (index, screen) (gt_garage.cpp sorted garage)
        0x8001B93C: "hook_gt_page",            # (page) a screen's page set-up: buttons, pointer to the middle (gt_screens.cpp)
        0x8001EB08: "hook_units_car_spec",     # () car specification page text (gt_units.cpp: the car data's own metric units)
        # Autosave (runtime/autosave.cpp): the save block's garage counters, RAM form <-> card form in place
        0x80010154: "hook_garage_in",          # () garage counters -1: the block as the menus use it
        0x800101AC: "hook_garage_out",         # () garage counters +1: the block as the card / GTMAIN hold it
        0x800127A0: "hook_save_unpack",        # (file data) a loaded save into the block (counters -1)
        0x8001274C: "hook_garage_dec",         # (block) counters -1 in a block (the save block itself on entry from GTOS)
    },
    "gtmain": {
        0x80070034: "hook_xa_play",         # (music table entry, volume) stream a song (runtime/jukebox.cpp: the Jukebox)
        0x80025098: "hook_draw_sections",   # (view, ?, mirror) cull + draw the track sections visible from the current one
        0x800288BC: "hook_loading_text",    # () the loading task's draw: "Loading..." centred (front_end.cpp HD loading screen)
        0x8007029C: "hook_prim_buffer",     # (i) select GPU packet arena i for the frame
        0x8002F6B4: "hook_course_objects",  # (view, section flags) course objects (gantries, boards) for the drawn sections' flag bits
        0x80070810: "hook_model_lod",       # (lod table, view offset, scale) -> model index by distance, -1 = culled
        0x800219AC: "hook_car_draw",        # (car, ...) draw one car (body via 0x8006CB7C, then the wheels)
        0x8006D2A4: "hook_wheel_lod",       # (view, ?, wheel detail 0-4) draw one wheel
        0x80026E78: "hook_object_xform",    # (view, object) load the GTE transform for one scenery object
        0x800267B4: "hook_lamp_flares",     # (view, objects, count) a section's street-lamp flares (gt_lamps.cpp)
        0x8002EB6C: "hook_object_flares",   # (view, objects, count) course objects' light flares, same packets (gt_lamps.cpp)
        0x8001A0E0: "hook_sky_fill",        # (view) sky fills; the rear-view mirror calls only this (gt_sky.cpp)
        0x8001C108: "hook_sky",             # (view, ot, model) race sky: dome + mountain ring (gt_sky.cpp)
        0x800275C0: "hook_arcade_course_file",  # (course) -> COURSE.DAT index of "arcade_" + name
        0x8006EA9C: "hook_course_long_name",  # (course file) -> the course's long name (start title, results)
        0x8002753C: "hook_arcade_slot",     # (course file) -> slot in the 8-course Arcade list, -1 if absent
        0x80069F1C: "hook_load_from_spu",   # (buffer) save data block in from SPU RAM
        0x8006A118: "hook_save_to_spu",     # (buffer) save data block out to SPU RAM (race end)
        # Opponent driving (runtime/gt_ai.cpp)
        0x80055D18: "hook_ai_drive",        # (car) AI driver: steer / gas / brake for one opponent, each sim tick
        0x80055BD4: "hook_ai_target",       # (car, lookahead, &dx, &dz) steering target on the car's line
        0x80054A60: "hook_ai_brake_point",  # (car) next line node + when to start braking for it
        0x80053CA0: "hook_ai_corner_speed", # (car) target speed for the next line node (car +1920)
        # HD race HUD (runtime/gt_hud.cpp): the HUD elements, and the text system they print with
        0x8002C2E0: "hook_draw_tach",       # (ot, x, y, car) tachometer: dial, needle, gear, speed
        0x80023524: "hook_units_max_speed", # () "Max nnn mph" read-out (runtime/gt_units.cpp: km/h when metric)
        0x8002D8C0: "hook_hud_total",       # (ot, x, y) total time
        0x8002D9F8: "hook_hud_laptime",     # (ot, x, y) lap time and earlier laps
        0x8002DBAC: "hook_hud_record",      # (ot, x, y) total record
        0x8002DCC0: "hook_hud_fastest",     # (ot, x, y) fastest lap
        0x8002FC9C: "hook_hud_lap",         # (ot, x, y, car) lap counter
        0x8002FB70: "hook_hud_position",    # (ot, x, y, ...) race position box
        0x800306B0: "hook_hud_title",       # (ot, y, message, second line) race start messages: course name
        0x800305E4: "hook_hud_count",       # (ot, y) start countdown digit / START
        0x800301BC: "hook_hud_map",         # (ot, x, y) course map sprite + car dots
        0x8002C95C: "hook_hud_tyres",       # (ot, x, y, car) endurance races: car outline + four tyre boxes from wheel +215
        0x8002FD94: "hook_hud_lap_popup",   # (?, str) lap time shown mid-screen as a lap ends
        0x80030470: "hook_hud_replay_title",  # () replay: course name + "Replay" (font 3) into the HUD entry
        0x800214C8: "hook_hud_results",     # (ot, y, count) results order: position, car, gap (font 2)
        0x80030898: "hook_hud_result_bars", # (ot, ?, y) results title + its black bars (0x8006F4D0 boxes)
        0x80030AAC: "hook_hud_result_bars", # (ot) results bottom bar
        0x80030A04: "hook_hud_result_choice",  # (ot, left, right) results' Replay / NEXT bar (cursor s16 0x80091324)
        0x800300E4: "hook_hud_big_word",    # (ot, y, tint, message) large centred word: Results / Finish
        0x8002FA68: "hook_hud_message",     # (ot, y, car) centred race message (WRONG WAY ...) from car +2004
        0x8002FDE8: "hook_hud_split",       # (str) split time against the best lap ("+0.123" / "-0.123")
        0x8002CE14: "hook_pause_list",      # (item list or 0) pause menu items for the race type (gt_restart.cpp)
        0x8002CE30: "hook_pause_layout",    # () pause menu box from the item names
        0x8002CF4C: "hook_pause_input",     # () pause / pause menu input, every race frame
        0x8003A168: "hook_pit_settings",    # (car) pit car-settings screen ("Pit in"); 0 = set the race up again
        0x8002E3E4: "hook_pit_resetup",     # () race set-up step (last before the pit path's race-type test)
        0x800205D0: "hook_race_teardown",   # () race teardown before the full set-up again
        0x8002B8A0: "hook_race_scene",      # (player) 3D scene from the view at *(0x800B6668); 1 / 2 = split-screen halves (gt_photo.cpp)
        0x8001D8A0: "hook_race_camera",     # (view) race camera from the car + per-mode offset (0x8008F268)
        0x8002D198: "hook_pause_menu",      # () in-race pause menu: box + centred items (Continue / Exit ...)
        0x8001F5C8: "hook_pick_opponents",  # (pools, count, player car - 1, ?) opponents: codes into 0x800B6680 (custom_race.cpp)
        0x8001E8DC: "hook_opponent_records",  # (db, set) build the opponents' car records (custom_race.cpp)
        0x8006BAB4: "hook_record_build",    # (record, parts list, db) a car record from its parts (custom_race.cpp: player = list 0x800BB7C0)
        0x8005DC38: "hook_car_dynamics",    # (car list, count) one physics tick for every car: brakes -> wheels -> tyres -> body
        0x80020BDC: "hook_car_controls",    # (controls out, pad object, source 0-2, ?) pad object -> car gas / brake / steer
        0x8006C770: "hook_font_size",       # (size 0-3) select the text font
        0x8006C644: "hook_text_cursor",     # (x, y) place the text cursor
        0x8006C55C: "hook_text_putc",       # (ch) print one character at the cursor
        0x800723F8: "hook_text_string",     # (font, ot, x, y, str) print a proportional string
        # GT mode's post-test screen (runtime/gt_screens.cpp)
        0x8003B9F8: "hook_gen_menu",        # (ot, menu, x, y) the general list menu: items, cursor
        0x8003A874: "hook_big_text",        # (ot, x, y, str, ?) GTMAIN's menu-screen string (headings, names)
        0x8003F66C: "hook_card_dialog",     # (ot, x, y, ?, alpha) the memory card dialog (Save Replay), state 0x801F24B0
        0x80046B84: "hook_card_choices",    # (ot, choices, x, y, alpha, ...) its two-choice bar
        0x80049624: "hook_card_files",      # (ot, x, y, ?, alpha, ...) the memory card's file list
        0x80048B5C: "hook_card_file_row",   # (ot, x, y, alpha, item, selected, ...) one row of it
        0x8003C958: "hook_card_keyboard",   # (ot, keyboard, x, y, alpha) the name entry
        0x800395B4: "hook_records",         # (ot, x, y, alpha, session, list, records) the post-test records screen
        0x80038FF8: "hook_post_test",       # (ot, x, y, ?, alpha) licence post-test screen
        0x80034F24: "hook_race_prize_run",  # (kind, place, prize, total, sp16 flags) runs the prize money screen
        0x800347D4: "hook_race_prize",     # (ot, x, y, ?, alpha) prize money after a GT mode race
        0x80034C98: "hook_champion",        # (ot, x, y, ?, alpha) "You Are The Series Champion!" (3D trophy)
        0x8003CD18: "hook_new_car",         # (ot, x, y, ?, alpha) "You Have a New Car!" after it (state *0x800B533C)
        0x8001EE20: "hook_prize_car_add",   # (code) put a car into the garage by code -> 0 if full (the prize car)
        0x8003844C: "hook_prize",          # (ot, x, y, ?, alpha) "GOLD PRIZE!" after a licence test passed
        0x8003B91C: "hook_list_input",      # (menu, pad) GTMAIN list menu input -> -1 none, -2 back, else the item
        0x80029F08: "hook_lic_award",       # () licence award check: time vs bronze / silver / gold
        0x800298F0: "hook_brief_input",     # () licence briefing input: 0 none, 1 start the test, 2 (unused) back
        # GT mode's car settings before a race (runtime/gt_prerace.cpp)
        0x8004BD78: "hook_parts_table",     # (ot, table, x, y, ?, ?, alpha, row mode) Parts Settings / Change Parts table
        0x8004D998: "hook_parts_slider",    # (ot, item, x, y, alpha, selected) one setting's slider (SUSPENSION:DAMPER ...)
    },
    "gtend": {},
}

# Hooks that still run in Original Game mode (every other hook then calls the
# game's own function). None: even the Options screen is the game's own; the
# way back to the enhanced game is the runtime's own panel (Esc / F1, or the
# pad's Select held; ingame_menu.cpp).
KEEP_IN_ORIGINAL = set()

# Hooks that also run in Preservation+ (g_original_game == 2): the game's own
# menus, handling, AI and licence times, with only the race picture enhanced.
# Each of these does nothing more than its g_cfg flag allows (config_original_game
# in input.cpp turns the rest off):
#  - widescreen: the gameplay-only 16:9 gate (prim_buffer) and the game's own HUD
#    elements, tagged as screen-space and moved to the 16:9 edges (gt_hud.cpp
#    element(); hud_style is forced to 0, so nothing is redrawn)
#  - extended draw distance: the whole track (draw_sections, prim_buffer's big
#    packet arenas, course_objects + model_lod for the far gantries and boards)
#  - geometry correction: the exact scenery transform for PGXP (object_xform)
#  - the game options on the Preservation+ panel (ingame_menu.cpp), each off
#    unless the player turns it on there: the cockpit in-car view (race_camera,
#    interior_view), stable braking (car_dynamics, stable_braking) and the
#    smarter opponents (the ai_* hooks, smart_ai); car_controls only reads the
#    player car's telemetry there (the cockpit's wheel and dials)
KEEP_IN_PLUS = {
    "hook_race_camera", "hook_car_dynamics", "hook_car_controls",
    "hook_ai_drive", "hook_ai_target", "hook_ai_brake_point", "hook_ai_corner_speed",
    "hook_draw_sections", "hook_prim_buffer", "hook_course_objects", "hook_model_lod", "hook_object_xform",
    "hook_draw_tach", "hook_hud_total", "hook_hud_laptime", "hook_hud_record", "hook_hud_fastest",
    "hook_hud_lap", "hook_hud_position", "hook_hud_title", "hook_hud_count", "hook_hud_map", "hook_hud_tyres",
    "hook_hud_lap_popup", "hook_hud_replay_title", "hook_hud_results", "hook_hud_result_bars",
    "hook_hud_result_choice", "hook_hud_big_word", "hook_hud_message", "hook_hud_split", "hook_pause_menu",
    "hook_race_scene",   # tells the HUD hooks which half of the 2 Player Battle's screen is drawn
}
assert KEEP_IN_PLUS <= {h for hs in HOOKS.values() for h in hs.values()}, KEEP_IN_PLUS - {h for hs in HOOKS.values() for h in hs.values()}


def load_psx_exe(path):
    d = open(path, "rb").read()
    assert d[:8] == b"PS-X EXE", path
    pc, gp, taddr, tsize = struct.unpack_from("<4I", d, 0x10)
    return d[0x800:0x800 + tsize], taddr, pc, gp


def setjmp_continuations(m, stub_addrs):
    """Return addresses after every jal to a setjmp stub."""
    out = set()
    for idx, w in enumerate(m.words):
        if w >> 26 == 3:
            t = 0x80000000 | ((w & 0x3FFFFFF) << 2)
            if t in stub_addrs:
                out.add(m.base + 4 * idx + 8)
    return out


def bios_stubs(m):
    """Find `addiu t2,zero,0xA0/B0/C0; jr t2; addiu t1,zero,N` stubs."""
    stubs = {}
    w = m.words
    for k in range(len(w) - 2):
        a, b, c = w[k], w[k + 1], w[k + 2]
        if (a & 0xFFFFFF00) == 0x240A0000 and (a & 0xFF) in (0xA0, 0xB0, 0xC0) and \
                b == 0x01400008 and (c & 0xFFFF0000) == 0x24090000:
            stubs[m.base + 4 * k] = ((a & 0xFF), c & 0xFFFF)
    return stubs


def build_modules(root):
    mods = []
    for name, fn in EXES:
        img, base, pc, gp = load_psx_exe(os.path.join(root, "unpacked", fn))
        m = Module(name, img, base, pc)
        m.gp = gp
        m.file = fn
        m.bios_stubs = bios_stubs(m)
        m.hooks = HOOKS[name]
        m.keep_hooks = KEEP_IN_ORIGINAL
        m.plus_hooks = KEEP_IN_PLUS
        mods.append(m)
    setjmp = {}
    for m in mods:
        s = {a for a, (t, n) in m.bios_stubs.items() if t == 0xA0 and n == 0x13}
        m.extra |= setjmp_continuations(m, s)
        m.strong |= m.extra
    return mods


def choose_signatures(mods, length=16):
    """Pick, per module, 16 bytes inside one of its own traced functions that
    differ from every other module at the same address."""
    for m in mods:
        code = sorted(a for f in m.funcs.values() for a in f.addrs)
        cs = set(code)
        best = None
        for a in code:
            if a < m.base + 0x1000 or any((a + k) not in cs for k in range(0, length, 4)):
                continue
            off = a - m.base
            mine = m.image[off:off + length]
            if len(mine) < length or mine.count(0) > length // 2:
                continue
            ok = True
            for o in mods:
                if o is m:
                    continue
                theirs = o.image[off:off + length] if off + length <= len(o.image) else b""
                if theirs == mine:
                    ok = False
                    break
                # require every word to differ so partial overwrites never match
                for k in range(0, length, 4):
                    if theirs[k:k + 4] == mine[k:k + 4]:
                        ok = False
                        break
                if not ok:
                    break
            if ok:
                best = off
                break
        assert best is not None, f"no signature for {m.name}"
        m.sig_off = best
        m.signature_len = length


def report(mods):
    out = {}
    for m in mods:
        n_ins = sum(len(f.addrs) for f in m.funcs.values())
        unres = sorted({a for f in m.funcs.values() for a in f.unresolved_jr})
        inval = sorted({a for f in m.funcs.values() for a in f.invalid})
        tables = sum(len(f.tables) for f in m.funcs.values())
        out[m.name] = {
            "file": m.file, "entry": f"{m.entry:08x}", "gp": f"{m.gp:08x}",
            "functions": len(m.funcs), "instructions": n_ins,
            "image_bytes": len(m.image), "jump_tables": tables,
            "signature": f"{m.base + m.sig_off:08x}",
            "unresolved_jr": [f"{a:08x}" for a in unres],
            "invalid_paths": [f"{a:08x}" for a in inval][:200],
            "bios": sorted({f"{t:X}:{n:02X}" for t, n in m.bios_stubs.values()}),
        }
        print(f"{m.name:7s} funcs={len(m.funcs):5d} insns={n_ins:6d} "
              f"tables={tables:3d} unresolved_jr={len(unres):3d} invalid={len(inval):3d} "
              f"sig={m.base + m.sig_off:08x}")
    return out


def main():
    root, outdir = sys.argv[1], sys.argv[2]
    mods = build_modules(root)
    # Each executable owns the whole address space while it runs: analyse
    # them separately so one module's code pointers never seed another.
    for m in mods:
        extra = os.path.join(os.path.dirname(__file__), "entries", f"{m.name}.txt")
        if os.path.exists(extra):
            for line in open(extra):
                line = line.split("#")[0].strip()
                if line:
                    m.strong.add(int(line, 16))
        analyze([m])
    choose_signatures(mods)
    rep = report(mods)
    os.makedirs(outdir, exist_ok=True)
    files = generate(mods, outdir)
    with open(os.path.join(outdir, "recomp_report.json"), "w") as fp:
        json.dump({"modules": rep}, fp, indent=1)
    print(f"wrote {len(files)} C files to {outdir}")


if __name__ == "__main__":
    main()
