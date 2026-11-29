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
  gt_town    GT mode's town map at night (4:3, under the redrawn icons):
             blocks, parks, a bay and avenues joining its sixteen places
  fe_licence GT mode's licence centre: a chequered test apron, cones
  fe_test    machine test: the test course's straight at dusk, timing gantry
  fe_wash    car wash: a wet tiled bay with brush rollers, mist and bubbles
  fe_dealer  GT mode's dealers: a showroom at night, a glass front onto the
             city's lights, a gloss floor mirroring the downlights
  fe_workshop the tuning shops: a workshop at night, tools on a pegboard,
             a lit bench, hanging lamps over an epoxy floor
  fe_home    GT mode's My Home and garage: a private garage at night, the
             door half open onto a dusk street, a strip light, shelving
  fe_race    GT mode's race screens: a floodlit start straight at night,
             grandstand, pit building, start gantry, grid boxes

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


# ------------------------------------------------------------------ GT mode town


# GT mode's sixteen places, centres in the game's 640x480 map space (GTMENU
# location table *(0x800A7600)): home, exit, go race, car wash, Toyota,
# Nissan, Honda, Mazda, Subaru, Aston Martin, Dodge, TVR, Mitsubishi,
# Chevrolet, machine test, licence. front_end.cpp puts the icons on them.
TOWN = [(298, 211), (579, 429), (330, 332), (91, 311), (391, 126), (198, 259), (477, 248), (169, 154), (202, 377),
        (119, 66), (302, 49), (488, 60), (519, 160), (419, 404), (84, 198), (445, 322)]
AVENUES = [(9, 10), (10, 11), (11, 12), (12, 6), (6, 15), (15, 13), (13, 1), (13, 2), (2, 8), (8, 3), (3, 14),
           (14, 9), (14, 7), (7, 0), (0, 4), (4, 10), (4, 12), (0, 5), (5, 2), (2, 15), (0, 6), (7, 9), (5, 3), (5, 8)]


def town(W, H):
    """GT mode's town at night seen from above (4:3, the game's map space):
    a bay and a river on the east side, blocks between a skewed street grid,
    parks, lit windows, and avenues joining the sixteen places."""
    from PIL import ImageDraw
    S = 2                                   # masks drawn at twice the size, then box-filtered
    k = W * S / 640.0                       # mask px per map unit

    def P(x, y):
        return (x * k, y * k)

    def mask(draw):
        m = Image.new('L', (W * S, H * S), 0)
        draw(ImageDraw.Draw(m))
        return np.asarray(m.resize((W, H), Image.BOX), F32) / 255.0

    def bez(a, b, bend):
        (x0, y0), (x1, y1) = a, b
        mx, my = (x0 + x1) / 2 - (y1 - y0) * bend, (y0 + y1) / 2 + (x1 - x0) * bend
        return [((1 - t) ** 2 * x0 + 2 * (1 - t) * t * mx + t * t * x1, (1 - t) ** 2 * y0 + 2 * (1 - t) * t * my + t * t * y1)
                for t in np.linspace(0, 1, 40)]

    def water_draw(d):
        coast = [P(600 + 22 * math.sin(y / 55.0) - 50 * math.exp(-((y - 250) / 70.0) ** 2), y) for y in range(-8, 497, 6)]
        d.polygon(coast + [P(700, 500), P(700, -10)], fill=255)
        river = bez((540, -12), (650, 170), 0.16)
        d.line([P(*p) for p in river], fill=255, width=int(26 * k), joint='curve')
        canal = bez((-10, 432), (250, 500), -0.10)   # a canal along the south edge
        d.line([P(*p) for p in canal], fill=255, width=int(16 * k), joint='curve')
    water = mask(water_draw)
    land = 1.0 - water

    ang = math.radians(14)
    ca, sa = math.cos(ang), math.sin(ang)
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    X, Y = xs * 640.0 / W, ys * 640.0 / W   # map units
    gu = X * ca + Y * sa
    gv = -X * sa + Y * ca
    cell = 24.0
    su = np.abs(np.mod(gu, cell) - cell / 2)
    sv = np.abs(np.mod(gv, cell * 1.3) - cell * 0.65)
    px = 640.0 / W                          # one output px in map units
    street = np.maximum(smooth((su - (cell / 2 - 1.6)) / px), smooth((sv - (cell * 0.65 - 1.6)) / px))
    blocks = land * (1 - street)
    # every block its own shade; some are open squares
    iu = np.floor(gu / cell).astype(np.int64)
    iv = np.floor(gv / (cell * 1.3)).astype(np.int64)
    hb = ((iu * 73856093) ^ (iv * 19349663)) & 0xFFFF
    shade = 0.82 + 0.40 * (hb % 97) / 96.0
    plaza = (hb % 13 == 0).astype(F32)
    lit_block = (hb % 5 < 2).astype(F32)

    n1 = hs.fbm(X * 3, Y * 3, 220.0, 41)
    park = smooth((hs.fbm(X * 3, Y * 3, 420.0, 42) - 0.55) / 0.10) * land

    def avenue_draw(width):
        def f(d):
            for i, (a, b) in enumerate(AVENUES):
                bend = 0.10 * (1 if (a * 7 + b * 3) % 2 else -1)
                pts = [P(*p) for p in bez(TOWN[a], TOWN[b], bend)]
                d.line(pts, fill=255, width=int(width * k), joint='curve')
                for p in (pts[0], pts[-1]):
                    r = width * k / 2
                    d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=255)
        return f
    def expressway(d):   # along the waterfront, warm lit
        pts = [P(*p) for p in bez((520, -12), (560, 470), -0.06)]
        d.line(pts, fill=255, width=int(7 * k), joint='curve')
        pts = [P(*p) for p in bez((-12, 236), (300, 270), 0.05)] + [P(*p) for p in bez((300, 270), (556, 300), -0.05)]
        d.line(pts, fill=255, width=int(7 * k), joint='curve')
    xway = mask(expressway)
    casing = mask(avenue_draw(9.0))
    road = mask(avenue_draw(5.6))
    centre = mask(avenue_draw(0.7))

    img = np.zeros((H, W, 3), F32)
    ground = np.array([0.050, 0.060, 0.078], F32)
    blockc = np.array([0.094, 0.110, 0.140], F32) * ((1 + 0.10 * n1) * shade * (1 - 0.35 * plaza))[..., None]
    img[:] = ground
    img = img * (1 - blocks[..., None]) + blockc * blocks[..., None]
    img = img * (1 - park[..., None] * 0.85) + np.array([0.070, 0.165, 0.150], F32) * park[..., None] * 0.85
    # lit windows: sparse warm dots on the blocks
    rng = np.random.default_rng(7)
    lights = (rng.random((H, W)) > 0.9975).astype(F32) * blocks * (1 - park) * lit_block * (1 - plaza)
    lights = hs.blur(lights[..., None], 1)[..., 0] * 9.0
    img += lights[..., None] * np.array([1.0, 0.72, 0.38], F32) * 0.35
    # water: deep, with a lit shoreline
    wcol = np.array([0.018, 0.034, 0.060], F32) * (1 + 0.25 * hs.fbm(X * 3, Y * 3, 90.0, 43))[..., None]
    img = img * (1 - water[..., None]) + wcol * water[..., None]
    shore = hs.blur(land[..., None], max(2, W // 400))[..., 0]
    edge = np.clip(shore * water * 2.2, 0, 1)
    img += edge[..., None] * np.array([0.25, 0.55, 0.75], F32) * 0.22
    # avenues: dark casing, a grey surface with a faint glow, a centre line
    glow = hs.blur(road[..., None], max(2, W // 160))[..., 0]
    img += glow[..., None] * np.array([1.0, 0.55, 0.22], F32) * 0.10
    xglow = hs.blur(xway[..., None], max(2, W // 120))[..., 0]
    img += xglow[..., None] * np.array([1.0, 0.50, 0.15], F32) * 0.16
    img = img * (1 - xway[..., None]) + np.array([0.20, 0.13, 0.08], F32) * xway[..., None]
    img = img * (1 - casing[..., None]) + np.array([0.030, 0.034, 0.044], F32) * casing[..., None]
    img = img * (1 - road[..., None]) + np.array([0.250, 0.272, 0.315], F32) * road[..., None]
    img += centre[..., None] * np.array([0.10, 0.10, 0.11], F32)
    # a faint survey grid and a vignette
    g = (np.abs(np.mod(X, 40) - 20) > 19.6) | (np.abs(np.mod(Y, 40) - 20) > 19.6)
    img += (g * 0.018)[..., None] * np.array([0.7, 0.85, 1.0], F32)
    vx, vy = xs / W, ys / H
    rr = np.hypot((vx - 0.5) * 1.4, (vy - 0.5) * 1.4)
    img *= (1 - 0.40 * smooth((rr - 0.45) / 0.55))[..., None]
    img += rng.standard_normal((H, W, 1)).astype(F32) * 0.005
    return np.clip(img, 0, 1)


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


# ------------------------------------------------------------------ GT mode places


def _ground(W, H, hz, cam=1.6, vpx=0.5, spread=1.8):
    """Per-pixel ground coordinates under a level camera: depth z, across x
    (world units), the below-horizon mask, and the projection back."""
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    u = (xs + 0.5) / W
    v = (ys + 0.5) / H
    below = v > hz
    z = np.where(below, cam / np.maximum(v - hz, 1e-4) * (H / 1440.0) / (H / 1440.0), 1e5).astype(F32)
    x = (u - vpx) * z * spread
    proj = lambda wx, wz, wy=0.0: ((vpx + wx / (wz * spread)) * W, (hz + (cam - wy) / wz) * H)
    return u, v, below, z, x, proj


def _overlay(W, H, ss=2):
    """An RGBA layer drawn with PIL at ss times the size (smooth edges)."""
    from PIL import ImageDraw
    im = Image.new('RGBA', (W * ss, H * ss), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im), ss


def _over(img, layer, ss):
    lay = np.asarray(layer.resize((layer.width // ss, layer.height // ss), Image.LANCZOS), F32) / 255.0
    a = lay[..., 3:4]
    return img * (1 - a) + (lay[..., :3] ** 2.2) * a


def licence(W, H):
    """The licence centre: a test apron of blue and white chequer tiles in
    the morning haze, lines of orange cones and a braking box, a pit
    building and grandstand low on the horizon."""
    hz = 0.40
    u, v, below, z, x, proj = _ground(W, H, hz, cam=3.2)
    img = np.zeros((H, W, 3), F32)
    t = np.clip((hz - v) / hz, 0, 1)[..., None]
    sky = np.array([0.55, 0.62, 0.72], F32) * (1 - t) + np.array([0.16, 0.26, 0.48], F32) * t
    sun = np.exp(-(((u - 0.78) * W / H) ** 2 + (v - 0.12) ** 2) / 0.02)[..., None]
    sky += sun * np.array([0.55, 0.45, 0.30], F32)
    cl = hs.fbm(u * 3.0, v * 9.0, 1.0, 5)
    sky += (np.clip(cl * 1.4 - 0.2, 0, 1) * (1 - t[..., 0]) * 0.12)[..., None] * np.array([1.0, 1.0, 1.0], F32)
    img[:] = sky
    # the apron: 3-unit chequer, worn; the track beyond it
    n = np.asarray(hs.fbm(x * 0.3, z * 0.3, 1.0, 9), F32)
    cx, cz = np.floor(x / 2.0), np.floor(z / 2.0)
    chk = (np.mod(cx + cz, 2) == 0)
    blue = np.array([0.05, 0.10, 0.38], F32)
    white = np.array([0.62, 0.64, 0.68], F32)
    tile = np.where(chk[..., None], blue, white) * (0.85 + 0.15 * n)[..., None]
    gx = np.abs(np.mod(x, 2.0) - 1.0) > 0.98
    gz = np.abs(np.mod(z, 2.0) - 1.0) > 0.98
    tile = np.where((gx | gz)[..., None], tile * 0.7, tile)
    far = z > 90
    asphalt = (0.10 + 0.03 * n)[..., None] * np.array([1.0, 1.0, 1.05], F32)
    grass = (0.10 + 0.05 * n)[..., None] * np.array([0.45, 0.62, 0.30], F32)
    ground = np.where(far[..., None], np.where((z < 120)[..., None], asphalt, grass), tile)
    # braking box: white lines on the apron
    box = ((np.abs(np.abs(x) - 4.5) < 0.12) & (z > 18) & (z < 30)) | ((np.abs(z - 18) < 0.25) & (np.abs(x) < 4.5)) \
        | ((np.abs(z - 30) < 0.25) & (np.abs(x) < 4.5))
    ground = np.where(box[..., None], np.array([0.85, 0.85, 0.82], F32), ground)
    # sun sheen, haze
    sheen = np.exp(-((u - 0.78) ** 2) / 0.02) * np.exp(-z / 200) * 0.10
    ground += sheen[..., None] * np.array([1.0, 0.9, 0.75], F32)
    fog = np.clip(1 - np.exp(-z / 260), 0, 1)[..., None] * 0.85
    ground = ground * (1 - fog) + sky * fog
    img = np.where(below[..., None], ground, img)
    # horizon: pit building, grandstand roof, trees
    lay, dr, ss = _overlay(W, H)
    hy = hz * H * ss
    rng = np.random.default_rng(4)
    xs_ = 0.0
    while xs_ < W * ss:   # tree line
        w = rng.uniform(20, 60) * ss * W / 2560
        h = rng.uniform(14, 40) * ss * H / 1440
        dr.ellipse([xs_, hy - h, xs_ + w, hy + 4 * ss], fill=(40, 58, 46, 255))
        xs_ += w * 0.6
    gx0, gx1 = 0.08 * W * ss, 0.46 * W * ss
    dr.rectangle([gx0, hy - 46 * ss * H / 1440, gx1, hy + 2], fill=(70, 76, 88, 255))   # stand
    dr.polygon([(gx0 - 20 * ss, hy - 46 * ss * H / 1440), (gx1 + 20 * ss, hy - 60 * ss * H / 1440),
                (gx1 + 20 * ss, hy - 70 * ss * H / 1440), (gx0 - 20 * ss, hy - 54 * ss * H / 1440)], fill=(150, 156, 168, 255))
    for k in range(60):   # spectators' colours
        px = gx0 + (gx1 - gx0) * rng.random()
        py = hy - rng.uniform(6, 40) * ss * H / 1440
        c = tuple(int(v_) for v_ in rng.integers(60, 200, 3))
        dr.rectangle([px, py, px + 3 * ss, py + 3 * ss], fill=c + (255,))
    px0, px1 = 0.56 * W * ss, 0.74 * W * ss   # pit building with a control tower
    dr.rectangle([px0, hy - 30 * ss * H / 1440, px1, hy + 2], fill=(196, 200, 206, 255))
    dr.rectangle([px0, hy - 22 * ss * H / 1440, px1, hy - 16 * ss * H / 1440], fill=(40, 60, 96, 255))
    dr.rectangle([px1 - 50 * ss, hy - 80 * ss * H / 1440, px1 - 18 * ss, hy - 30 * ss * H / 1440], fill=(182, 186, 194, 255))
    dr.rectangle([px1 - 54 * ss, hy - 76 * ss * H / 1440, px1 - 14 * ss, hy - 64 * ss * H / 1440], fill=(30, 46, 80, 255))
    # cones: two lines leading to the box and a slalom on the right
    cones = [(-6.0, zz) for zz in range(6, 60, 5)] + [(6.0, zz) for zz in range(6, 60, 5)] + \
            [(14.0 + (3 if i % 2 else -3), 10 + 6 * i) for i in range(9)]
    for wx, wz in sorted(cones, key=lambda c: -c[1]):
        bx, by = proj(wx, wz)
        bx, by = bx * ss, by * ss
        s = H * ss / wz
        hw, hh = 0.22 * s, 0.75 * s
        dr.ellipse([bx - hw * 1.8, by - hw * 0.25, bx + hw * 2.6, by + hw * 0.45], fill=(0, 0, 0, 70))   # shadow
        dr.polygon([(bx - hw * 1.3, by), (bx + hw * 1.3, by), (bx + hw * 1.3, by - hw * 0.35), (bx - hw * 1.3, by - hw * 0.35)],
                   fill=(30, 30, 30, 255))
        dr.polygon([(bx - hw, by - hw * 0.3), (bx + hw, by - hw * 0.3), (bx + hw * 0.12, by - hh), (bx - hw * 0.12, by - hh)],
                   fill=(255, 104, 20, 255))
        f0, f1 = 0.45, 0.62
        dr.polygon([(bx - hw * (1 - f0 * 0.88), by - hh * f0), (bx + hw * (1 - f0 * 0.88), by - hh * f0),
                    (bx + hw * (1 - f1 * 0.88), by - hh * f1), (bx - hw * (1 - f1 * 0.88), by - hh * f1)], fill=(240, 240, 236, 255))
        dr.polygon([(bx + hw * 0.15, by - hw * 0.3), (bx + hw, by - hw * 0.3), (bx + hw * 0.12, by - hh)], fill=(200, 70, 10, 120))
    img = _over(img, lay, ss)
    rr = np.hypot((u - 0.5) * 1.5, (v - 0.55) * 1.2)
    img *= (1 - 0.45 * smooth((rr - 0.4) / 0.6))[..., None]
    img = img / (1 + img * 0.6) * 1.25
    img += np.random.default_rng(2).standard_normal((H, W, 1)).astype(F32) * 0.004
    return np.clip(img, 0, 1) ** (1 / 1.25)


def test_straight(W, H):
    """The machine test: the test course's long straight at dusk, lane lines
    running to a low sun, a timing gantry with its lights, distance boards
    and a guard rail on either side."""
    hz, vpx = 0.46, 0.56
    u, v, below, z, x, proj = _ground(W, H, hz, cam=1.4, vpx=vpx)
    t = np.clip((hz - v) / hz, 0, 1)[..., None]
    sky = np.array([0.95, 0.46, 0.20], F32) * (1 - t) ** 3 + np.array([0.30, 0.20, 0.36], F32) * (1 - (1 - t) ** 3)
    sky = sky * (1 - t * 0.6) + np.array([0.04, 0.05, 0.14], F32) * t * 0.6
    sun = np.exp(-(((u - vpx) * W / H) ** 2 + ((v - hz + 0.02) * 1.0) ** 2) / 0.0015)[..., None]
    halo = np.exp(-(((u - vpx) * W / H) ** 2 + (v - hz) ** 2) / 0.03)[..., None]
    sky += sun * np.array([1.6, 1.2, 0.7], F32) + halo * np.array([0.5, 0.25, 0.08], F32)
    img = sky.copy()
    n = np.asarray(hs.fbm(x * 0.4, z * 0.05, 1.0, 13), F32)
    road = np.abs(x) < 12
    asphalt = (0.055 + 0.02 * n)[..., None] * np.array([1.0, 0.98, 1.0], F32)
    grass = (0.05 + 0.03 * n)[..., None] * np.array([0.40, 0.48, 0.26], F32)
    ground = np.where(road[..., None], asphalt, grass)
    lines = (np.abs(np.abs(x) - 11.6) < 0.18) | ((np.abs(np.abs(x) - 4.0) < 0.10) & (np.mod(z, 12) < 6))
    ground = np.where((lines & road)[..., None], np.array([0.75, 0.74, 0.70], F32), ground)
    # the low sun on the asphalt: a long warm streak, brighter far off
    dv = np.maximum(v - hz, 0)
    streak = np.exp(-((u - vpx) * W / H) ** 2 / (0.0004 + 0.008 * dv)) * np.clip(1.2 - dv * 3, 0, 1)
    ground += (streak * 0.55)[..., None] * np.array([1.0, 0.62, 0.28], F32) * road[..., None]
    fog = np.clip(1 - np.exp(-z / 900), 0, 1)[..., None]
    ground = ground * (1 - fog) + sky * fog
    img = np.where(below[..., None], ground, img)
    lay, dr, ss = _overlay(W, H)
    S = lambda p: (p[0] * ss, p[1] * ss)
    # guard rails: from near to the vanishing point
    for side in (-1, 1):
        wx = side * 14.5
        pts = [S(proj(wx, 1.2)), S(proj(wx, 3000)), S(proj(wx, 3000, 0.9)), S(proj(wx, 1.2, 0.9))]
        dr.polygon(pts, fill=(34, 32, 40, 255))
        for k in range(1, 40):
            zz = 2.0 * 1.18 ** k
            a, b = S(proj(wx, zz)), S(proj(wx, zz, 0.9))
            dr.line([a, b], fill=(70, 64, 70, 255), width=max(1, int(3 * ss * 6 / zz)))
        dr.line([S(proj(wx, 1.2, 0.75)), S(proj(wx, 3000, 0.75))], fill=(150, 150, 160, 255), width=max(2, int(4 * ss)))
    # distance boards on the right
    for zz in (25, 50, 100, 200):
        x0, y0 = S(proj(16.5, zz, 3.4))
        x1, y1 = S(proj(19.5, zz, 1.6))
        dr.rectangle([x0, y0, x1, y1], fill=(232, 232, 236, 255), outline=(20, 20, 24, 255), width=max(1, int(6 * ss * 4 / zz)))
        bw = (x1 - x0) * 0.16
        dr.rectangle([x0 + bw, y0 + (y1 - y0) * 0.3, x1 - bw, y0 + (y1 - y0) * 0.7], fill=(30, 30, 40, 255))
        px, py = S(proj(18.0, zz, 1.6))
        _, gy = S(proj(18.0, zz, 0.0))
        dr.line([(px, py), (px, gy)], fill=(40, 40, 46, 255), width=max(1, int(8 * ss * 4 / zz)))
    # the timing gantry
    zg = 34.0
    l0, lt = S(proj(-13.0, zg)), S(proj(-13.0, zg, 7.0))
    r0, rt = S(proj(13.0, zg)), S(proj(13.0, zg, 7.0))
    pw = 0.5 * ss * H / zg
    for (bx, by), (tx, ty) in ((l0, lt), (r0, rt)):
        dr.rectangle([bx - pw, ty, bx + pw, by], fill=(28, 28, 34, 255))
    dr.rectangle([lt[0] - pw, lt[1] - pw * 3.2, rt[0] + pw, lt[1] + pw * 0.4], fill=(24, 24, 30, 255))
    dr.rectangle([lt[0] + pw * 4, lt[1] - pw * 2.4, rt[0] - pw * 4, lt[1] - pw * 0.6], fill=(14, 14, 18, 255))
    for k in range(6):   # lights
        cx = lt[0] + (rt[0] - lt[0]) * (0.36 + 0.056 * k)
        cy = lt[1] - pw * 1.5
        col = (255, 60, 40, 255) if k < 3 else (60, 255, 120, 255)
        dr.ellipse([cx - pw * 0.6, cy - pw * 0.6, cx + pw * 0.6, cy + pw * 0.6], fill=col)
    img = _over(img, lay, ss)
    # light glows of the gantry
    for k in range(6):
        cx = (lt[0] + (rt[0] - lt[0]) * (0.36 + 0.056 * k)) / ss / W
        cy = (lt[1] - pw * 1.5) / ss / H
        g = np.exp(-(((u - cx) * W / H) ** 2 + (v - cy) ** 2) / 0.00012)[..., None]
        img += g * (np.array([1.0, 0.25, 0.15], F32) if k < 3 else np.array([0.25, 1.0, 0.45], F32)) * 0.6
    rr = np.hypot((u - 0.5) * 1.5, (v - 0.5) * 1.2)
    img *= (1 - 0.5 * smooth((rr - 0.35) / 0.65))[..., None]
    img = img / (1 + img) * 1.4
    img += np.random.default_rng(6).standard_normal((H, W, 1)).astype(F32) * 0.005
    return np.clip(img, 0, 1) ** (1 / 1.1)


def car_wash(W, H):
    """A car wash bay: wet tiled floor mirroring the light strips, blue tile
    walls, the two tall brush rollers at the sides, spray mist and soap
    bubbles. The game's 3D car stands in the middle."""
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    u = (xs + 0.5) / W
    v = (ys + 0.5) / H
    hz = 0.52
    img = np.zeros((H, W, 3), F32)
    # back wall: blue tiles, a cyan light band, darker towards the top
    wall = v < hz
    tx = np.mod(u * W / H * 18, 1.0)
    ty = np.mod(v * 18, 1.0)
    grout = (tx < 0.05) | (ty < 0.05)
    wcol = np.where(grout[..., None], np.array([0.05, 0.08, 0.12], F32), np.array([0.07, 0.16, 0.30], F32))
    wcol = wcol * (0.5 + 0.7 * (v / hz))[..., None]
    band = np.exp(-((v - 0.16) / 0.012) ** 2)[..., None]
    wcol += band * np.array([0.2, 0.9, 1.2], F32) + np.exp(-((v - 0.16) / 0.06) ** 2)[..., None] * np.array([0.04, 0.18, 0.26], F32)
    img = np.where(wall[..., None], wcol, img)
    # floor: dark wet tiles in perspective, mirroring the light band
    zf = 1.0 / np.maximum(v - hz, 1e-4)
    xf = (u - 0.5) * zf
    fx = np.mod(xf * 2.2, 1.0)
    fz = np.mod(zf * 0.9, 1.0)
    fgrout = (fx < 0.04) | (fz < 0.06)
    floor = np.where(fgrout[..., None], np.array([0.015, 0.02, 0.03], F32), np.array([0.035, 0.045, 0.06], F32))
    refl_v = hz - (v - hz)   # mirrored row
    rband = np.exp(-((refl_v - 0.16) / (0.012 + (v - hz) * 0.08)) ** 2)[..., None]
    floor += rband * np.array([0.10, 0.45, 0.60], F32) * np.exp(-(v - hz) * 2.5)[..., None]
    floor += np.exp(-((u - 0.5) / 0.22) ** 2 - ((v - 0.80) / 0.10) ** 2)[..., None] * np.array([0.08, 0.10, 0.12], F32)   # lit stand
    img = np.where(~wall[..., None], floor, img)
    # brush rollers at the sides: tall cylinders of fine strands
    for cx, r in ((0.075, 0.11), (0.925, 0.11)):
        dxr = (u - cx) * W / H / (r * W / H * 9 / 16 * 1.6)
        inside = np.abs(dxr) < 1
        shade = np.sqrt(np.clip(1 - dxr ** 2, 0, 1))
        strands = 0.6 + 0.4 * np.sin(dxr * 80 + hs.fbm(u * 40, v * 2, 1.0, 17) * 6)
        top, bot = 0.06, 0.92
        span = (v > top) & (v < bot) & inside
        bc = (shade * strands)[..., None] * np.array([0.10, 0.45, 0.85], F32) + (shade ** 8)[..., None] * 0.35
        img = np.where(span[..., None], bc, img)
        # the roller's axle cap
        cap = (np.abs(v - top) < 0.012) & (np.abs(u - cx) < r * 0.6 * 9 / 16 * 1.6)
        img = np.where(cap[..., None], np.array([0.5, 0.52, 0.56], F32), img)
    # spray mist from the top and drifting droplets
    mist = np.clip(hs.fbm(u * 6, v * 3, 1.0, 23) * 0.8 + 0.2, 0, 1) * np.exp(-((v - 0.08) / 0.30) ** 2)
    img += (mist * 0.10)[..., None] * np.array([0.6, 0.85, 1.0], F32)
    lay, dr, ss = _overlay(W, H)
    rng = np.random.default_rng(9)
    for k in range(520):   # droplets: short streaks
        px, py = rng.random() * W * ss, rng.random() * H * 0.7 * ss
        ln = rng.uniform(6, 22) * ss * H / 1440
        a = int(rng.uniform(40, 120))
        dr.line([(px, py), (px - ln * 0.12, py + ln)], fill=(200, 235, 255, a), width=max(1, int(ss * H / 1440)))
    for k in range(90):   # soap bubbles, low and at the sides
        side = rng.random() < 0.5
        px = (rng.uniform(0.0, 0.24) if side else rng.uniform(0.76, 1.0)) * W * ss
        py = rng.uniform(0.45, 1.0) * H * ss
        rr_ = rng.uniform(6, 34) * ss * H / 1440
        dr.ellipse([px - rr_, py - rr_, px + rr_, py + rr_], fill=(220, 240, 255, 26), outline=(230, 245, 255, 140),
                   width=max(1, int(1.5 * ss * H / 1440)))
        dr.ellipse([px - rr_ * 0.55, py - rr_ * 0.6, px - rr_ * 0.2, py - rr_ * 0.25], fill=(255, 255, 255, 170))
    img = _over(img, lay, ss)
    rr = np.hypot((u - 0.5) * 1.4, (v - 0.55) * 1.2)
    img *= (1 - 0.5 * smooth((rr - 0.35) / 0.65))[..., None]
    img = img / (1 + img) * 1.35
    img += np.random.default_rng(8).standard_normal((H, W, 1)).astype(F32) * 0.004
    return np.clip(img, 0, 1) ** (1 / 1.1)


def dealer(W, H):
    """A car dealer's showroom at night: tall glass panes across the back
    with the city's lights out of focus behind them, a white gloss floor
    mirroring the panes and the ceiling's rows of downlights, a warm stripe
    along the sill."""
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    u = (xs + 0.5) / W
    v = (ys + 0.5) / H
    hz = 0.60                       # floor line
    top = 0.16                      # ceiling line at the back
    img = np.zeros((H, W, 3), F32)
    rng = np.random.default_rng(31)
    # the city behind the glass: a night gradient, skyline blocks, bokeh lights
    sky = np.array([0.02, 0.03, 0.07], F32) + (v / hz)[..., None] * np.array([0.06, 0.05, 0.08], F32)
    city = sky.copy()
    lay, dr, ss = _overlay(W, H)
    x = 0.0
    while x < 1.0:   # blocks, darker than the sky, lit windows
        bw = rng.uniform(0.03, 0.09)
        bh = rng.uniform(0.10, 0.36)
        y0 = hz - bh
        dr.rectangle([x * W * ss, y0 * H * ss, (x + bw) * W * ss, hz * H * ss], fill=(6, 8, 14, 255))
        for k in range(int(bw * 140 * bh)):
            if rng.random() < 0.45:
                wx = x + rng.uniform(0.005, bw - 0.008)
                wy = y0 + rng.uniform(0.01, bh - 0.01)
                c = (255, 214, 150) if rng.random() < 0.7 else (170, 210, 255)
                dr.rectangle([wx * W * ss, wy * H * ss, (wx + 0.004) * W * ss, (wy + 0.006) * H * ss], fill=c + (int(rng.uniform(60, 160)),))
        x += bw + rng.uniform(0.0, 0.02)
    city = _over(city, lay, ss)
    # out of focus: blur the city, then add bokeh discs
    from PIL import ImageFilter
    cim = Image.fromarray((np.clip(city, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(H / 160))
    city = np.asarray(cim).astype(F32) / 255
    lay, dr, ss = _overlay(W, H)
    for k in range(150):
        bx, by = rng.random() * W * ss, rng.uniform(top + 0.14, hz + 0.02) * H * ss
        r = rng.uniform(4, 20) * ss * H / 1440
        c = [(255, 190, 110), (255, 150, 70), (150, 200, 255), (255, 240, 220)][rng.integers(0, 4)]
        dr.ellipse([bx - r, by - r, bx + r, by + r], fill=c + (int(rng.uniform(18, 60)),))
    # street below: two rows of car lights streaking past
    for row, col in ((hz - 0.035, (255, 60, 40)), (hz - 0.02, (255, 236, 200))):
        for k in range(30):
            sx = rng.random() * W * ss
            ln = rng.uniform(40, 160) * ss * H / 1440
            dr.line([(sx, row * H * ss), (sx + ln, row * H * ss)], fill=col + (90,), width=max(1, int(3 * ss * H / 1440)))
    city = _over(city, lay, ss)
    cim = Image.fromarray((np.clip(city, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(H / 500))
    city = np.asarray(cim).astype(F32) / 255
    back = (v >= top) & (v < hz)
    img = np.where(back[..., None], city * 0.9, img)
    # mullions: dark vertical frames between the glass panes, a reflection sheen on the glass
    pane = 0.125
    fx = np.mod(u + 0.03, pane) / pane
    mull = (fx < 0.035) | (fx > 0.965)
    sheen = 0.05 * smooth(1 - np.abs(fx - 0.35) / 0.25) * (1 - (v - top) / (hz - top))
    img = np.where((back & ~mull)[..., None], img + sheen[..., None] * np.array([0.7, 0.8, 1.0], F32), img)
    img = np.where((back & mull)[..., None], np.array([0.035, 0.036, 0.04], F32), img)
    # the sill: a warm light line, then the floor
    sill = np.exp(-((v - hz) / 0.004) ** 2)[..., None] * np.array([1.2, 0.62, 0.18], F32)
    # ceiling: dark, rows of round downlights in perspective
    ceil = v < top
    zc = (top + 0.02) / np.maximum(top + 0.02 - v, 1e-3)    # depth growing toward the back line
    cx_ = (u - 0.5) * zc
    cc = np.array([0.03, 0.03, 0.035], F32) * (0.6 + 0.4 * (v / top))[..., None]
    lx = np.mod(cx_ * 2.2 + 0.5, 1.0) - 0.5
    lz = np.mod(zc * 1.4, 1.0) - 0.5
    dl = np.exp(-(lx ** 2 + lz ** 2) / (2 * 0.06 ** 2))
    cc = cc + (dl * 2.5)[..., None] * np.array([1.0, 0.9, 0.78], F32)
    img = np.where(ceil[..., None], cc, img)
    # floor: white gloss tiles in perspective, mirroring the glass wall (blurred) and pools under the downlights
    fl = v >= hz
    zf = 1.0 / np.maximum(v - hz, 1e-3) * 0.05
    xf = (u - 0.5) * zf
    tx_ = np.mod(xf * 3.0, 1.0)
    tz_ = np.mod(zf * 2.0, 1.0)
    seam = (tx_ < 0.02) | (tz_ < 0.03)
    base = np.where(seam[..., None] & (v > hz + 0.03)[..., None], np.array([0.13, 0.13, 0.14], F32), np.array([0.16, 0.16, 0.17], F32))
    mv = np.clip(hz - (v - hz) * 1.0, 0, 1)                 # mirrored row
    mi = np.clip((mv * H).astype(int), 0, H - 1)
    refl = img[mi, np.arange(W)[None, :].repeat(H, 0)]
    rim = Image.fromarray((np.clip(refl, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(H / 110))
    refl = np.asarray(rim).astype(F32) / 255
    fade = np.exp(-(v - hz) * 3.0)[..., None]
    pool = np.exp(-((u - 0.5) / 0.30) ** 2 - ((v - 0.86) / 0.12) ** 2)[..., None] * np.array([0.22, 0.20, 0.17], F32)
    floor = base * 0.55 + refl * (0.55 * fade + 0.12) + pool
    img = np.where(fl[..., None], floor, img)
    img = img + sill
    # a vignette and a little grain
    rr = np.hypot((u - 0.5) * 1.3, (v - 0.55) * 1.2)
    img *= (1 - 0.55 * smooth((rr - 0.3) / 0.7))[..., None]
    img = img / (1 + img) * 1.4
    img += np.random.default_rng(5).standard_normal((H, W, 1)).astype(F32) * 0.004
    return np.clip(img, 0, 1) ** (1 / 1.1)


def workshop(W, H):
    """A tuning shop's workshop at night: a ribbed metal back wall with a
    pegboard of tool silhouettes, a workbench strip light, lamps hanging on
    long cords throwing pools of light on a grey epoxy floor with a yellow
    safety line."""
    from PIL import ImageFilter
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    u = (xs + 0.5) / W
    v = (ys + 0.5) / H
    hz = 0.62
    img = np.zeros((H, W, 3), F32)
    # back wall: vertical ribs, darker at the top
    rib = 0.5 + 0.5 * np.cos(u * W / H * 2 * math.pi * 14)
    wall = (0.030 + 0.018 * rib) * (0.45 + 0.75 * (v / hz))
    wcol = wall[..., None] * np.array([0.82, 0.88, 1.0], F32)
    img = np.where((v < hz)[..., None], wcol, img)
    # the pegboard: a wide panel with a hole grid
    pb = (u > 0.18) & (u < 0.82) & (v > 0.20) & (v < 0.50)
    hx = np.mod(u * W / H * 60, 1.0)
    hy = np.mod(v * 60, 1.0)
    hole = ((hx - 0.5) ** 2 + (hy - 0.5) ** 2) < 0.04
    board = np.where(hole[..., None], np.array([0.01, 0.01, 0.012], F32), np.array([0.075, 0.062, 0.05], F32))
    img = np.where(pb[..., None], board, img)
    lay, dr, ss = _overlay(W, H)
    rng = np.random.default_rng(12)

    def P(x, y):
        return (x * W * ss, y * H * ss)
    col = (18, 20, 26, 255)
    x = 0.2
    while x < 0.8:   # tools hung on the board: spanners, a hammer, screwdrivers, sockets
        k = rng.integers(0, 4)
        if k == 0:     # spanner
            dr.line([P(x, 0.25), P(x, 0.42)], fill=col, width=int(H * ss * 0.009))
            dr.ellipse([*P(x - 0.008, 0.235), *P(x + 0.008, 0.262)], fill=col)
            dr.ellipse([*P(x - 0.006, 0.41), *P(x + 0.006, 0.432)], fill=col)
        elif k == 1:   # hammer
            dr.line([P(x, 0.25), P(x, 0.44)], fill=col, width=int(H * ss * 0.008))
            dr.rectangle([*P(x - 0.016, 0.24), *P(x + 0.016, 0.265)], fill=col)
        elif k == 2:   # screwdrivers
            for d in (0, 0.012, 0.024):
                dr.rectangle([*P(x + d - 0.003, 0.25), *P(x + d + 0.003, 0.31)], fill=col)
                dr.line([P(x + d, 0.31), P(x + d, 0.40)], fill=col, width=max(1, int(H * ss * 0.003)))
        else:          # sockets on a rail
            dr.rectangle([*P(x - 0.01, 0.30), *P(x + 0.05, 0.305)], fill=col)
            for d in range(5):
                r = 0.004 + d * 0.0012
                dr.rectangle([*P(x + d * 0.012 - r * 0.6, 0.305), *P(x + d * 0.012 + r * 0.6, 0.305 + r * 3)], fill=col)
        x += rng.uniform(0.045, 0.075)
    img = _over(img, lay, ss)
    # the bench: a counter top and its strip light under the board
    bench = (u > 0.12) & (u < 0.88) & (v > 0.52) & (v < 0.62)
    img = np.where(bench[..., None], np.array([0.03, 0.03, 0.035], F32) * (1 + 2 * (v - 0.52) / 0.1)[..., None], img)
    strip = np.exp(-((v - 0.515) / 0.004) ** 2) * smooth((u - 0.13) / 0.01) * smooth((0.87 - u) / 0.01)
    img += strip[..., None] * np.array([1.4, 1.2, 0.9], F32)
    glow = np.exp(-((v - 0.48) / 0.05) ** 2) * smooth((u - 0.13) / 0.05) * smooth((0.87 - u) / 0.05) * (v < 0.515)
    img += (glow * 0.10)[..., None] * np.array([1.0, 0.9, 0.7], F32)
    # floor: grey epoxy in perspective, a yellow safety line, light pools under the lamps
    fl = v >= hz
    zf = 1.0 / np.maximum(v - hz, 1e-3) * 0.05
    xf = (u - 0.5) * zf
    base = 0.075 + 0.02 * hs.fbm(xf * 2, zf * 2, 1.0, 4)
    floor = base[..., None] * np.array([0.9, 0.92, 0.95], F32)
    line = np.abs(zf - 0.35) < 0.012
    floor = np.where(line[..., None], np.array([0.55, 0.42, 0.05], F32) * (0.3 + 0.7 * np.exp(-(v - hz) * 2))[..., None], floor)
    lamps = (0.22, 0.5, 0.78)
    for lx in lamps:
        pool = np.exp(-((u - lx) / 0.13) ** 2 - ((v - 0.80) / 0.09) ** 2)
        floor += (pool * 0.30)[..., None] * np.array([1.0, 0.85, 0.62], F32)
    # the bench's reflection on the floor
    refl = np.exp(-((v - (hz + (hz - 0.515))) / 0.02) ** 2) * smooth((u - 0.13) / 0.01) * smooth((0.87 - u) / 0.01)
    floor += (refl * 0.25)[..., None] * np.array([1.0, 0.9, 0.7], F32)
    img = np.where(fl[..., None], floor, img)
    # hanging lamps: cords, shades, light cones in the haze
    lay, dr, ss = _overlay(W, H)
    for lx in lamps:
        dr.line([P(lx, 0.0), P(lx, 0.09)], fill=(10, 10, 12, 255), width=max(1, int(H * ss * 0.002)))
        dr.polygon([P(lx - 0.035, 0.125), P(lx - 0.012, 0.09), P(lx + 0.012, 0.09), P(lx + 0.035, 0.125)], fill=(30, 32, 38, 255))
        dr.ellipse([*P(lx - 0.03, 0.118), *P(lx + 0.03, 0.132)], fill=(255, 236, 200, 255))
    img = _over(img, lay, ss)
    cone = np.zeros((H, W), F32)
    for lx in lamps:
        dv = np.clip(v - 0.125, 0, None)
        half = 0.03 + dv * 0.32
        cone += np.exp(-((u - lx) / np.maximum(half, 1e-3)) ** 2 * 2) * (v > 0.125) * np.exp(-dv * 1.6)
    img += (cone * 0.055)[..., None] * np.array([1.0, 0.88, 0.66], F32)
    rr = np.hypot((u - 0.5) * 1.3, (v - 0.55) * 1.2)
    img *= (1 - 0.55 * smooth((rr - 0.3) / 0.7))[..., None]
    img = img / (1 + img) * 1.4
    img += np.random.default_rng(6).standard_normal((H, W, 1)).astype(F32) * 0.004
    return np.clip(img, 0, 1) ** (1 / 1.1)


def home_garage(W, H):
    """My Home: a private garage at night. A roll-up door half open onto a
    blue dusk street (a lamp post, the house opposite), a warm strip light
    under the ceiling, shelving and a workbench in silhouette, a sealed
    concrete floor with the light pooling on it."""
    from PIL import ImageFilter
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    u = (xs + 0.5) / W
    v = (ys + 0.5) / H
    hz = 0.63
    img = np.zeros((H, W, 3), F32)
    # back wall: painted block work, warm under the strip light
    bx = np.mod(u * W / H * 9, 1.0)
    by = np.mod(v * 18 + np.floor(u * W / H * 9) * 0.5, 1.0)
    joint = (bx < 0.02) | (by < 0.04)
    wall = (0.07 + 0.05 * (1 - v / hz)) * np.where(joint, 0.78, 1.0)
    img = np.where((v < hz)[..., None], wall[..., None] * np.array([0.95, 0.88, 0.78], F32), img)
    # the door opening: dusk outside, the door's slats rolled up to 40 %
    d0, d1, dt = 0.30, 0.70, 0.30
    door = (u > d0) & (u < d1) & (v > dt) & (v < hz)
    t = np.clip((v - dt) / (hz - dt), 0, 1)
    dusk = np.array([0.10, 0.16, 0.34], F32) * (1 - t)[..., None] + np.array([0.30, 0.22, 0.30], F32) * t[..., None]
    outside = dusk.copy()
    lay, dr, ss = _overlay(W, H)

    def P(x, y):
        return (x * W * ss, y * H * ss)
    dr.polygon([P(0.26, 0.56), P(0.40, 0.47), P(0.52, 0.47), P(0.66, 0.56)], fill=(12, 12, 20, 255))   # the house opposite
    dr.rectangle([*P(0.44, 0.495), *P(0.47, 0.53)], fill=(255, 200, 120, 200))
    dr.rectangle([*P(0.36, 0.52), *P(0.39, 0.55)], fill=(255, 190, 110, 150))
    dr.rectangle([*P(0.59, 0.425), *P(0.596, 0.60)], fill=(10, 10, 14, 255))                            # lamp post
    dr.ellipse([*P(0.583, 0.417), *P(0.603, 0.432)], fill=(255, 226, 170, 255))
    dr.rectangle([*P(0.30, 0.585), *P(0.70, 0.63)], fill=(20, 20, 26, 255))                             # the drive
    outside = _over(outside, lay, ss)
    halo = np.exp(-(((u - 0.593) * W / H) ** 2 + (v - 0.425) ** 2) / 0.0015)[..., None] * np.array([0.9, 0.7, 0.4], F32)
    outside = outside + halo * 0.6
    img = np.where(door[..., None], outside, img)
    slat = (u > d0) & (u < d1) & (v > dt - 0.13) & (v <= dt)
    sl = 0.10 + 0.04 * (np.mod(v * 120, 1.0) > 0.15)
    img = np.where(slat[..., None], (sl * (0.9 + 0.2 * (v - dt + 0.13) / 0.13))[..., None] * np.array([0.78, 0.8, 0.85], F32), img)
    frame = ((np.abs(u - d0) < 0.006) | (np.abs(u - d1) < 0.006)) & (v > dt - 0.13) & (v < hz)
    img = np.where(frame[..., None], np.array([0.02, 0.02, 0.025], F32), img)
    # shelving at the left, a bench and a tool chest at the right (silhouettes)
    lay, dr, ss = _overlay(W, H)
    sc = (16, 14, 14, 255)
    for k in range(4):
        y = 0.30 + k * 0.085
        dr.rectangle([*P(0.04, y), *P(0.22, y + 0.008)], fill=sc)
        x = 0.05
        rng = np.random.default_rng(40 + k)
        while x < 0.20:   # boxes, cans, a spare wheel
            w = rng.uniform(0.012, 0.035)
            h = rng.uniform(0.025, 0.065)
            if rng.random() < 0.25:
                dr.ellipse([*P(x, y - h * 1.0), *P(x + h * H / W * 1.0, y)], fill=(10, 10, 10, 255))
            else:
                dr.rectangle([*P(x, y - h), *P(x + w, y)], fill=(28 + int(rng.uniform(0, 20)), 24, 22, 255))
            x += w + rng.uniform(0.004, 0.012)
    dr.rectangle([*P(0.045, 0.27), *P(0.05, hz)], fill=sc)
    dr.rectangle([*P(0.215, 0.27), *P(0.22, hz)], fill=sc)
    dr.rectangle([*P(0.76, 0.50), *P(0.95, 0.515)], fill=sc)          # bench
    dr.rectangle([*P(0.77, 0.515), *P(0.775, hz)], fill=sc)
    dr.rectangle([*P(0.935, 0.515), *P(0.94, hz)], fill=sc)
    dr.rectangle([*P(0.80, 0.53), *P(0.86, hz)], fill=(80, 16, 14, 255))   # a red tool chest
    for k in range(4):
        dr.rectangle([*P(0.805, 0.54 + k * 0.022), *P(0.855, 0.542 + k * 0.022)], fill=(150, 150, 150, 255))
    dr.rectangle([*P(0.79, 0.34), *P(0.93, 0.48)], fill=(40, 32, 22, 255))   # a pegboard and a framed poster
    dr.rectangle([*P(0.25, 0.10), *P(0.75, 0.115)], fill=(30, 28, 26, 255))
    img = _over(img, lay, ss)
    # the strip light along the ceiling, its glow down the wall
    strip = np.exp(-((v - 0.118) / 0.004) ** 2) * smooth((u - 0.26) / 0.01) * smooth((0.74 - u) / 0.01)
    img += strip[..., None] * np.array([1.6, 1.4, 1.0], F32)
    glow = np.exp(-((u - 0.5) / 0.35) ** 2) * np.exp(-np.clip(v - 0.12, 0, None) * 3.0) * (v < hz)
    img += (glow * 0.10)[..., None] * np.array([1.0, 0.85, 0.6], F32)
    # floor: sealed concrete, light pool, the door's light reflected
    fl = v >= hz
    zf = 1.0 / np.maximum(v - hz, 1e-3) * 0.05
    xf = (u - 0.5) * zf
    n = hs.fbm(xf * 3, zf * 3, 1.0, 5)
    floor = (0.10 + 0.035 * n)[..., None] * np.array([0.95, 0.93, 0.9], F32)
    seam = np.abs(np.mod(xf * 1.2 + 0.5, 1.0) - 0.5) > 0.495
    floor = np.where((seam & (v > hz + 0.02))[..., None], floor * 0.6, floor)
    pool = np.exp(-((u - 0.5) / 0.32) ** 2 - ((v - 0.84) / 0.12) ** 2)[..., None] * np.array([0.26, 0.21, 0.15], F32)
    mv = np.clip(hz - (v - hz) * 1.3, 0, 1)
    mi = np.clip((mv * H).astype(int), 0, H - 1)
    refl = img[mi, np.arange(W)[None, :].repeat(H, 0)]
    rim = Image.fromarray((np.clip(refl, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(H / 90))
    refl = np.asarray(rim).astype(F32) / 255
    floor = floor + pool + refl * 0.35 * np.exp(-(v - hz) * 4.0)[..., None]
    img = np.where(fl[..., None], floor, img)
    rr = np.hypot((u - 0.5) * 1.3, (v - 0.55) * 1.2)
    img *= (1 - 0.55 * smooth((rr - 0.3) / 0.7))[..., None]
    img = img / (1 + img) * 1.4
    img += np.random.default_rng(8).standard_normal((H, W, 1)).astype(F32) * 0.004
    return np.clip(img, 0, 1) ** (1 / 1.1)


def race_night(W, H):
    """The race screens: a circuit's start straight under floodlights. A
    grandstand on the left with its roof and the crowd's specks, the pit
    building opposite, a start gantry across the track with its lights and
    a chequered band, grid boxes painted on the asphalt, haze in the beams."""
    hz = 0.47
    u, v, below, z, x, proj = _ground(W, H, hz, cam=1.4)
    img = np.zeros((H, W, 3), F32)
    t = np.clip((hz - v) / hz, 0, 1)[..., None]
    sky = np.array([0.06, 0.07, 0.13], F32) * (1 - t) + np.array([0.01, 0.012, 0.03], F32) * t
    img[:] = sky
    # asphalt with grid boxes, kerbs at the edges, run-off beyond
    n = np.asarray(hs.fbm(x * 0.4, z * 0.4, 1.0, 9), F32)
    road = np.abs(x) < 7.5
    asph = (0.07 + 0.025 * n)[..., None] * np.array([1.0, 1.0, 1.06], F32)
    grass = (0.03 + 0.02 * n)[..., None] * np.array([0.5, 0.7, 0.4], F32)
    ground = np.where(road[..., None], asph, grass)
    kerb = (np.abs(np.abs(x) - 7.8) < 0.35) & (z < 400)
    kc = np.where((np.mod(z, 4.0) < 2.0)[..., None], np.array([0.6, 0.08, 0.06], F32), np.array([0.7, 0.7, 0.7], F32))
    ground = np.where(kerb[..., None], kc, ground)
    lines = (np.abs(np.abs(x) - 7.2) < 0.12)
    for gz in np.arange(10.0, 80.0, 8.0):   # grid boxes, staggered
        for side in (-1, 1):
            zz = gz + (4.0 if side > 0 else 0.0)
            cx = side * 3.4
            box = ((np.abs(z - zz) < 0.15) & (np.abs(x - cx) < 1.6)) | ((np.abs(np.abs(x - cx) - 1.6) < 0.1) & (z > zz) & (z < zz + 1.6))
            lines |= box
    start = (np.abs(z - 9.0) < 0.5) & road
    chq = start & (np.mod(np.floor(x / 0.5) + np.floor((z - 8.5) / 0.5), 2) == 0)
    ground = np.where(lines[..., None], np.array([0.62, 0.62, 0.6], F32), ground)
    ground = np.where(start[..., None], np.where(chq[..., None], np.array([0.7, 0.7, 0.7], F32), np.array([0.03, 0.03, 0.03], F32)), ground)
    # floodlight pools down the straight
    pool = np.exp(-((x - 0) / 9.0) ** 2) * (0.5 + 0.5 * np.cos(z * 2 * math.pi / 30.0)) * np.exp(-z / 220.0)
    ground = ground * (1.0 + 2.2 * pool[..., None]) + pool[..., None] * np.array([0.03, 0.03, 0.025], F32)
    fog = np.clip(1 - np.exp(-z / 320), 0, 1)[..., None] * 0.8
    ground = ground * (1 - fog) + sky * fog
    img = np.where(below[..., None], ground, img)
    lay, dr, ss = _overlay(W, H)
    rng = np.random.default_rng(21)
    hy = hz * H * ss

    def S(wx, wz, wy=0.0):
        px, py = proj(wx, wz, wy)
        return (px * ss, py * ss)
    # grandstand (left), pit building (right), both receding to the horizon
    for wz0, wz1 in ((12.0, 400.0),):
        stand = [S(-13, wz0, 0), S(-13, wz1, 0), S(-13, wz1, 9), S(-26, wz0, 14)]
        dr.polygon(stand, fill=(34, 37, 50, 255))
        roof = [S(-26, wz0, 14), S(-13, wz1, 9), S(-13, wz1, 10.5), S(-28, wz0, 17)]
        dr.polygon(roof, fill=(48, 52, 64, 255))
        pit = [S(12, wz0, 0), S(12, wz1, 0), S(12, wz1, 4.5), S(12, wz0, 6)]
        dr.polygon(pit, fill=(40, 44, 54, 255))
        win = [S(12, wz0, 3.4), S(12, wz1, 2.8), S(12, wz1, 3.6), S(12, wz0, 4.6)]
        dr.polygon(win, fill=(150, 120, 70, 255))
    for k in range(2600):   # the crowd
        wz = 12 + (rng.random() ** 1.6) * 300
        wy = rng.uniform(1.0, 8.0) * (1 - wz / 500) + 1.5
        wx = -13 - (wy - 0) * 1.0
        px, py = S(wx, wz, wy)
        s = max(1.5, 3.0 * ss * H / 1440 * 30 / wz)
        c = tuple(int(v_) for v_ in rng.integers(50, 210, 3))
        dr.rectangle([px, py, px + s, py + s], fill=c + (220,))
    # floodlight towers both sides
    tops = []
    for side in (-1, 1):
        for wz in (20.0, 50.0, 80.0, 120.0, 170.0, 240.0):
            wx = side * 30.0
            b = S(wx, wz, 0)
            tp = S(wx, wz, 30)
            dr.line([b, tp], fill=(30, 32, 40, 255), width=max(1, int(ss * 0.5 * 30 / wz * H / 1440 * 6)))
            tops.append((tp, wz))
    # start gantry across the track: a beam with a chequered band and five red lights
    gz = 30.0
    l0, r0 = S(-9, gz, 0), S(9, gz, 0)
    l1, r1 = S(-9, gz, 7.5), S(9, gz, 7.5)
    bw = max(2, int((l0[1] - l1[1]) * 0.05))
    dr.line([l0, l1], fill=(26, 28, 34, 255), width=bw)
    dr.line([r0, r1], fill=(26, 28, 34, 255), width=bw)
    b0, b1 = S(-9, gz, 6.0), S(9, gz, 7.6)
    dr.rectangle([b0[0], b1[1], b1[0], b0[1]], fill=(20, 22, 28, 255))
    cells = 24
    cw = (b1[0] - b0[0]) / cells
    ch = (b0[1] - b1[1]) / 4
    for i in range(cells):
        for j in range(2):
            if (i + j) % 2 == 0:
                dr.rectangle([b0[0] + i * cw, b1[1] + j * ch, b0[0] + (i + 1) * cw, b1[1] + (j + 1) * ch], fill=(220, 220, 220, 255))
    for i in range(5):
        cx = b0[0] + (b1[0] - b0[0]) * (0.3 + 0.1 * i)
        cy = b1[1] + ch * 3
        r = ch * 0.6
        dr.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(255, 40, 30, 255))
    img = _over(img, lay, ss)
    # lamp glare and beams in the haze
    glare = np.zeros((H, W), F32)
    for (px, py), wz in tops:
        gx, gy = px / ss / W, py / ss / H
        k = 30.0 / wz
        glare += np.exp(-(((u - gx) * W / H) ** 2 + (v - gy) ** 2) / (0.00012 * k + 0.00002)) * 2.0
        glare += np.exp(-(((u - gx) * W / H) ** 2 + (v - gy) ** 2) / (0.004 * k)) * 0.12
    for i in range(5):
        gx = (b0[0] + (b1[0] - b0[0]) * (0.3 + 0.1 * i)) / ss / W
        gy = (b1[1] + ch * 3) / ss / H
        glare += np.exp(-(((u - gx) * W / H) ** 2 + (v - gy) ** 2) / 0.0004) * 0.35
    img += glare[..., None] * np.array([1.0, 0.95, 0.85], F32)
    red = np.exp(-(((u - 0.5) * W / H / 0.08) ** 2 + ((v - (b1[1] + ch * 3) / ss / H) / 0.02) ** 2))
    img += (red * 0.10)[..., None] * np.array([1.0, 0.15, 0.1], F32)
    rr = np.hypot((u - 0.5) * 1.3, (v - 0.55) * 1.2)
    img *= (1 - 0.5 * smooth((rr - 0.35) / 0.65))[..., None]
    img = img / (1 + img * 0.7) * 1.3
    img += np.random.default_rng(9).standard_normal((H, W, 1)).astype(F32) * 0.004
    return np.clip(img, 0, 1) ** (1 / 1.15)


# ------------------------------------------------------------------ main


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out')
    ap.add_argument('--only')
    ap.add_argument('--size', default='2560x1440')
    a = ap.parse_args()
    W, H = map(int, a.size.split('x'))
    os.makedirs(a.out, exist_ok=True)
    names = a.only.split(',') if a.only else ['fe_garage', 'fe_course', 'fe_menu', 'fe_loading', 'gt_town', 'fe_licence',
                                              'fe_test', 'fe_wash', 'fe_dealer', 'fe_workshop', 'fe_home', 'fe_race']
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
        elif n == 'gt_town':
            img = town(H * 4 // 3, H)   # 4:3, the game's map space
        elif n == 'fe_licence':
            img = licence(W, H)
        elif n == 'fe_test':
            img = test_straight(W, H)
        elif n == 'fe_wash':
            img = car_wash(W, H)
        elif n == 'fe_dealer':
            img = dealer(W, H)
        elif n == 'fe_workshop':
            img = workshop(W, H)
        elif n == 'fe_home':
            img = home_garage(W, H)
        elif n == 'fe_race':
            img = race_night(W, H)
        else:
            print('unknown', n)
            continue
        save(img, a.out, n)
        print('%s: %.1fs' % (n, time.time() - t0))


if __name__ == '__main__':
    main()
