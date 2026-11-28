"""Backdrops for the redrawn Arcade front end (runtime/front_end.cpp), drawn
from scratch and written to the HD asset folder as ui_fe_<name>.png (16:9):

  fe_menu    the Arcade menu and difficulty: the start straight at golden
             hour (tools/hd_scenes.py 'arcade'), rendered across the whole 16:9
  fe_garage  manufacturer / car screens and Custom Race: a dark showroom,
             polished floor, light strips in the ceiling and walls, a lit
             turntable where the game's 3D car stands
  fe_loading the loading screen: a night circuit as a long exposure, light
             trails down the track, bokeh lamps along the horizon
  fe_course  course select: a slate "map table" with terrain contours, a
             grid and a faint circuit trace

    py -3.12 tools/hd_fe.py build/bin/hd [--only fe_garage,fe_course] [--size 2560x1440]

Nothing here comes from the game's pictures.
"""
import argparse
import math
import os
import sys
import time

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hd_scenes as hs  # noqa: E402

F32 = np.float32


def save(img, out, name):
    Image.fromarray((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8)).save(os.path.join(out, 'ui_%s.png' % name))


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


# ------------------------------------------------------------------ showroom


def garage(W, H):
    """A showroom seen from low down: rays against a floor, ceiling, back and
    side walls (analytic), lit by emissive strips; the polished floor mirrors
    the ceiling strips (blurred by its roughness)."""
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    f = 0.5 * W / math.tan(math.radians(70) / 2)
    cam = np.array([0.0, 1.25, -7.5], F32)
    pitch = -0.05
    dx = (xs + 0.5 - W / 2) / f
    dy = -(ys + 0.5 - H / 2) / f
    cp, sp = math.cos(pitch), math.sin(pitch)
    d = np.stack([dx, dy * cp + sp, -dy * sp + cp], -1)
    d /= np.linalg.norm(d, axis=-1, keepdims=True)
    CEIL, BACK, SIDE = 6.0, 14.0, 13.0
    TX, TZ = -1.3, 1.5          # where the game's car stands in the layout (front_end.cpp car_screen)
    out = np.zeros((H, W, 3), F32)

    def strips_ceiling(X, Z):
        """Emission of the ceiling light strips at (X, Z) on the ceiling."""
        e = np.zeros(X.shape, F32)
        for sx in (-4.5, -1.5, 1.5, 4.5):
            e += smooth((0.22 - np.abs(X - sx)) / 0.06) * smooth((11.0 - np.abs(Z - 3.0)) / 0.3)
        return e

    def wall_back(X, Y):
        e = np.zeros(X.shape, F32)
        # vertical light slats, brighter near the middle
        for k in range(-9, 10):
            sx = k * 1.35
            e += smooth((0.07 - np.abs(X - sx)) / 0.03) * smooth((Y - 0.4) / 0.2) * smooth((4.6 - Y) / 0.2) * (0.35 + 0.65 * math.exp(-(k / 5.0) ** 2))
        return e

    def ground_light(X, Z):
        """Light falling on the floor: under the strips, plus the turntable pool."""
        g = np.zeros(X.shape, F32)
        for sx in (-4.5, -1.5, 1.5, 4.5):
            g += 0.10 * np.exp(-((X - sx) / 2.2) ** 2) * smooth((11.0 - np.abs(Z - 3.0)) / 3.0)
        r = np.hypot((X - TX) / 1.3, Z - TZ)
        g += 0.45 * np.exp(-(r / 2.6) ** 2)
        g += 0.05 * np.exp(-((Z - BACK) / 3.0) ** 2)
        return g

    warm = np.array([1.0, 0.82, 0.62], F32)
    cool = np.array([0.70, 0.82, 1.0], F32)
    acc = np.array([1.0, 0.42, 0.10], F32)

    t_floor = np.where(d[..., 1] < -1e-4, -cam[1] / np.minimum(d[..., 1], -1e-4), np.inf)
    t_ceil = np.where(d[..., 1] > 1e-4, (CEIL - cam[1]) / np.maximum(d[..., 1], 1e-4), np.inf)
    t_back = np.where(d[..., 2] > 1e-4, (BACK - cam[2]) / np.maximum(d[..., 2], 1e-4), np.inf)
    t_side = np.where(np.abs(d[..., 0]) > 1e-4, (SIDE - np.sign(d[..., 0]) * cam[0]) / np.maximum(np.abs(d[..., 0]), 1e-4), np.inf)
    t = np.minimum(np.minimum(t_floor, t_ceil), np.minimum(t_back, t_side))
    P = cam + d * t[..., None]
    X, Y, Z = P[..., 0], P[..., 1], P[..., 2]

    # floor: polished dark concrete, mirror of the ceiling strips + light pools
    m = t == t_floor
    n1 = hs.fbm(X[m] * 3, Z[m] * 3, 2.0, 3) * 0.5 + hs.fbm(X[m], Z[m], 0.4, 4) * 0.5
    base = 0.045 + 0.012 * n1
    # tiles: thin seams on a 2 m grid
    seam = (np.abs(np.mod(X[m] + 1.0, 2.0) - 1.0) > 0.985) | (np.abs(np.mod(Z[m], 2.0) - 1.0) > 0.985)
    alb = np.where(seam, base * 0.5, base)
    lit = ground_light(X[m], Z[m])
    c = alb[:, None] * (lit[:, None] * warm * 6.0 + 0.6)
    # reflection: the ray mirrored up to the ceiling, smeared by roughness
    dm = d[m]
    tr = (CEIL - 0.0) / np.maximum(-dm[:, 1], 1e-4)
    rX = X[m] + dm[:, 0] * tr
    rZ = Z[m] + dm[:, 2] * tr
    rough = 0.25 + 0.15 * hs.fbm(X[m], Z[m], 1.2, 9)
    refl = np.zeros(rX.shape, F32)
    taps = [(ox, oz) for ox in (-0.5, -0.25, 0, 0.25, 0.5) for oz in (-1.2, -0.6, 0, 0.6, 1.2)]
    for ox, oz in taps:
        refl += strips_ceiling(rX + ox * rough * tr * 0.12, rZ + oz * rough * tr * 0.12)
    refl /= len(taps)
    fres = 0.06 + 0.94 * (1 - np.clip(-dm[:, 1], 0, 1)) ** 5
    c += (refl * fres * 1.2)[:, None] * warm
    # back wall reflected too (slats), faint
    tb = (BACK - Z[m]) / np.maximum(dm[:, 2], 1e-4)
    bY = -dm[:, 1] * tb
    bX = X[m] + dm[:, 0] * tb
    slat = np.zeros(bX.shape, F32)
    for oy in (-0.6, -0.3, 0, 0.3, 0.6):
        slat += wall_back(bX, bY + oy * tb * 0.08)
    c += (slat / 5 * fres * 0.35 * np.exp(-tb / 25.0))[:, None] * cool
    out[m] = c

    # ceiling: dark panels, emissive strips
    m = t == t_ceil
    e = strips_ceiling(X[m], Z[m])
    pan = 0.02 + 0.006 * hs.fbm(X[m], Z[m], 1.0, 5)
    out[m] = pan[:, None] * cool + (e * 3.0)[:, None] * warm

    # back wall: dark ribbed panels, slats, an accent line at waist height
    m = t == t_back
    rib = 0.5 + 0.5 * np.cos(X[m] * 2 * math.pi / 0.45)
    wall = (0.020 + 0.010 * rib) * (0.5 + 0.5 * smooth(Y[m] / 3.0))
    e = wall_back(X[m], Y[m])
    line = smooth((0.035 - np.abs(Y[m] - 0.9)) / 0.02)
    out[m] = wall[:, None] * cool * (1 + 3 * np.exp(-(X[m] / 7) ** 2))[:, None] + (e * 1.3)[:, None] * cool + (line * 1.6)[:, None] * acc

    # side walls: darker, a few slats
    m = t == t_side
    e = np.zeros(m.sum(), F32)
    for k in range(-2, 9):
        e += smooth((0.06 - np.abs(Z[m] - k * 2.0)) / 0.03) * smooth((Y[m] - 0.4) / 0.2) * smooth((4.6 - Y[m]) / 0.2)
    out[m] = (0.012 + 0.004 * hs.fbm(Y[m], Z[m], 1.0, 6))[:, None] * cool + (e * 1.2 * np.exp(-np.maximum(Z[m] + 2, 0) / 12))[:, None] * cool

    # haze in the air, lighter toward the light
    depth = np.minimum(t, 40)
    haze = (1 - np.exp(-depth / 30.0))[..., None] * np.array([0.05, 0.05, 0.06], F32)
    out = out + haze

    class G:
        exposure = 0.72
        grade = dict(sat=0.95, contrast=1.06, lift=(0.005, 0.006, 0.01), gain=(1.0, 1.0, 1.02))
    return hs.post(G, out)


# ------------------------------------------------------------------ course table


def course_table(W, H):
    """Slate map table: terrain contours, a fine grid, a circuit trace."""
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    k = 1920.0 / W
    X, Y = xs * k, ys * k
    h = hs.fbm(X, Y, 520.0, 21) * 0.7 + hs.fbm(X, Y, 180.0, 22) * 0.3
    base = np.array([0.060, 0.072, 0.090], F32)
    img = np.broadcast_to(base, (H, W, 3)).copy()
    # elevation tint
    img += (h * 0.012)[..., None] * np.array([0.6, 0.8, 1.0], F32)
    # contours every 0.12, every fifth one stronger
    lv = h / 0.12
    fr = np.abs(lv - np.round(lv))
    gw = 0.5 * np.hypot(np.gradient(lv, axis=0), np.gradient(lv, axis=1)) + 1e-4
    line = smooth((1.0 - fr / (gw * 1.4)))
    major = (np.mod(np.round(lv), 5) == 0).astype(F32)
    img += (line * (0.07 + 0.10 * major))[..., None] * np.array([0.45, 0.70, 0.85], F32)
    # grid every 120 px (1080p units), with tick crosses
    gx = np.abs(np.mod(X, 120) - 60) > 59.2
    gy = np.abs(np.mod(Y, 120) - 60) > 59.2
    img += ((gx | gy) * 0.03)[..., None] * np.array([0.8, 0.9, 1.0], F32)
    # a circuit trace on the right, glowing faintly
    th = np.linspace(0, 2 * math.pi, 1400)
    cx, cy, R = 1380.0, 600.0, 260.0
    r = R * (1 + 0.22 * np.sin(2 * th + 0.4) + 0.12 * np.cos(3 * th) + 0.06 * np.sin(5 * th + 1))
    px = cx + r * np.cos(th) * 1.25
    py = cy + r * np.sin(th) * 0.72
    mask = Image.new('F', (W, H), 0)
    from PIL import ImageDraw
    dr = ImageDraw.Draw(mask)
    pts = [(float(a / k), float(b / k)) for a, b in zip(px, py)]
    dr.line(pts + [pts[0]], fill=1.0, width=max(2, int(5 / k)))
    m = np.asarray(mask, F32)
    glow = hs.blur(m[..., None].repeat(3, 2), max(2, int(14 / k)))
    acc = np.array([1.0, 0.45, 0.12], F32)
    img += m[..., None] * acc * 0.22 + glow * acc * 0.5
    # light from the top left, vignette
    vx, vy = xs / W, ys / H
    img *= (0.75 + 0.5 * np.exp(-((vx - 0.25) ** 2 + (vy - 0.1) ** 2) / 0.25))[..., None]
    rr = np.hypot((vx - 0.5) * 1.6, (vy - 0.5) * 1.2)
    img *= (1 - 0.45 * smooth((rr - 0.4) / 0.6))[..., None]
    rng = np.random.default_rng(3)
    img += rng.standard_normal((H, W, 1)).astype(F32) * 0.006
    return np.clip(img, 0, 1) ** (1 / 1.0)


# ------------------------------------------------------------------ loading


def light_trails(W, H):
    """A circuit at night as a long exposure: dark asphalt in perspective
    under a deep blue dusk, the pit straight's lamps as soft bokeh along the
    horizon, and the cars as red and white light trails sweeping down the
    track towards the viewer (the loading screen, front_end.cpp)."""
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    u = (xs + 0.5) / W
    v = (ys + 0.5) / H
    hz = 0.47                                    # horizon
    img = np.zeros((H, W, 3), F32)
    # sky: deep blue fading to a warm glow over the horizon
    t = np.clip((hz - v) / hz, 0, 1)
    sky = (np.array([0.10, 0.09, 0.14], F32) * (1 - t[..., None]) + np.array([0.008, 0.014, 0.04], F32) * t[..., None])
    glow = np.exp(-((u - 0.62) ** 2) / 0.08 - ((v - hz) ** 2) / 0.004)
    sky += glow[..., None] * np.array([0.22, 0.11, 0.05], F32)
    img[:] = sky
    # ground plane: perspective coordinates (x across, z depth)
    below = v > hz
    z = np.where(below, 1.5 / np.maximum(v - hz, 1e-4), 1e4)
    vpx = 0.58                                   # vanishing point x
    x = (u - vpx) * z * 1.8
    # track: 12 units wide, curving gently to the left as it nears the horizon
    curve = 0.00022 * z * z
    xr = x + curve
    road = np.abs(xr) < 6.0
    n = hs.fbm(x * 4, z * 4, 1.0, seed=7) if hasattr(hs, 'fbm') else 0
    asphalt = 0.018 + 0.010 * np.asarray(n, F32)
    shade = np.where(road, asphalt, 0.006 + 0.004 * np.asarray(n, F32))
    ground = np.stack([shade * 0.9, shade * 0.95, shade * 1.15], -1)
    # kerbs at the edges: red / white blocks
    kerb = (np.abs(np.abs(xr) - 6.2) < 0.35) & below
    blocks = (np.floor(z * 0.5) % 2 == 0)
    kc = np.where(blocks[..., None], np.array([0.20, 0.02, 0.02], F32), np.array([0.16, 0.16, 0.16], F32))
    ground = np.where(kerb[..., None], kc, ground)
    # lamps' sheen on the asphalt, stronger far away
    sheen = np.exp(-np.abs(xr) / 6) * np.exp(-z / 400) * 0.06
    ground += sheen[..., None] * np.array([1.0, 0.75, 0.45], F32)
    fog = np.clip(1 - np.exp(-z / 700), 0, 1)[..., None]
    ground = ground * (1 - fog) + sky * fog
    img = np.where(below[..., None], ground, img)
    # light trails: each a lane offset, the trail bright near and fading off far
    rng = np.random.default_rng(11)
    trails = np.zeros((H, W, 3), F32)
    lanes = [(-3.6, (1.0, 0.12, 0.06)), (-2.9, (1.0, 0.18, 0.08)), (-1.6, (1.0, 0.85, 0.6)), (-0.9, (0.9, 0.9, 1.0)),
             (0.6, (1.0, 0.1, 0.05)), (1.4, (1.0, 0.24, 0.10)), (2.6, (0.95, 0.92, 1.0)), (3.4, (1.0, 0.7, 0.4))]
    for lx, colr in lanes:
        d = np.abs(xr - lx)                      # world units: trails thin out with distance
        w = 0.05 + 0.02 * rng.random()
        core = np.exp(-(d / w) ** 2)
        halo = np.exp(-(d / (w * 6)) ** 2) * 0.25
        along = np.clip(1.4 - z / 500, 0, 1) ** 1.2 * below
        flick = 0.8 + 0.2 * np.sin(z * (0.05 + 0.05 * rng.random()) + rng.random() * 6)
        trails += ((core + halo) * along * flick)[..., None] * np.array(colr, F32) * 1.6
    img += trails
    # lamps along the horizon: bokeh discs of several sizes
    bok = np.zeros((H, W, 3), F32)
    for k in range(42):
        bx = rng.uniform(0.0, 1.0)
        by = hz - rng.uniform(0.0, 0.10) * (1 + rng.random())
        r = rng.uniform(0.006, 0.03)
        warm = rng.random()
        colb = np.array([1.0, 0.62 + 0.25 * warm, 0.30 + 0.5 * warm * warm], F32)
        dd = np.hypot((u - bx) * W / H, v - by)
        disc = np.clip((r - dd) / (r * 0.12), 0, 1) * (0.05 + 0.07 * rng.random())
        bok += disc[..., None] * colb
    img += bok
    # tall floodlight masts with glare at the top
    for mx in (0.18, 0.34, 0.80, 0.93):
        top = hz - 0.30 - 0.05 * rng.random()
        mast = (np.abs(u - mx) < 0.0016) & (v > top) & (v < hz + 0.01)
        img = np.where(mast[..., None], img * 0.3 + 0.01, img)
        g = np.exp(-(((u - mx) * W / H) ** 2 + (v - top) ** 2) / 0.0012)
        img += g[..., None] * np.array([1.0, 0.92, 0.75], F32) * 0.9
        star = np.exp(-np.abs((u - mx) * W / H) / 0.05 - ((v - top) / 0.0018) ** 2) * 0.35
        img += star[..., None] * np.array([1.0, 0.9, 0.7], F32)
    # vignette and a filmic curve
    rr = np.hypot((u - 0.5) * 1.5, (v - 0.55) * 1.2)
    img *= (1 - 0.55 * smooth((rr - 0.35) / 0.65))[..., None]
    img = img / (1 + img) * 1.35
    img += rng.standard_normal((H, W, 1)).astype(F32) * 0.005
    return np.clip(img, 0, 1) ** (1 / 1.1)


# ------------------------------------------------------------------ main


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out')
    ap.add_argument('--only')
    ap.add_argument('--size', default='2560x1440')
    a = ap.parse_args()
    W, H = map(int, a.size.split('x'))
    os.makedirs(a.out, exist_ok=True)
    names = a.only.split(',') if a.only else ['fe_garage', 'fe_course', 'fe_menu', 'fe_loading']
    for n in names:
        t0 = time.time()
        if n == 'fe_garage':
            img = garage(W, H)
        elif n == 'fe_course':
            img = course_table(W, H)
        elif n == 'fe_loading':
            img = light_trails(W, H)
        elif n == 'fe_menu':
            img = hs.render('arcade', W, H, 1.25)
        else:
            print('unknown', n)
            continue
        save(img, a.out, n)
        print('%s: %.1fs' % (n, time.time() - t0))


if __name__ == '__main__':
    main()
