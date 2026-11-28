"""City skyline for an HD race sky (tools/hd_sky.py 'skyline' entry).

High Speed Ring gets a city on its horizon in place of the game's ring of
distant hills (the runtime drops the ring when hd/noring_<course>.png exists):
a hazy sprawl of low blocks all the way round, a dense cluster of high-rises
on the side the start line faces, and a red-and-white lattice tower (333 m,
two observation decks, banded in international orange and white) standing
just right of straight ahead from the grid.

Everything is drawn in panorama space (azimuth across, elevation down, same
mapping as hd_sky.py), supersampled, then laid over the sky with aerial
perspective: the farther a layer, the more it fades into the horizon colour.

    layer = skyline(cfg, W, H, el_min)   # float RGBA, straight alpha, sRGB 0..1
"""
import math

import numpy as np
from PIL import Image, ImageDraw

SS = 3   # supersampling
TINTS = [np.array(t, np.float32) for t in ((0.35, 0.47, 0.60), (0.55, 0.58, 0.62), (0.70, 0.66, 0.58),
                                           (0.42, 0.52, 0.58), (0.80, 0.80, 0.78), (0.30, 0.38, 0.48))]


def _hex(s):
    return np.array([int(s[i:i + 2], 16) for i in (0, 2, 4)], np.float32) / 255.0


class Canvas:
    """RGBA drawing in panorama coordinates over the elevation band el0..el1."""

    def __init__(self, W, H, el_min, el0, el1):
        self.W, self.H, self.el_min = W, H, el_min
        self.y0 = int(math.floor((90.0 - el1) / (90.0 - el_min) * H))
        self.y1 = int(math.ceil((90.0 - el0) / (90.0 - el_min) * H))
        self.img = Image.new('RGBA', (W * SS, (self.y1 - self.y0) * SS), (0, 0, 0, 0))
        self.d = ImageDraw.Draw(self.img)

    def x(self, az):
        return ((az / 360.0 + 0.5) * self.W) * SS

    def y(self, el):
        return ((90.0 - el) / (90.0 - self.el_min) * self.H - self.y0) * SS

    def poly(self, pts, rgba):
        """pts: (az, el) pairs; drawn again one panorama width to each side for the wrap."""
        for shift in (-360.0, 0.0, 360.0):
            xy = [(self.x(a + shift), self.y(e)) for a, e in pts]
            if max(p[0] for p in xy) < 0 or min(p[0] for p in xy) > self.W * SS:
                continue
            self.d.polygon(xy, fill=rgba)

    def rect(self, a0, a1, e0, e1, rgba):
        self.poly([(a0, e0), (a1, e0), (a1, e1), (a0, e1)], rgba)

    def result(self):
        im = self.img.resize((self.W, self.y1 - self.y0), Image.LANCZOS)
        return np.asarray(im, np.float32) / 255.0


def _mix(c, haze, k):
    return tuple(int(round(255 * (c[i] * (1 - k) + haze[i] * k))) for i in range(3))


def _blocks(cv, rng, a0, a1, hmin, hmax, wmin, wmax, base, col, haze, k, density=1.0, windows=False):
    """A row of building silhouettes between azimuths a0..a1 (degrees)."""
    a = a0
    while a < a1:
        w = rng.uniform(wmin, wmax)
        if rng.random() < density:
            tall = rng.random() < 0.12 and w > (wmin + wmax) * 0.45   # only wide blocks stand out
            h = base + rng.uniform(hmin, hmax) * (1.45 if tall else 1.0)
            # glass blues, greys and the odd warm stone facade
            tint = TINTS[int(rng.integers(len(TINTS)))]
            c = tuple(np.clip(np.array(col) * 0.75 + tint * 0.25 + rng.uniform(-0.05, 0.05), 0, 1))
            cv.rect(a, a + w, base - 0.5, h, _mix(c, haze, k) + (255,))
            # a lighter sunlit face on part of the wider ones
            if w > (wmin + wmax) * 0.5:
                f = rng.uniform(0.25, 0.45)
                cv.rect(a, a + w * f, base - 0.5, h, _mix(np.clip(np.array(c) + 0.07, 0, 1), haze, k) + (255,))
            if rng.random() < 0.25:   # rooftop plant / crown
                cw = w * rng.uniform(0.3, 0.6)
                ca = a + (w - cw) * rng.uniform(0, 1)
                cv.rect(ca, ca + cw, h - 0.05, h + rng.uniform(0.08, 0.25), _mix(c, haze, k) + (255,))
            if windows and w > 0.12:
                rows = int((h - base) / 0.11)
                for r in range(rows):
                    if rng.random() < 0.55:
                        e = base + 0.06 + r * 0.11
                        cv.rect(a + w * 0.08, a + w * 0.92, e, e + 0.035,
                                _mix(np.clip(np.array(c) + 0.10, 0, 1), haze, k) + (255,))
        a += w + rng.uniform(0.0, wmax * 0.35)


def _tower(cv, az, h_el, base_el, haze, k):
    """Lattice tower: four legs splaying out, two decks, banded orange / white, antenna."""
    orange, white = _hex('e8521e'), _hex('f2f2ee')
    dark = _hex('8a2c10')
    H = h_el - base_el                     # whole height incl. antenna (333 m)
    def el(m):                             # metres -> elevation
        return base_el + H * m / 333.0
    def half(m):                           # half width (degrees) of the lattice at height m
        # wide splayed base (~80 m), narrowing fast, then a slim mast
        w0 = H * 58.0 / 333.0
        t = m / 250.0
        return w0 * (0.10 + 0.90 * (1 - t) ** 2.2) if m < 250 else w0 * 0.10 * max(0.25, (333 - m) / 83.0)
    # banded body, 0..250 m, bands of decreasing height
    bands = [0, 30, 55, 80, 105, 125, 150, 175, 195, 215, 235, 250, 265, 280, 295, 310]
    for i in range(len(bands) - 1):
        m0, m1 = bands[i], bands[i + 1]
        c = orange if i % 2 == 0 else white
        if i == 0:   # the four legs (two in silhouette) with the arch between them
            for s in (-1, 1):
                cv.poly([(az + s * half(m0), el(m0)), (az + s * half(m0) * 0.55, el(m0)),
                         (az + s * half(m1) * 0.35, el(m1)), (az + s * half(m1), el(m1))], _mix(c, haze, k) + (255,))
            continue
        cv.poly([(az - half(m0), el(m0)), (az + half(m0), el(m0)), (az + half(m1), el(m1)), (az - half(m1), el(m1))],
                _mix(c, haze, k) + (255,))
    # lattice: thin darker diagonals over the orange bands for texture
    for m in range(0, 240, 12):
        m2 = m + 12
        for s in (-1, 1):
            x0, x1 = az + s * half(m), az - s * half(m2) * 0.2
            cv.poly([(x0, el(m)), (x0 + s * -0.004 * H, el(m)), (x1, el(m2)), (x1 + s * 0.004 * H, el(m2))],
                    _mix(orange * 0.6 + dark * 0.4, haze, k) + (255,))
    # observation decks: main (150 m, 2 storeys) and special (250 m)
    for m, hw, hh in ((145, 2.1, 16), (248, 1.4, 9)):
        w = half(m) * hw
        cv.rect(az - w, az + w, el(m), el(m + hh), _mix(white, haze, k) + (255,))
        cv.rect(az - w, az + w, el(m + hh * 0.35), el(m + hh * 0.6), _mix(_hex('34414d'), haze, k) + (255,))
    # antenna mast to 333 m, red / white tip
    for m0, m1, c in ((300, 318, white), (318, 333, orange)):
        w = H * 0.9 / 333.0
        cv.rect(az - w, az + w, el(m0), el(m1), _mix(c, haze, k) + (255,))


def skyline(cfg, W, H, el_min):
    """RGBA float layer (H x W x 4, straight alpha) and the row it starts at."""
    sk = cfg['skyline']
    hs = sk.get('height_scale', 1.0)   # building heights x this (the track's stands and walls hide the lowest degrees)
    rng = np.random.default_rng(sk.get('seed', 5))
    haze = _hex(sk.get('haze', 'cfe6f2'))
    face = _hex(sk.get('colour', '6f8494'))
    cv = Canvas(W, H, el_min, -2.0, sk['tower_el'] + 1.0)
    front = sk['front']               # azimuth the start line faces
    tower = front + sk.get('tower_offset', 9.0)
    def around(a0, a1):               # azimuths relative to the front, wrapped
        return front + a0, front + a1
    # far sprawl all round: low, very hazy
    _blocks(cv, rng, -180, 180, 0.4 * hs, 1.3 * hs, 0.15, 0.9, 0.0, face, haze, 0.72, density=0.9)
    # middle distance: taller city on the half the grid looks at
    a0, a1 = around(-85, 85)
    _blocks(cv, rng, a0, a1, 1.0 * hs, 2.6 * hs, 0.3, 1.1, 0.0, face, haze, 0.55, density=0.85)
    # the high-rise cluster either side of the tower
    a0, a1 = around(-28, 40)
    _blocks(cv, rng, a0, a1, 2.0 * hs, 4.4 * hs, 0.4, 1.2, 0.0, _hex('5d7283'), haze, 0.36, density=0.7, windows=True)
    _tower(cv, tower, sk['tower_el'], -0.2, haze, 0.28)
    # nearer low-rise in front of the tower's base and the cluster
    a0, a1 = around(-45, 55)
    _blocks(cv, rng, a0, a1, 0.3 * hs, 1.1 * hs, 0.2, 0.6, -0.3, _hex('66737c'), haze, 0.35, density=0.95, windows=True)
    return cv.result(), cv.y0


def composite(img_u8, cfg, el_min):
    """Lay the skyline over an sRGB uint8 panorama (H x W x 3), in place."""
    H, W, _ = img_u8.shape
    layer, y0 = skyline(cfg, W, H, el_min)
    h = layer.shape[0]
    y1 = min(H, y0 + h)
    region = img_u8[y0:y1].astype(np.float32) / 255.0
    a = layer[:y1 - y0, :, 3:4]
    region = region * (1 - a) + layer[:y1 - y0, :, :3] * a
    img_u8[y0:y1] = np.clip(np.rint(region * 255), 0, 255).astype(np.uint8)
