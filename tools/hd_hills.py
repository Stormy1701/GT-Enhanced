"""HD distant hills for Gran Turismo: every panel of each course's ring of
distant mountains, remade at 8x (hd/hill_<course>_<key>.png), drawn by the
runtime in place of the 64x32, 16-colour originals.

The ring is part of the race sky model (runtime/gt_sky.cpp): 4-bit textured
quads around the horizon, one CLUT per panel. GT_HILLLOG=1 makes the runtime
write each distinct panel of the course being raced as it decodes it from
VRAM (hill_<course>_<key>.ppm / .pgm, colours / alpha), where the key is the
texture page, CLUT and uv box the renderer matches on
(render_d3d11.cpp hill_prim). The panels come from your own disc, so this
tool works from those captures; --run makes them by racing every course
headless.

What it does to each panel:
  - colour: the 15-bit palette steps are smoothed (edge-preserving), the
    transparent texels are filled from their neighbours so nothing bleeds in
    at the silhouette, then a Lanczos upscale and a mild unsharp mask;
  - silhouette: the alpha is upscaled smoothly and cut again with a fine
    fractal displacement, so ridges become jagged rock and tree lines instead
    of 8x8 steps, antialiased;
  - detail: fractal noise stretched downhill (gullies, scree, snow streaks)
    on bright, high-contrast areas, finer speckle (forest) on dark ones, at an
    amplitude that follows the original's own local contrast.
The added noise repeats exactly across the panel width, so a panel's right
edge matches whichever panel sits next to it in the ring.

City skylines (night lights) and the narrow cloud / tree strips are left to
the game: only 64x32 panels are remade.

    py -3.12 tools/hd_hills.py <captures folder> <out folder> [--scale 8]
    py -3.12 tools/hd_hills.py --run build/headless/gtrecomp.exe <disc.cue> <out folder>
"""
import argparse
import glob
import os
import subprocess
import sys
import zlib

import numpy as np
from PIL import Image

F = np.float32
COURSES = ["arcade_testline", "arcade_mountain", "arcade_test_in2", "arcade_circuit", "arcade_short",
           "arcade_autumn", "arcade_mini", "arcade_outbahn", "end"]
RACE_SCRIPT = ("start@5000,start@5200,cross@5500,cross@5700,cross@5900,cross@6100,cross@6300,"
               "cross@7200,cross@7560")


# ---------------------------------------------------------------- noise

def tile_noise(w, h, cells_x, cells_y, rng):
    """Value noise, smooth, periodic in x with period w."""
    g = rng.random((cells_y + 2, cells_x)).astype(F)
    xs = np.arange(w, dtype=F) * cells_x / w
    ys = np.arange(h, dtype=F) * cells_y / h
    x0 = np.floor(xs).astype(int)
    y0 = np.floor(ys).astype(int)
    fx = xs - x0
    fy = ys - y0
    fx = fx * fx * (3 - 2 * fx)
    fy = fy * fy * (3 - 2 * fy)
    x1 = (x0 + 1) % cells_x
    x0 = x0 % cells_x
    a = g[y0][:, x0]
    b = g[y0][:, x1]
    c = g[y0 + 1][:, x0]
    d = g[y0 + 1][:, x1]
    top = a + (b - a) * fx[None, :]
    bot = c + (d - c) * fx[None, :]
    return top + (bot - top) * fy[:, None]


def fbm(w, h, base_x, base_y, octaves, rng, gain=0.5):
    out = np.zeros((h, w), F)
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        out += amp * (tile_noise(w, h, base_x << o, base_y << o, rng) - 0.5)
        tot += amp
        amp *= gain
    return out / tot


# ---------------------------------------------------------------- panel

def fill_transparent(rgb, a):
    """Spread opaque colours into transparent texels (no bleed when filtered)."""
    rgb = rgb.copy()
    known = a > 0
    if not known.any():
        return rgb
    for _ in range(64):
        if known.all():
            break
        acc = np.zeros_like(rgb)
        cnt = np.zeros(a.shape, F)
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1), (-1, -1), (1, 1), (-1, 1), (1, -1)):
            k = np.roll(np.roll(known, dy, 0), dx, 1)
            c = np.roll(np.roll(rgb, dy, 0), dx, 1)
            acc += c * k[..., None]
            cnt += k
        new = (~known) & (cnt > 0)
        rgb[new] = acc[new] / cnt[new][:, None]
        known = known | new
    return rgb


def smooth_bands(rgb, a):
    """Edge-preserving blur of the 15-bit palette steps (3x3 bilateral)."""
    out = np.zeros_like(rgb)
    wsum = np.zeros(a.shape, F)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            c = np.roll(np.roll(rgb, dy, 0), dx, 1)
            diff = np.abs(c - rgb).sum(-1)
            w = np.exp(-(diff / 0.09) ** 2) * (1.0 if dx == 0 and dy == 0 else 0.6)
            out += c * w[..., None]
            wsum += w
    return out / wsum[..., None]


def blur(img, sigma):
    """Separable Gaussian blur of a float image (edges clamped)."""
    if sigma <= 0:
        return img
    r = max(1, int(sigma * 3))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2).astype(F)
    k /= k.sum()
    out = img
    for axis in (0, 1):
        pad = [(0, 0)] * img.ndim
        pad[axis] = (r, r)
        q = np.pad(out, pad, mode="edge")
        acc = np.zeros_like(out)
        for i, kv in enumerate(k):
            sl = [slice(None)] * img.ndim
            sl[axis] = slice(i, i + out.shape[axis])
            acc += kv * q[tuple(sl)]
        out = acc
    return out


def up(img, w, h):
    return Image.fromarray(img).resize((w, h), Image.LANCZOS)


def noise1d(w, cells, octaves, rng, gain=0.55):
    """Periodic 1D fractal noise over w samples, about -0.5..0.5."""
    return fbm(w, 1, cells, 1, octaves, rng, gain)[0]


def ridge_profile(a):
    """Top of the opaque area per column when the panel is "sky above,
    ground below" (each column transparent then opaque); else None."""
    h, w = a.shape
    top = np.full(w, float(h), F)
    for x in range(w):
        col = a[:, x] > 0
        if not col.any():
            continue
        y = int(np.argmax(col))
        if not col[y:].all():
            return None
        top[x] = y
    return top


def remake(rgb8, a8, scale, seed):
    h0, w0 = a8.shape
    W, H = w0 * scale, h0 * scale
    rng = np.random.default_rng(seed)
    rgb = rgb8.astype(F) / 255.0
    a = (a8 > 0).astype(F)
    rgb = fill_transparent(rgb, a)
    for _ in range(2):
        rgb = smooth_bands(rgb, a)
    # colour: bicubic of the smoothed panel, then a light blur of the texel grid
    chans = [np.asarray(Image.fromarray(rgb[..., k].astype(np.float32)).resize((W, H), Image.BICUBIC), F) for k in range(3)]
    col = blur(np.clip(np.stack(chans, -1), 0, 1), scale * 0.45)
    # where the original has structure (local contrast), detail goes
    lum0 = rgb @ np.array([0.3, 0.59, 0.11], F)
    var = np.abs(lum0 - blur(lum0, 1.0))
    contrast = np.asarray(Image.fromarray(var.astype(np.float32)).resize((W, H), Image.BICUBIC), F)
    contrast = np.clip(0.35 + contrast * 8.0, 0.35, 1.0)
    lum = col @ np.array([0.3, 0.59, 0.11], F)
    # detail: ridged noise stretched downhill (gullies, scree, snow streaks) on
    # light areas; fine broken speckle (trees, scrub) on dark ones
    g1 = fbm(W, H, 20, 3, 5, rng, 0.55)
    gully = (1.0 - np.abs(g1) * 4.0)          # sharp ridges where the noise crosses zero
    gully = np.clip(gully, -1, 1) * 0.5 + 0.5 * fbm(W, H, 40, 10, 4, rng, 0.55) * 2
    speck = fbm(W, H, 96, 48, 3, rng, 0.65) * 2
    bright = np.clip((lum - 0.22) / 0.45, 0, 1)
    fine = fbm(W, H, 128, 40, 2, rng, 0.6) * 2
    detail = (gully * bright * 0.26 + speck * (1 - bright) * 0.26 + fine * 0.07) * contrast
    # snow and rock are lit from above: slope shading from the low-res relief
    gy = np.gradient(blur(lum, scale * 0.8), axis=1)
    detail += np.clip(gy * scale * 3.0, -0.12, 0.12) * bright
    col = np.clip(col * (1.0 + detail[..., None]), 0, 1)
    col = np.clip(col + 0.6 * (col - blur(col, scale * 0.5)), 0, 1)   # crisper detail
    # silhouette
    prof = ridge_profile(a8)
    if a.all():
        alpha = np.ones((H, W), F)
    elif prof is not None:
        xs = (np.arange(W, dtype=F) + 0.5) / scale - 0.5
        # monotone-ish smooth curve through the column tops (texel edges, in output pixels)
        top = np.interp(xs, np.arange(w0, dtype=F), prof) * scale
        top = blur(top[None, :], scale * 0.9)[0]
        rough = noise1d(W, 24, 6, rng) * scale * 1.6 + noise1d(W, 96, 3, rng) * scale * 0.5
        top = top + rough
        yy = np.arange(H, dtype=F)[:, None] + 0.5
        alpha = np.clip(yy - top[None, :] + 0.5, 0, 1)
        empty = prof >= h0   # columns with nothing in them stay empty
        if empty.any():
            m = np.repeat(empty, scale)[None, :]
            alpha = np.where(m, 0, alpha)
    else:
        field = np.asarray(Image.fromarray(a).resize((W, H), Image.BICUBIC), F)
        field = blur(field, scale * 0.5)
        disp = fbm(W, H, 24, 8, 5, rng, 0.6)
        edge = np.clip(1.0 - np.abs(field - 0.5) * 2.0, 0, 1)
        alpha = np.clip((field + disp * edge * 0.6 - 0.5) * scale + 0.5, 0, 1)
    out = np.dstack([col * alpha[..., None], alpha])   # premultiplied (the renderer's HD artwork path)
    return Image.fromarray((np.clip(out, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA")


# ---------------------------------------------------------------- driver

def capture(exe, disc, folder):
    os.makedirs(folder, exist_ok=True)
    procs = []
    for c in COURSES:
        env = dict(os.environ, GT_ARCADE_COURSE=c, GT_HILLLOG="1", GT_FAKE_TRIGGERS="7900,255,0")
        d = os.path.join(folder, c)
        os.makedirs(d, exist_ok=True)
        procs.append(subprocess.Popen([os.path.abspath(exe), "--disc", disc, "--headless", "--frames", "9600",
                                       "--press", RACE_SCRIPT], cwd=d, env=env,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
    for p in procs:
        p.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="+", help="<captures> <out>, or with --run: <disc.cue> <out>")
    ap.add_argument("--run", metavar="EXE", help="capture first by racing every course with this headless build")
    ap.add_argument("--scale", type=int, default=8)
    args = ap.parse_args()
    if len(args.paths) != 2:
        ap.error("need two paths")
    src, out = args.paths
    if args.run:
        tmp = os.path.join(os.path.dirname(os.path.abspath(out)), "hill_captures")
        print("capturing every course into", tmp)
        capture(args.run, src, tmp)
        src = tmp
    os.makedirs(out, exist_ok=True)
    files = sorted(glob.glob(os.path.join(src, "**", "hill_*.ppm"), recursive=True))
    done = 0
    for f in files:
        stem = os.path.splitext(os.path.basename(f))[0]
        rgb = np.asarray(Image.open(f).convert("RGB"))
        a = np.asarray(Image.open(f[:-4] + ".pgm"))
        h, w = a.shape
        if h != 32 or not 60 <= w <= 66:
            continue   # skylines, cloud / tree strips: left as they are
        if (a == 0).all():
            continue
        seed = zlib.crc32(stem.split("_p")[0].encode())   # one noise field per course: panels match
        img = remake(rgb, a, args.scale, seed)
        img.save(os.path.join(out, stem.lower() + ".png"))
        done += 1
    print("wrote %d HD hill panels to %s" % (done, out))


if __name__ == "__main__":
    main()
