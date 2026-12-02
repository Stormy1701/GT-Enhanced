"""Remade Arcade course preview videos for Gran Turismo.

The course select's right panel plays a 160x80, 15 fps video from
STREAM.DAT (GTOS 0x80018B3C starts it, its frames land at VRAM 448,128).
Each one is a montage cut from a race replay: the game's own trackside
replay cameras, a chase camera and the in-car view (0.8 m up, no car), with
fades between some shots. This tool remakes them from the recomp's own
rendering, shot for shot with the same cameras:

  1. orig     dump the original preview of every course (headless run with
              GT_PREVIEWDUMP) and split each into shots (cuts, fades);
  2. capture  race the course in the windowed build at 1440p with the
              autopilot in the in-car view, then let the replay play,
              writing every new 3D frame without HUD or mirror (GT_CAPTURE)
              -- the in-car footage and the replay cameras in one pool;
  3. build    for every original shot, find the stretch of captured frames
              that matches it best over its whole length (same camera,
              same place, same movement), cut them together in the
              original's order and timing (15 fps shots played as 30 fps
              frames), redo its fades, and encode
              <hd>/preview_<course>.mp4 (H.264, 1280x640) for the runtime
              (runtime/preview_video.cpp).

Shots the matcher gets wrong can be pinned to a stretch of the capture in
tools/course_preview_pins.json: {"<course>": {"<original shot start
frame>": [first vblank, last vblank], "default": [..]}} (vblanks are the
capture's file names; the capture run is deterministic, so they hold as
long as the race script and build do).

The frames come from your own disc and are not part of the repository.

    py -3.12 tools/course_preview.py all testline         # all three steps
    py -3.12 tools/course_preview.py orig                 # every course
    py -3.12 tools/course_preview.py capture testline
    py -3.12 tools/course_preview.py build testline [--sheet]

Courses (Arcade order): testline (High Speed Ring), mountain (Trial
Mountain), short (Grand Valley East), shortway (Special Stage Route 5
Clubman), autumn (Autumn Ring), test_in2 (Deep Forest), highway (Special
Stage Route 5), circuit (Grand Valley Speedway), outbahn (SSR11), mini
(Autumn Ring Mini), end (Sunset Coast Road), speed (Test Course). The last
two have no original preview: their `build` cuts a montage from the capture
itself (two in-car stretches, then the replay's camera shots).
Needs numpy, Pillow and ffmpeg on PATH.
"""
import argparse
import glob
import json
import os
import shutil
import struct
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
COURSES = ["testline", "mountain", "short", "shortway", "autumn", "test_in2", "highway", "circuit", "outbahn", "mini",
           "end", "speed"]
ORIG_COURSES = COURSES[:10]   # the ones with an original preview (in this menu order)
WORK = os.path.join(ROOT, "build", "preview")
HEADLESS = os.path.join(ROOT, "build", "headless", "gtrecomp.exe")
WINDOWED = os.environ.get("GT_PREVIEW_EXE") or os.path.join(ROOT, "build", "bin2", "gtrecomp.exe")   # a copy lets captures run while bin2 is rebuilt
HD = os.path.join(ROOT, "build", "bin2", "hd")

# title -> Arcade -> Single Race -> difficulty -> maker -> car -> style -> transmission -> course select
MENU = "start@5000,start@5200,cross@5500,cross@5700,cross@5900,cross@6100,cross@6300,cross@6500"
COURSE_SELECT = 6600      # vblank the course select is up (first preview frame ~6520)
DWELL = 3000              # vblanks on each course while dumping originals (longest preview ~39 s)
OUT_W, OUT_H = 1280, 640  # remade frame (2:1 like the panel)
CAP_W, CAP_H = 1280, 960  # captured 4:3 game picture
REC = 8 + 160 * 80 * 2    # GT_PREVIEWDUMP record

# Where the original 160x80 picture sits in the game's 320x240 frame: the full
# width, rows BAND_Y .. BAND_Y + 160 (checked by matching, see `band`).
BAND_Y = 30


def log(*a):
    print(*a, flush=True)


def ini_for(folder, windowed):
    """Settings for a run: 1440p, the original's 4:3 field of view, no launcher
    (the disc is found next to the build as usual)."""
    ini = ["[game]", "arcade_extra_courses=1", "", "[video]", "render_width=2560", "render_height=1440",
           "window_width=1920", "window_height=1440", "fullscreen=0", "widescreen=%d" % (0 if windowed else 1),
           "", "[launcher]", "show=0", ""]
    open(os.path.join(folder, "gtrecomp.ini"), "w", encoding="utf-8").write("\n".join(ini))


def rgb15(a):
    return np.stack([(a & 31), (a >> 5) & 31, (a >> 10) & 31], -1).astype(np.float32) * (255.0 / 31.0)


# ---------------------------------------------------------------- 1. originals

def cmd_orig(args):
    run = os.path.join(WORK, "orig_run")
    os.makedirs(run, exist_ok=True)
    ini_for(run, False)
    press = MENU + "".join(",right@%d" % (COURSE_SELECT + DWELL * (i + 1)) for i in range(len(ORIG_COURSES)))
    frames = COURSE_SELECT + DWELL * (len(ORIG_COURSES) + 1)
    dump = os.path.join(run, "previews.bin")
    if not os.path.exists(dump) or args.force:
        log("dumping the original previews (headless, %d vblanks)..." % frames)
        env = dict(os.environ, GT_PREVIEWDUMP=dump)
        subprocess.run([HEADLESS, "--headless", "--unlock-tracks", "--frames", str(frames), "--press", press],
                       cwd=run, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    d = open(dump, "rb").read()
    by = {}
    for i in range(len(d) // REC):
        vb, cur = struct.unpack_from("<II", d, i * REC)
        if cur >= len(ORIG_COURSES):
            continue
        # the first visit only (the cursor wraps round at the end)
        if vb >= COURSE_SELECT - 200 + DWELL * (cur + 1) + 100:
            continue
        a = np.frombuffer(d, np.uint16, 160 * 80, i * REC + 8).reshape(80, 160)
        by.setdefault(cur, []).append(a)
    for cur, fl in sorted(by.items()):
        name = COURSES[cur]
        frames = [rgb15(a) for a in fl]
        n = loop_length(frames)
        out = os.path.join(WORK, "orig", name)
        if os.path.isdir(out):
            shutil.rmtree(out)
        os.makedirs(out)
        for k in range(n):
            Image.fromarray(frames[k].round().astype(np.uint8)).save(os.path.join(out, "%04d.png" % k))
        shots = split_shots(frames[:n])
        json.dump({"frames": n, "fps": 15, "shots": shots}, open(os.path.join(out, "shots.json"), "w"), indent=1)
        log("%-9s %d frames (%.1f s), %d shots" % (name, n, n / 15.0, len(shots)))


def loop_length(frames):
    """The video loops: frame count up to the first repeat of frames 0 and 1."""
    for k in range(60, len(frames) - 1):
        if np.abs(frames[k] - frames[0]).mean() < 1.0 and np.abs(frames[k + 1] - frames[1]).mean() < 1.5:
            return k
    return len(frames)


def thumb(img, w=64, h=32):
    """Grey thumbnail, zero mean / unit length (normalised correlation by dot product)."""
    a = np.asarray(Image.fromarray(img.round().clip(0, 255).astype(np.uint8)).convert("L").resize((w, h), Image.BILINEAR),
                   np.float32).ravel()
    a = a - a.mean()
    n = np.linalg.norm(a)
    return a / n if n > 1e-3 else a


def _unit(a):
    a = a - a.mean()
    n = np.linalg.norm(a)
    return a / n if n > 1e-3 else a


def feature(img, w=32, h=16):
    """Matching descriptor: layout of brightness, edges and colour (sky / grass / road),
    each part normalised on its own so the remake's brighter sky and cleaner
    textures still line up with the original."""
    a = np.asarray(Image.fromarray(img.round().clip(0, 255).astype(np.uint8)).resize((w, h), Image.BOX), np.float32)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    L = (r + g + b) / 3.0
    gx = np.zeros_like(L); gy = np.zeros_like(L)
    gx[:, 1:-1] = L[:, 2:] - L[:, :-2]
    gy[1:-1, :] = L[2:, :] - L[:-2, :]
    parts = [(_unit(L.ravel()), 1.0), (_unit(np.hypot(gx, gy).ravel()), 0.8),
             (_unit((r - g).ravel()), 0.6), (_unit(((r + g) * 0.5 - b).ravel()), 0.6)]
    v = np.concatenate([p * w_ for p, w_ in parts])
    return v / max(np.linalg.norm(v), 1e-6)


def luma(img):
    return float(img.mean())


def split_shots(frames):
    """Shots: runs of frames on one camera. Black frames (fades) form their own runs."""
    dark = [luma(f) < 4.0 for f in frames]
    th = [thumb(f) for f in frames]
    shots, start = [], 0
    for k in range(1, len(frames) + 1):
        cut = k == len(frames) or dark[k] != dark[k - 1]
        if not cut and not dark[k]:
            cut = float(th[k] @ th[k - 1]) < 0.45 and float(np.abs(frames[k] - frames[k - 1]).mean()) > 10
        if cut:
            shots.append({"start": start, "len": k - start, "black": bool(dark[start])})
            start = k
    # fast motion (a car sweeping past) breaks a shot into slivers: fold
    # runs under 6 frames into the shot before them
    merged = []
    for s in shots:
        if merged and not s["black"] and not merged[-1]["black"] and (s["len"] < 6 or merged[-1]["len"] < 6):
            merged[-1]["len"] += s["len"]
        else:
            merged.append(dict(s))
    return merged


# ---------------------------------------------------------------- 2. capture

def cmd_capture(args):
    name = args.course
    cur = COURSES.index(name)
    run = os.path.join(WORK, "cap_run_" + name)   # one per course: captures can run side by side
    os.makedirs(run, exist_ok=True)
    ini_for(run, True)
    cap = os.path.join(WORK, "cap", name)
    if os.path.isdir(cap):
        shutil.rmtree(cap)
    os.makedirs(cap)
    # course select: right x cur, cross races; R1 once on the grid = in-car view
    t = COURSE_SELECT + 200
    press = MENU + "".join(",right@%d" % (t + 60 * i) for i in range(cur))
    t += 60 * cur + 100
    press += ",cross@%d" % t
    grid = t + 2000
    press += ",r1@%d" % grid
    frames = t + args.frames
    env = dict(os.environ, GT_AUTOPILOT="1", GT_CAPTURE="%s,%d,%d,%d,%d" % (cap, grid - 600, frames, CAP_W, CAP_H))
    log("capturing %s (windowed, %d vblanks; the race and its replay)..." % (name, frames))
    subprocess.run([WINDOWED, "--unthrottled", "--unlock-tracks", "--frames", str(frames), "--press", press],
                   cwd=run, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    log("%d frames in %s" % (len(glob.glob(os.path.join(cap, "*.jpg"))), cap))


# ---------------------------------------------------------------- 3. build

def band(img, y0=BAND_Y):
    """The original preview's part of a 4:3 game frame (rows y0..y0+160 of 240), as 160x80."""
    h = img.shape[0]
    a = int(round(y0 * h / 240.0))
    b = int(round((y0 + 160) * h / 240.0))
    return img[a:b]


def load_captures(cap):
    files = sorted(glob.glob(os.path.join(cap, "*.jpg")))
    if not files:
        sys.exit("no captured frames in %s (run capture first)" % cap)
    thumbs, greys, lum = [], [], []
    for f in files:
        im = np.asarray(Image.open(f).convert("RGB").resize((160, 120), Image.BILINEAR), np.float32)
        b = band(im)
        thumbs.append(feature(b))
        greys.append(thumb(b))
        lum.append(luma(b))
    thumbs = np.stack(thumbs)
    # cuts in the capture: consecutive frames that do not correlate
    seg = np.zeros(len(files), np.int32)
    for i in range(1, len(files)):
        seg[i] = seg[i - 1] + (1 if float(greys[i] @ greys[i - 1]) < 0.5 else 0)
    return files, thumbs, np.array(lum, np.float32), seg


def best_stretch(o_th, cap_th, seg, used, step=2, lo=0, hi=None):
    """Start index in the capture (lo..hi) whose frames s, s+2, s+4 ... match the
    shot's frames best on average, without crossing a cut in the capture."""
    L = len(o_th)
    C = o_th @ cap_th.T                      # L x N correlations
    N = cap_th.shape[0]
    span = step * (L - 1)
    best, best_s = -9.0, lo
    ks = np.arange(L) * step
    for s in range(lo, min(N, hi if hi is not None else N) - span):
        if seg[s] != seg[s + span]:
            continue
        sc = float(C[np.arange(L), s + ks].mean())
        if used is not None and used[s:s + span + 1].any():
            sc -= 0.05                      # prefer footage not shown yet
        if sc > best:
            best, best_s = sc, s
    return best_s, best


def montage_plan(files, seg, shot=105, total=900):
    """A preview for a course without an original: two in-car stretches from the race
    (the capture's longest run on one camera), then the replay's camera shots spread
    over the replay, each from the middle of its run, in order, ~30 s in all."""
    runs, a = [], 0
    for i in range(1, len(seg) + 1):
        if i == len(seg) or seg[i] != seg[a]:
            runs.append((a, i))
            a = i
    race = max(runs, key=lambda r: r[1] - r[0])
    plan = []
    n_in = 2
    for f in (0.3, 0.65):
        L = race[1] - race[0]
        s = race[0] + int(L * f)
        plan.append({"black": False, "cap": s, "n": min(shot + 15, L), "gain": [1.0]})
    replay = [r for r in runs if r[0] >= race[1] and r[1] - r[0] >= 60]
    if len(replay) < 3:
        # no replay camera cuts to speak of (a course whose replay has no trackside
        # cameras: the sunset coast road's replay is one chase camera): shots spread
        # evenly over the whole capture after the start, in-car and chase alike
        N = len(seg)
        k_n = total // shot
        a0, a1 = int(N * 0.08), N - shot - 1
        plan = [{"black": False, "cap": a0 + (a1 - a0) * k // max(1, k_n - 1), "n": shot, "gain": [1.0]} for k in range(k_n)]
        log("montage: no replay cuts; %d shots spread over %d frames" % (len(plan), N))
        return plan
    want = max(1, (total - sum(p["n"] for p in plan)) // shot)
    if len(replay) > want:   # evenly over the replay
        replay = [replay[int(round(k * (len(replay) - 1) / max(1, want - 1)))] for k in range(want)]
    plan[-1]["dip_out"] = True   # a dip to black between the race and the replay
    for r in replay:
        L = min(shot, r[1] - r[0])
        s = r[0] + (r[1] - r[0] - L) // 2
        plan.append({"black": False, "cap": s, "n": L, "gain": [1.0], "dip_in": len(plan) == n_in})
    log("montage: race run %d..%d, %d in-car + %d replay shots" % (race[0], race[1], n_in, len(plan) - n_in))
    return plan


def cmd_build(args):
    name = args.course
    orig = os.path.join(WORK, "orig", name)
    if name not in ORIG_COURSES:
        return build_montage(args, name)
    meta = json.load(open(os.path.join(orig, "shots.json")))
    o_frames = [np.asarray(Image.open(os.path.join(orig, "%04d.png" % k)).convert("RGB"), np.float32)
                for k in range(meta["frames"])]
    files, cap_th, cap_lum, seg = load_captures(os.path.join(WORK, "cap", name))
    log("%s: %d original frames, %d shots; %d captured frames" % (name, len(o_frames), len(meta["shots"]), len(files)))
    used = np.zeros(len(files), bool)
    vbl = np.array([int(os.path.basename(f)[:-4]) for f in files])
    pins = {}
    pf = os.path.join(os.path.dirname(os.path.abspath(__file__)), "course_preview_pins.json")
    if os.path.exists(pf):
        pins = json.load(open(pf)).get(name, {})
    plan = []
    for sh in meta["shots"]:
        a, L = sh["start"], sh["len"]
        if sh["black"]:
            plan.append({"black": True, "n": 2 * L})
            continue
        o_th = np.stack([feature(o_frames[a + k]) for k in range(L)])
        lo, hi = 0, None
        pin = pins.get(str(a)) or pins.get("default")
        if pin:   # search only these captured vblanks
            lo, hi = int(np.searchsorted(vbl, pin[0])), int(np.searchsorted(vbl, pin[1]))
        s, score = best_stretch(o_th, cap_th, seg, used, lo=lo, hi=hi)
        used[s:s + 2 * L] = True
        # fades: the original's brightness against the matched frames', with the
        # shot's typical ratio as 1 (the remake's colours differ)
        o_l = np.array([luma(o_frames[a + k]) for k in range(L)], np.float32)
        c_l = np.array([cap_lum[min(s + 2 * k, len(files) - 1)] for k in range(L)], np.float32)
        ratio = o_l / np.maximum(c_l, 1.0)
        ref = float(np.percentile(ratio, 75))
        gain = np.clip(ratio / max(ref, 1e-3), 0.0, 1.0)
        gain[gain > 0.92] = 1.0
        plan.append({"black": False, "orig": a, "n": 2 * L, "cap": s, "score": score, "gain": gain.tolist()})
        log("  shot @%4d  %3d frames  <- capture %5d (%s)  match %.2f" %
            (a, L, s, os.path.basename(files[s]), score))
    json.dump(plan, open(os.path.join(WORK, "plan_%s.json" % name), "w"), indent=1)
    out_frames = os.path.join(WORK, "out", name)
    if os.path.isdir(out_frames):
        shutil.rmtree(out_frames)
    os.makedirs(out_frames)
    k = 0
    black = Image.new("RGB", (OUT_W, OUT_H))
    for p in plan:
        for i in range(p["n"]):
            if p["black"]:
                im = black
            else:
                f = files[min(p["cap"] + i, len(files) - 1)]
                full = Image.open(f).convert("RGB")
                a = int(round(BAND_Y * full.height / 240.0))
                im = full.crop((0, a, full.width, a + full.width // 2)).resize((OUT_W, OUT_H), Image.LANCZOS)
                g = p["gain"][min(i // 2, len(p["gain"]) - 1)]
                if g < 1.0:
                    im = Image.fromarray((np.asarray(im, np.float32) * g).round().astype(np.uint8))
            im.save(os.path.join(out_frames, "%05d.png" % k))
            k += 1
    if args.sheet:
        contact_sheet(name, o_frames, out_frames, plan)
    os.makedirs(args.hd, exist_ok=True)
    mp4 = os.path.join(args.hd, "preview_%s.mp4" % name)
    tmp = os.path.join(WORK, "preview_%s.mp4" % name)
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-framerate", "30", "-i", os.path.join(out_frames, "%05d.png"),
                    "-c:v", "libx264", "-preset", "slow", "-crf", str(args.crf), "-pix_fmt", "yuv420p",
                    "-profile:v", "high", "-movflags", "+faststart", tmp], check=True)
    try:
        shutil.copyfile(tmp, mp4)
    except OSError:
        sys.exit("%s is in use (the game is showing it?): the new one is %s" % (mp4, tmp))
    log("%s: %d frames (%.1f s) -> %s (%.1f MB)" % (name, k, k / 30.0, mp4, os.path.getsize(mp4) / 1e6))


def build_montage(args, name):
    files, cap_th, cap_lum, seg = load_captures(os.path.join(WORK, "cap", name))
    plan = montage_plan(files, seg)
    json.dump(plan, open(os.path.join(WORK, "plan_%s.json" % name), "w"), indent=1)
    out_frames = os.path.join(WORK, "out", name)
    if os.path.isdir(out_frames):
        shutil.rmtree(out_frames)
    os.makedirs(out_frames)
    k, FADE = 0, 8
    sheet = []
    for j, p in enumerate(plan):
        sheet.append(os.path.join(out_frames, "%05d.png" % (k + p["n"] // 2)))
        for i in range(p["n"]):
            full = Image.open(files[min(p["cap"] + i, len(files) - 1)]).convert("RGB")
            a = int(round(BAND_Y * full.height / 240.0))
            im = full.crop((0, a, full.width, a + full.width // 2)).resize((OUT_W, OUT_H), Image.LANCZOS)
            # fades: in at the start, out at the end (the loop), and a dip between race and replay
            g = 1.0
            if j == 0 or p.get("dip_in"):
                g = min(g, (i + 1) / FADE)
            if j == len(plan) - 1 or p.get("dip_out"):
                g = min(g, (p["n"] - i) / FADE)
            if g < 1.0:
                im = Image.fromarray((np.asarray(im, np.float32) * max(g, 0.0)).round().astype(np.uint8))
            im.save(os.path.join(out_frames, "%05d.png" % k))
            k += 1
    if args.sheet:
        w, h = 400, 200
        m = Image.new("RGB", (w * 4, (h + 4) * ((len(sheet) + 3) // 4)))
        for i, f in enumerate(sheet):
            m.paste(Image.open(f).resize((w, h), Image.BILINEAR), ((i % 4) * w, (i // 4) * (h + 4)))
        m.save(os.path.join(WORK, "sheet_%s.png" % name))
        log("contact sheet: %s" % os.path.join(WORK, "sheet_%s.png" % name))
    encode(args, name, out_frames, k)


def encode(args, name, out_frames, k):
    os.makedirs(args.hd, exist_ok=True)
    mp4 = os.path.join(args.hd, "preview_%s.mp4" % name)
    tmp = os.path.join(WORK, "preview_%s.mp4" % name)
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-framerate", "30", "-i", os.path.join(out_frames, "%05d.png"),
                    "-c:v", "libx264", "-preset", "slow", "-crf", str(args.crf), "-pix_fmt", "yuv420p",
                    "-profile:v", "high", "-movflags", "+faststart", tmp], check=True)
    try:
        shutil.copyfile(tmp, mp4)
    except OSError:
        sys.exit("%s is in use (the game is showing it?): the new one is %s" % (mp4, tmp))
    log("%s: %d frames (%.1f s) -> %s (%.1f MB)" % (name, k, k / 30.0, mp4, os.path.getsize(mp4) / 1e6))


def contact_sheet(name, o_frames, out_frames, plan):
    """Each shot's middle frame: original (left), remake (right)."""
    rows, t = [], 0
    for p in plan:
        if not p["black"]:
            rows.append((p["orig"] + p["n"] // 4, t + p["n"] // 2))
        t += p["n"]
    w, h = 400, 200
    m = Image.new("RGB", (2 * w + 8, (h + 8) * len(rows)))
    d = ImageDraw.Draw(m)
    for r, (k, j) in enumerate(rows):
        y = r * (h + 8)
        m.paste(Image.fromarray(o_frames[k].round().astype(np.uint8)).resize((w, h), Image.BILINEAR), (0, y))
        m.paste(Image.open(os.path.join(out_frames, "%05d.png" % j)).resize((w, h), Image.BILINEAR), (w + 8, y))
        d.text((4, y + 4), "%.1fs" % (k / 15.0), fill=(255, 255, 0))
    p = os.path.join(WORK, "sheet_%s.png" % name)
    m.save(p)
    log("contact sheet: %s" % p)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("step", choices=["orig", "capture", "build", "all"])
    ap.add_argument("course", nargs="?", default="testline", choices=COURSES)
    ap.add_argument("--frames", type=int, default=22000,
                    help="vblanks to run after picking the course (race + replay; default 22000)")
    ap.add_argument("--hd", default=HD, help="asset folder to write preview_<course>.mp4 into")
    ap.add_argument("--crf", type=int, default=18)
    ap.add_argument("--sheet", action="store_true", help="write an original / remake contact sheet")
    ap.add_argument("--force", action="store_true", help="dump the originals again")
    args = ap.parse_args()
    if args.step in ("orig", "all"):
        cmd_orig(args)
    if args.step in ("capture", "all"):
        cmd_capture(args)
    if args.step in ("build", "all"):
        cmd_build(args)


if __name__ == "__main__":
    main()
