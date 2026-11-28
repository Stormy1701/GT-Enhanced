"""Rendered scenes for Gran Turismo's HD front end (the Arcade menus'
backdrop), ray-marched with modern lighting (sun and soft shadows, sky light,
distance haze, perspective clouds, bloom, filmic tone curve). The engine is
the one tools/hd_scenes.py in Destruction Derby 2 Enhanced uses for its track
photos; the scene is new, and nothing is taken from the game's pictures.

The layout and mood of every scene follow an HD screenshot of the real track
(road shape, walls, grandstands, rock, buildings, time of day), but nothing
is taken from the screenshots or the game's pixels: terrain, materials and
signs are procedural, and signs carry made-up names.

    py tools/hd_scenes.py <out folder> [--only pine_hills,...] [--size 1024x640]

Rendering runs on all CPU cores (rows are split between processes).
"""
import argparse
import math
import os
import sys
import time
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONTS = os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'Fonts')
F32 = np.float32

# ------------------------------------------------------------------ noise


def _tile_up(base, n):
    g = base.shape[0]
    big = np.tile(base, (3, 3))
    im = Image.fromarray(big.astype(np.float32), 'F').resize((3 * n, 3 * n), Image.BICUBIC)
    return np.asarray(im, np.float32)[n:2 * n, n:2 * n]


def make_noise(n=512, seed=0, octaves=7, gain=0.5):
    rng = np.random.default_rng(seed)
    out = np.zeros((n, n), np.float32)
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        g = 2 ** (o + 2)
        if g > n:
            break
        out += amp * _tile_up(rng.standard_normal((g, g)).astype(np.float32), n)
        tot += amp
        amp *= gain
    out /= tot
    return (out - out.mean()) / (out.std() + 1e-6)


class Tex:
    """Wrapping bilinear lookup of a square float texture, coords in texels."""

    def __init__(self, a):
        self.a = a.astype(np.float32)
        self.n = a.shape[0]

    def __call__(self, x, y):
        n = self.n
        x0f = np.floor(x)
        y0f = np.floor(y)
        fx = (x - x0f).astype(F32)
        fy = (y - y0f).astype(F32)
        x0 = x0f.astype(np.int64) % n
        y0 = y0f.astype(np.int64) % n
        x1 = (x0 + 1) % n
        y1 = (y0 + 1) % n
        a = self.a
        top = a[y0, x0] * (1 - fx) + a[y0, x1] * fx
        bot = a[y1, x0] * (1 - fx) + a[y1, x1] * fx
        return top * (1 - fy) + bot * fy


_NOISE = {}


def noise(seed=0):
    if seed not in _NOISE:
        _NOISE[seed] = Tex(make_noise(512, seed))
    return _NOISE[seed]


def fbm(x, z, scale, seed=0):
    """Smooth noise (std ~1) at world coords, features ~scale metres."""
    return noise(seed)(x / scale * 32.0, z / scale * 32.0)


def ridged(x, z, scale, seed=0):
    return 1.0 - np.abs(fbm(x, z, scale, seed))


def hash2(a, b, seed=0):
    a = a.astype(np.int64)
    b = b.astype(np.int64)
    h = (a * 73856093) ^ (b * 19349663) ^ (seed * 83492791)
    h = (h ^ (h >> 13)) * 1274126177
    h = h ^ (h >> 16)
    return ((h & 0xFFFFFF).astype(np.float32)) / float(0xFFFFFF)


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    t = np.asarray(t, F32)
    if t.ndim == 1:
        t = t[:, None]
    return a * (1 - t) + b * t


def col(*c):
    return np.array(c, F32)


def srgb(c):
    """sRGB 0..1 colour -> linear."""
    return np.array(c, F32) ** 2.2


# ------------------------------------------------------------ text signs


class Sign:
    """A text panel texture (linear rgb), sampled with s, v in 0..1."""

    def __init__(self, lines, bg, fg, w=1024, h=256, font='impact.ttf', stripe=None, italic=0.0):
        im = Image.new('RGB', (w, h), tuple(int(c * 255) for c in bg))
        d = ImageDraw.Draw(im)
        if stripe is not None:
            d.rectangle([0, int(h * 0.82), w, h], fill=tuple(int(c * 255) for c in stripe))
        n = len(lines)
        for i, ln in enumerate(lines):
            txt, scale = ln if isinstance(ln, tuple) else (ln, 1.0)
            size = int(h / n * 0.78 * scale)
            ft = ImageFont.truetype(os.path.join(FONTS, font), size)
            l, t, r, b = d.textbbox((0, 0), txt, font=ft)
            if r - l > w * 0.9:
                size = int(size * w * 0.9 / (r - l))
                ft = ImageFont.truetype(os.path.join(FONTS, font), size)
                l, t, r, b = d.textbbox((0, 0), txt, font=ft)
            cy = h / n * (i + 0.5) - (h * 0.06 if stripe is not None else 0)
            d.text(((w - (r - l)) / 2 - l, cy - (b - t) / 2 - t), txt, font=ft,
                   fill=tuple(int(c * 255) for c in fg))
        if italic:
            im = im.transform(im.size, Image.AFFINE, (1, italic, -italic * h / 2, 0, 1, 0), Image.BICUBIC,
                              fillcolor=tuple(int(c * 255) for c in bg))
        self.a = (np.asarray(im, np.float32) / 255.0) ** 2.2
        self.h, self.w = self.a.shape[:2]

    def __call__(self, s, v):
        x = np.clip((s * (self.w - 1)).astype(np.int64), 0, self.w - 1)
        y = np.clip(((1 - v) * (self.h - 1)).astype(np.int64), 0, self.h - 1)
        return self.a[y, x]


# ------------------------------------------------------------- the scene


class Box:
    """Axis-aligned box drawn analytically (overhangs: decks, gantries,
    roofs, signs). mat(X, Y, Z, nx, ny, nz) -> albedo (N,3), spec (N,),
    emissive (N,3) or None."""

    def __init__(self, lo, hi, mat, shadow=True):
        self.lo = np.array(lo, F32)
        self.hi = np.array(hi, F32)
        self.mat = mat
        self.shadow = shadow

    def hit(self, o, d):
        inv = 1.0 / np.where(np.abs(d) < 1e-6, 1e-6, d)
        t0 = (self.lo[None] - o) * inv
        t1 = (self.hi[None] - o) * inv
        tn = np.minimum(t0, t1)
        tf = np.maximum(t0, t1)
        tnear = tn.max(1)
        tfar = tf.min(1)
        ok = (tfar >= np.maximum(tnear, 0)) & (tnear > 0)
        axis = tn.argmax(1)
        return np.where(ok, tnear, np.inf), axis


class Scene:
    # camera
    cam = (0.0, 2.6, 0.0)
    yaw = 0.0            # radians, + turns right
    pitch = -0.02
    fov = 72.0           # horizontal degrees
    # light
    sun = (-0.3, 0.3, 1.0)
    sun_col = (3.2, 2.9, 2.5)
    sky_zen = (0.25, 0.45, 0.85)
    sky_hor = (0.75, 0.82, 0.90)
    ambient = 0.9
    fog = 0.0016
    fog_col = None       # defaults to horizon colour
    clouds = 0.5         # coverage 0..1
    cloud_h = 900.0
    cloud_scale = 420.0
    cloud_lit = (1.4, 1.35, 1.3)
    cloud_dark = (0.45, 0.48, 0.55)
    stars = 0.0
    exposure = 1.0
    hmax = 400.0
    tmax = 4000.0
    grade = dict(sat=1.05, contrast=1.05, lift=(0, 0, 0), gain=(1, 1, 1))
    lights = []          # night point lights: (x, y, z, (r, g, b))
    boxes = []

    def centre(self, Z):
        return np.zeros_like(Z)

    def elev(self, Z):
        return np.zeros_like(Z)

    def height(self, X, Z, ids=False):
        raise NotImplementedError

    def material(self, X, Y, Z, n, idv, t):
        raise NotImplementedError

    # --------------------------------------------------------------- sky

    def L(self):
        v = np.array(self.sun, F32)
        return v / np.linalg.norm(v)

    def sky(self, o, d):
        L = self.L()
        dy = d[:, 1]
        up = np.clip(dy, 0, 1) ** 0.45
        c = mix(col(*self.sky_hor), col(*self.sky_zen), up)
        below = dy < 0
        c[below] = col(*self.sky_hor) * 0.9
        mu = np.clip(d @ L, 0, 1)
        sc = col(*self.sun_col)
        c += sc[None] * (0.03 * mu[:, None] ** 4 + 0.12 * mu[:, None] ** 32 + 0.6 * mu[:, None] ** 400)
        disc = smooth((mu - 0.99965) / 0.0002)
        c += sc[None] * disc[:, None] * 12.0
        if self.stars:
            h = hash2(np.floor(d[:, 0] * 900), np.floor(d[:, 2] * 900 + d[:, 1] * 900), 7)
            c += (h > 0.9985)[:, None] * col(0.9, 0.9, 1.0) * self.stars * (dy > 0.05)[:, None]
        if self.clouds > 0:
            m = dy > 0.004
            tc = (self.cloud_h - o[m, 1]) / dy[m]
            X = o[m, 0] + d[m, 0] * tc
            Z = o[m, 2] + d[m, 2] * tc
            s = self.cloud_scale
            n1 = fbm(X, Z * 1.6, s, 11) + 0.45 * fbm(X, Z * 1.6, s * 0.22, 12)
            cov = (0.5 - self.clouds) * 2.5
            den = smooth((n1 - cov) / 0.7)
            off = 0.06 * s
            n2 = fbm(X + L[0] * off, (Z + L[2] * off) * 1.6, s, 11) + 0.45 * fbm(X + L[0] * off, (Z + L[2] * off) * 1.6, s * 0.22, 12)
            den2 = smooth((n2 - cov) / 0.7)
            lit = np.clip(1.0 - (den2 - den) * 2.5 - den * 0.35, 0, 1.2)
            cc = mix(col(*self.cloud_dark), col(*self.cloud_lit), lit)
            # silver lining toward the sun
            cc += sc[None] * (mu[m] ** 12)[:, None] * (1 - den)[:, None] * 0.6
            fade = np.exp(-tc / 9000.0)
            a = (den * fade)[:, None]
            c[m] = c[m] * (1 - a) + cc * a
        return c

    # ----------------------------------------------------------- marching

    def H(self, X, Z):
        return self.height(X, Z)

    def march(self, o, d, tmin=0.3):
        N = d.shape[0]
        t = np.full(N, tmin, F32)
        tp = t.copy()
        hit = np.zeros(N, bool)
        idx = np.arange(N)
        for _ in range(520):
            if idx.size == 0:
                break
            tt = t[idx]
            X = o[idx, 0] + d[idx, 0] * tt
            Y = o[idx, 1] + d[idx, 1] * tt
            Z = o[idx, 2] + d[idx, 2] * tt
            h = self.H(X, Z)
            dd = Y - h
            neg = dd < 0
            hit[idx[neg]] = True
            out = (tt > self.tmax) | ((Y > self.hmax) & (d[idx, 1] > 0))
            keep = ~neg & ~out
            k = idx[keep]
            tp[k] = tt[keep]
            step = np.clip(dd[keep] * 0.42, 0.03 + 0.0015 * tt[keep], 0.6 + 0.025 * tt[keep])
            t[k] = tt[keep] + step
            idx = k
        hi = np.where(hit)[0]
        a, b = tp[hi], t[hi]
        for _ in range(8):
            m = (a + b) * 0.5
            X = o[hi, 0] + d[hi, 0] * m
            Y = o[hi, 1] + d[hi, 1] * m
            Z = o[hi, 2] + d[hi, 2] * m
            neg = Y - self.H(X, Z) < 0
            b = np.where(neg, m, b)
            a = np.where(neg, a, m)
        t[hi] = b
        t[~hit] = np.inf
        return t

    def shadow(self, p, L, n):
        N = p.shape[0]
        o = p + n * 0.06 + L[None] * 0.05
        res = np.ones(N, F32)
        s = np.full(N, 0.1, F32)
        idx = np.arange(N)
        for _ in range(64):
            if idx.size == 0:
                break
            ss = s[idx]
            X = o[idx, 0] + L[0] * ss
            Y = o[idx, 1] + L[1] * ss
            Z = o[idx, 2] + L[2] * ss
            dd = Y - self.H(X, Z)
            res[idx] = np.minimum(res[idx], np.clip(10.0 * dd / ss, 0, 1))
            go = (dd > 0) & (ss < 600) & (Y < self.hmax)
            res[idx[dd <= 0]] = 0
            s[idx] = ss + np.clip(dd * 0.5, 0.08, 1.0 + 0.15 * ss)
            idx = idx[go]
        for b in self.boxes:
            if b.shadow:
                tb, _ = b.hit(o, np.broadcast_to(L, o.shape))
                res = np.where(np.isfinite(tb), res * 0.0, res)
        return smooth(res)

    # ------------------------------------------------------------ render

    def rays(self, W, H, y0, y1):
        f = 0.5 * W / math.tan(math.radians(self.fov) / 2)
        ys, xs = np.mgrid[y0:y1, 0:W].astype(F32)
        px = (xs + 0.5 - W / 2) / f
        py = -(ys + 0.5 - H / 2) / f
        cy, sy = math.cos(self.yaw), math.sin(self.yaw)
        cp, sp = math.cos(self.pitch), math.sin(self.pitch)
        fwd = np.array([sy * cp, sp, cy * cp], F32)
        right = np.array([cy, 0, -sy], F32)
        up = np.array([-sy * sp, cp, -cy * sp], F32)
        d = px.reshape(-1, 1) * right + py.reshape(-1, 1) * up + fwd
        d /= np.linalg.norm(d, axis=1, keepdims=True)
        o = np.broadcast_to(np.array(self.cam, F32), d.shape).copy()
        return o, d.astype(F32)

    def shade(self, o, d):
        N = d.shape[0]
        L = self.L()
        t = self.march(o, d)
        # boxes
        best_box = np.full(N, -1)
        axes = np.zeros(N, np.int64)
        for i, b in enumerate(self.boxes):
            tb, ax = b.hit(o, d)
            closer = tb < t
            t = np.where(closer, tb, t)
            best_box = np.where(closer, i, best_box)
            axes = np.where(closer, ax, axes)
        out = self.sky(o, d)
        fogc = col(*(self.fog_col or self.sky_hor))
        hitm = np.isfinite(t)
        if not hitm.any():
            return out
        hi = np.where(hitm)[0]
        th = t[hi]
        p = o[hi] + d[hi] * th[:, None]
        X, Y, Z = p[:, 0], p[:, 1], p[:, 2]
        # terrain normals
        e = 0.03 + 0.0012 * th
        hx = (self.H(X + e, Z) - self.H(X - e, Z)) / (2 * e)
        hz = (self.H(X, Z + e) - self.H(X, Z - e)) / (2 * e)
        n = np.stack([-hx, np.ones_like(hx), -hz], 1)
        n /= np.linalg.norm(n, axis=1, keepdims=True)
        alb = np.zeros((hi.size, 3), F32)
        spec = np.zeros(hi.size, F32)
        emis = np.zeros((hi.size, 3), F32)
        bb = best_box[hi]
        terr = bb < 0
        if terr.any():
            _, idv = self.height(X[terr], Z[terr], ids=True)
            a, s_, e_ = self.material(X[terr], Y[terr], Z[terr], n[terr], idv, th[terr])
            alb[terr], spec[terr] = a, s_
            if e_ is not None:
                emis[terr] = e_
        for i, b in enumerate(self.boxes):
            m = bb == i
            if not m.any():
                continue
            ax = axes[hi][m]
            nn = np.zeros((m.sum(), 3), F32)
            sgn = -np.sign(d[hi][m][np.arange(m.sum()), ax])
            nn[np.arange(m.sum()), ax] = sgn
            n[m] = nn
            a, s_, e_ = b.mat(X[m], Y[m], Z[m], nn[:, 0], nn[:, 1], nn[:, 2])
            alb[m], spec[m] = a, s_
            if e_ is not None:
                emis[m] = e_
        sh = self.shadow(p, L, n)
        ndl = np.clip(n @ L, 0, 1)
        sky_amb = mix(col(*self.sky_hor), col(*self.sky_zen), 0.5) * self.ambient
        sky_amb = sky_amb * 0.6 + sky_amb.mean() * 0.4          # less tinted sky light
        # cheap AO from the heightfield around the point
        r = 1.2 + 0.004 * th
        h0 = self.H(X, Z)
        occ = 0
        for ax_, az_ in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            occ = occ + np.clip(self.H(X + ax_ * r, Z + az_ * r) - h0, 0, r) / r
        ao = np.clip(1 - occ * 0.22, 0.25, 1)
        amb = sky_amb[None] * (0.55 + 0.45 * n[:, 1:2]) * ao[:, None]
        bounce = col(*self.sky_hor)[None] * 0.12 * (1 - n[:, 1:2]) * ao[:, None]
        direct = col(*self.sun_col)[None] * (ndl * sh)[:, None]
        c = alb * (direct + amb + bounce)
        # specular (sun + sky reflection)
        v = -d[hi]
        hv = L[None] + v
        hv /= np.linalg.norm(hv, axis=1, keepdims=True)
        nh = np.clip((n * hv).sum(1), 0, 1)
        c += col(*self.sun_col)[None] * (spec * nh ** 60 * sh * 2.0)[:, None]
        fres = (1 - np.clip((n * v).sum(1), 0, 1)) ** 5
        c += sky_amb[None] * (spec * fres * 0.22)[:, None]
        # night lights
        for lx, ly, lz, lc in self.lights:
            lp = np.array([lx, ly, lz], F32)
            dv = lp[None] - p
            dist2 = (dv ** 2).sum(1) + 1.0
            ld = dv / np.sqrt(dist2)[:, None]
            c += alb * col(*lc)[None] * (np.clip((n * ld).sum(1), 0, 1) / dist2)[:, None] * 60.0
            hl = ld + v
            hl /= np.linalg.norm(hl, axis=1, keepdims=True)
            c += col(*lc)[None] * (spec * np.clip((n * hl).sum(1), 0, 1) ** 40 / dist2 * 120)[:, None]
        c += emis
        # aerial perspective: haze by distance, sun-lit in-scatter
        mu = np.clip(d[hi] @ L, 0, 1)
        fogk = 1 - np.exp(-th * self.fog * np.exp(-np.maximum(Y - self.cam[1], 0) * 0.004))
        fcol = fogc[None] + col(*self.sun_col)[None] * (0.25 * mu ** 8)[:, None]
        c = c * (1 - fogk[:, None]) + fcol * fogk[:, None]
        out[hi] = c
        return out

    def render_rows(self, W, H, y0, y1):
        o, d = self.rays(W, H, y0, y1)
        c = self.shade(o, d)
        # point-light glows (lamps): drawn as sprites in post via self.lights
        return c.reshape(y1 - y0, W, 3)


# ------------------------------------------------------------ materials


def ground_mix(X, Z, a, b, scale, seed, bias=0.0):
    t = smooth(fbm(X, Z, scale, seed) * 0.6 + 0.5 + bias)[:, None]
    return a[None] * (1 - t) + b[None] * t


def asphalt(X, Z, u, t, base=0.16, lines=(), dash=None, half=8.0):
    n = fbm(X, Z, 3, 21) * 0.5 + fbm(X, Z, 0.4, 22) * 0.5
    big = fbm(X, Z, 40, 23)
    v = base * (1 + 0.10 * n + 0.08 * big)
    c = np.stack([v, v, v * 1.04], 1)
    # rubbered racing line, oil stains
    rl = np.exp(-((u - 0.3 * half * np.sin(Z / 90.0)) / (half * 0.35)) ** 2)
    c *= (1 - 0.30 * rl)[:, None]
    stain = smooth((fbm(X, Z, 6, 24) - 1.2) * 2)
    c *= (1 - 0.35 * stain)[:, None]
    # tyre marks
    tm = smooth(1 - np.abs(np.sin((u + 0.2 * fbm(X, Z, 30, 25)) * 3.0)) * 6) * smooth((fbm(X, Z, 20, 26) - 0.4) * 2)
    c *= (1 - 0.25 * tm)[:, None]
    for lu, w in lines:
        m = smooth((w - np.abs(u - lu)) / 0.03)
        if dash:
            per, ln = dash
            m *= smooth((ln - np.mod(Z, per)) / 0.2)
        c = c * (1 - m[:, None]) + col(0.75, 0.75, 0.72)[None] * m[:, None]
    return c


def crowd(X, Y, Z, row, t):
    seat = np.floor(Z / 0.55)
    h1 = hash2(row, seat, 3)
    h2 = hash2(row, seat, 4)
    h3 = hash2(row, seat, 5)
    pal = np.array([[0.55, 0.1, 0.08], [0.1, 0.2, 0.5], [0.7, 0.7, 0.68], [0.15, 0.15, 0.15], [0.6, 0.45, 0.1],
                    [0.2, 0.4, 0.15], [0.45, 0.3, 0.22], [0.75, 0.55, 0.4]], F32)
    shirt = pal[(h1 * 8).astype(np.int64) % 8] * 0.6 + 0.12
    skin = mix(col(0.55, 0.38, 0.28), col(0.25, 0.15, 0.1), h3)
    occ = h2 > 0.12
    seatc = col(0.28, 0.3, 0.34)
    c = np.where(occ[:, None], mix(shirt, skin, 0.25), seatc[None])
    far = smooth(t / 110.0)[:, None] * 0.85
    riser = (np.mod(Y, 0.55) < 0.22)[:, None]
    c = np.where(riser, c * 0.45, c)
    return c * (1 - far) + col(0.30, 0.27, 0.26)[None] * far


def rock_col(X, Y, Z, a, b, strata=1.0, seed=31):
    n = fbm(X + Y * 0.3, Z, 8, seed) * 0.6 + fbm(X, Z + Y, 1.5, seed + 1) * 0.4
    band = np.sin(Y * 1.3 + fbm(X, Z, 25, seed + 2) * 2.0) * strata
    tt = smooth(0.5 + 0.25 * n + 0.18 * band)[:, None]
    return a[None] * (1 - tt) + b[None] * tt


def foliage(X, Y, Z, dark, light, seed=41):
    n = fbm(X * 2 + Y, Z * 2 - Y, 2, seed)
    return mix(dark[None], light[None], smooth(0.5 + 0.35 * n + 0.04 * Y)[:, None])


def trees(u, Z, cell, dens, hgt, kind, seed, Ymin=None):
    """Height of a forest of pines ('pine', cones) or broadleaf trees
    ('leaf', spherical crowns) on a jittered grid; 0 where no tree."""
    cu = np.floor(u / cell)
    cz = np.floor(Z / cell)
    exist = hash2(cu, cz, seed) < dens
    jx = (hash2(cu, cz, seed + 1) - 0.5) * cell * 0.5
    jz = (hash2(cu, cz, seed + 2) - 0.5) * cell * 0.5
    hs = hgt * (0.7 + 0.6 * hash2(cu, cz, seed + 3))
    du = u - (cu + 0.5) * cell - jx
    dz = Z - (cz + 0.5) * cell - jz
    r = np.sqrt(du * du + dz * dz)
    if kind == 'pine':
        R = hs * 0.28
        # layered branches: sawtooth along the height
        h = hs * (1 - r / R)
        h = h + np.sin(h * 2.2) * 0.25 * hs / 10 + 0.4 * fbm(u * 4, Z * 4, 3, seed + 4) * (r / R)
        h = np.where(r < R, h + hs * 0.08, 0)
    else:
        R = hs * 0.42
        crown = np.sqrt(np.clip(R * R - r * r, 0, None)) * 0.9
        crown = crown * (1 + 0.25 * fbm(u * 3, Z * 3, 4, seed + 4)) + 0.3 * fbm(u, Z, 0.8, seed + 5)
        h = np.where(r < R, hs * 0.45 + crown, 0)
    return np.where(exist, np.maximum(h, 0), 0)


def stand(s, rows, depth=0.9, rise=0.5):
    """Stepped grandstand: height above its base at distance s from the
    front; row index."""
    row = np.floor(s / depth)
    h = np.where((s >= 0) & (row < rows), 0.6 + row * rise + 0.25, 0)
    return h, row





def aces(x):
    a, b, c, d, e = 2.51, 0.03, 2.43, 0.59, 0.14
    return np.clip((x * (a * x + b)) / (x * (c * x + d) + e), 0, 1)


def blur(img, r):
    if r < 1:
        return img
    im = img
    for _ in range(3):
        p = np.pad(im, ((r, r), (r, r), (0, 0)), mode='edge').astype(np.float64)
        c = np.cumsum(np.cumsum(p, 0), 1)
        c = np.pad(c, ((1, 0), (1, 0), (0, 0)))
        n = 2 * r + 1
        h, w = im.shape[:2]
        im = ((c[n:n + h, n:n + w] - c[:h, n:n + w] - c[n:n + h, :w] + c[:h, :w]) / (n * n)).astype(F32)
    return im


def post(sc, hdr, lamps=None):
    img = hdr * sc.exposure
    H, W = img.shape[:2]
    if lamps is not None:
        img = img + lamps
    bright = np.clip(img - 1.0, 0, 8)
    bloom = blur(bright, max(1, W // 300)) * 0.5 + blur(bright, max(2, W // 90)) * 0.35 + blur(bright, max(4, W // 30)) * 0.25
    img = img + bloom
    img = aces(img)
    g = sc.grade
    img = img ** (1 / 2.2)
    lum = (img * col(0.299, 0.587, 0.114)).sum(2, keepdims=True)
    img = lum + (img - lum) * g.get('sat', 1.0)
    img = (img - 0.5) * g.get('contrast', 1.0) + 0.5
    img = img * col(*g.get('gain', (1, 1, 1))) + col(*g.get('lift', (0, 0, 0)))
    yy, xx = np.mgrid[0:H, 0:W].astype(F32)
    r = np.hypot((xx - W / 2) / (W / 2), (yy - H / 2) / (H / 2))
    img *= (1 - 0.22 * smooth((r - 0.55) / 0.9))[..., None]
    rng = np.random.default_rng(1)
    img += (rng.standard_normal((H, W, 1)).astype(F32) * 0.008)
    return np.clip(img, 0, 1)


# ------------------------------------------------------------ driver

def facade(X, Y, Z, n, base, glass, seed, lit_p=0.0, lit=(2.5, 1.8, 0.9), wx=3.4, wy=3.3):
    """Building wall with a window grid, along the axis the wall runs."""
    along = np.where(np.abs(n[:, 0]) > np.abs(n[:, 2]), Z, X)
    fu = np.mod(along / wx, 1.0)
    fy = np.mod(Y / wy, 1.0)
    win = (fu > 0.18) & (fu < 0.82) & (fy > 0.28) & (fy < 0.85) & (Y > 2.5)
    cell = hash2(np.floor(along / wx), np.floor(Y / wy), seed)
    c = base[None] * (0.85 + 0.15 * fbm(along, Y * 4, 1.5, seed))[:, None]
    c = np.where(win[:, None], glass[None] * (0.7 + 0.6 * cell)[:, None], c)
    spec = np.where(win, 0.8, 0.05).astype(F32)
    e = np.zeros((X.size, 3), F32)
    if lit_p:
        on = win & (cell > 1 - lit_p)
        k = 0.6 + 0.8 * hash2(np.floor(along / wx), np.floor(Y / wy), seed + 9)
        e = np.where(on[:, None], col(*lit)[None] * k[:, None], 0).astype(F32)
    return c, spec, e


def flat(c, spec=0.1, e=None):
    def m(X, Y, Z, nx, ny, nz):
        return (np.broadcast_to(col(*c), (X.size, 3)).copy(), np.full(X.size, spec, F32),
                None if e is None else np.broadcast_to(col(*e), (X.size, 3)).copy())
    return m


def sign_mat(sign, axis, a0, a1, y0, y1, back=(0.25, 0.25, 0.27)):
    """Sign texture on the faces whose normal is along `axis` ('x' or 'z');
    the text runs from a0 to a1 along the other horizontal axis."""
    def m(X, Y, Z, nx, ny, nz):
        along = Z if axis == 'x' else X
        s = (along - a0) / (a1 - a0)
        v = (Y - y0) / (y1 - y0)
        face = (np.abs(nx) > 0.5) if axis == 'x' else (np.abs(nz) > 0.5)
        c = np.where(face[:, None], sign(np.clip(s, 0, 1), np.clip(v, 0, 1)), col(*back)[None])
        return c.astype(F32), np.full(X.size, 0.25, F32), None
    return m



# ------------------------------------------------------------- the scenes
# (all lengths in metres)


class ArcadeCircuit(Scene):
    """A circuit's start straight at golden hour, seen from the track: roofed
    grandstand on the left, pit building on the right, red / white kerbs, a
    start gantry, boards with made-up sponsors, and a city skyline with a
    lattice tower beyond the far turn. Wide enough for 16:9."""
    name = 'arcade'
    cam = (1.0, 2.4, -6.0)
    yaw = 0.07
    pitch = 0.11      # the menu shows the picture zoomed in: horizon kept low, skyline in view
    fov = 86.0
    sun = (0.55, 0.16, 0.9)
    sun_col = (3.6, 2.6, 1.8)
    sky_zen = (0.20, 0.34, 0.66)
    sky_hor = (0.96, 0.78, 0.60)
    ambient = 0.85
    fog = 0.00045
    fog_col = (0.88, 0.72, 0.60)
    clouds = 0.45
    cloud_h = 1100
    cloud_lit = (2.2, 1.7, 1.35)
    cloud_dark = (0.45, 0.40, 0.48)
    hmax = 340
    tmax = 5000
    grade = dict(sat=1.08, contrast=1.08, lift=(0.01, 0.005, 0.0), gain=(1.03, 1.0, 0.97))
    half = 8.0

    def __init__(self):
        s1 = Sign([('TURBOWAVE', 1.0)], (0.96, 0.96, 0.94), (0.80, 0.08, 0.05), font='impact.ttf', stripe=(0.1, 0.1, 0.12))
        s2 = Sign([('KANTO MOTOR OIL', 1.0)], (0.08, 0.16, 0.42), (0.98, 0.84, 0.20), font='arialbd.ttf', italic=0.25)
        s3 = Sign([('RAPIDE', 1.0), ('PERFORMANCE TYRES', 0.42)], (0.98, 0.82, 0.10), (0.06, 0.06, 0.08), font='ariblk.ttf')
        s4 = Sign([('START', 1.0)], (0.10, 0.10, 0.12), (0.98, 0.98, 0.98), font='impact.ttf', w=1024, h=192)
        s5 = Sign([('PIT', 1.0)], (0.95, 0.95, 0.95), (0.05, 0.25, 0.65), font='impact.ttf', w=256, h=256)
        dark = flat((0.16, 0.16, 0.18), 0.2)
        steel = flat((0.55, 0.56, 0.58), 0.4)
        self.boxes = [
            # start gantry over the straight
            Box((-9.5, 6.8, 62.0), (9.5, 8.4, 62.6), sign_mat(s4, 'z', -9.5, 9.5, 6.8, 8.4)),
            Box((-9.9, 0, 62.0), (-9.3, 8.4, 62.6), steel),
            Box((9.3, 0, 62.0), (9.9, 8.4, 62.6), steel),
            # boards along the barrier tops, both sides of the straight
            Box((-10.45, 1.15, 20), (-10.35, 2.35, 44), sign_mat(s1, 'x', 20, 44, 1.15, 2.35)),
            Box((-10.45, 1.15, 48), (-10.35, 2.35, 72), sign_mat(s2, 'x', 48, 72, 1.15, 2.35)),
            Box((-10.45, 1.15, 76), (-10.35, 2.35, 100), sign_mat(s3, 'x', 76, 100, 1.15, 2.35)),
            Box((10.35, 1.15, 26), (10.45, 2.35, 50), sign_mat(s3, 'x', 26, 50, 1.15, 2.35)),
            Box((10.35, 1.15, 54), (10.45, 2.35, 78), sign_mat(s1, 'x', 54, 78, 1.15, 2.35)),
            # grandstand roof and its columns
            Box((-40, 17.5, -10), (-13, 18.2, 150), flat((0.85, 0.86, 0.88), 0.3)),
            Box((-14.2, 0, 30), (-13.8, 17.5, 30.4), dark),
            Box((-14.2, 0, 70), (-13.8, 17.5, 70.4), dark),
            Box((-14.2, 0, 110), (-13.8, 17.5, 110.4), dark),
            # pit building canopy and its sign
            Box((19, 6.6, 20), (27, 7.1, 140), flat((0.9, 0.9, 0.9), 0.3)),
            Box((21.9, 7.6, 40), (22.0, 11.6, 52), sign_mat(s5, 'x', 52, 40, 7.6, 11.6)),
        ]
        # a city beyond the far turn: towers on a jittered spread, the lattice tower among them
        rng = np.random.default_rng(7)
        self.city = []
        for _ in range(70):
            x = rng.uniform(-400, 900)
            z = rng.uniform(900, 1700)
            w = rng.uniform(25, 70)
            h = rng.uniform(50, 210) * (1.5 if rng.random() < 0.15 else 1.0)
            self.city.append((x - w / 2, z - w / 2, x + w / 2, z + w / 2, h))
        self.tower = (330.0, 1000.0)

    def centre(self, Z):
        # the straight sweeps right into the first turn
        return 0.0009 * np.maximum(Z - 160, 0) ** 2

    def height(self, X, Z, ids=False):
        u = X - self.centre(Z)
        idv = np.zeros(u.shape, np.int8)
        h = np.zeros_like(u)
        kr = ((u > self.half - 0.9) & (u < self.half + 0.3)) | ((u < -self.half + 0.9) & (u > -self.half - 0.3))
        idv[kr] = 5
        grass = (np.abs(u) > self.half + 0.3) & (np.abs(u) < 10.3)
        idv[grass] = 1
        wl = (u < -10.3) & (u > -10.6)
        wr = (u > 10.3) & (u < 10.6)
        h = np.where(wl | wr, 1.1, h)
        idv[wl | wr] = 2
        # catch fence above the left barrier
        fl = (u < -10.55) & (u > -10.62) & (Z < 160)
        h = np.where(fl, 3.2, h)
        idv[fl] = 7
        st, row = stand(-u - 14, 26, 0.95, 0.62)
        L = (u < -14) & (Z > -10) & (Z < 150)
        h = np.where(L, st, h)
        idv[L & (st > 0)] = 3
        b = (u > 22) & (u < 40) & (Z > 10) & (Z < 150)
        h = np.where(b, 7.4, h)
        idv[b] = 4
        # trees behind both sides, the far turn among them
        tr = trees(u, Z, 9, 0.5, 12, 'leaf', 21) * ((np.abs(u) > 42) | ((Z > 170) & (Z < 700))) * (np.abs(u) > 14)
        add = tr > h
        h = np.maximum(h, tr)
        idv[add & (tr > 0.3)] = 6
        for (x0, z0, x1, z1, bh) in self.city:
            m = (X > x0) & (X < x1) & (Z > z0) & (Z < z1)
            if m.any():
                h = np.where(m, np.maximum(h, bh), h)
                idv[m] = 8
        # lattice tower: tapering, banded orange / white
        tx, tz = self.tower
        r = np.hypot(X - tx, Z - tz)
        prof = np.where(r < 45, 333.0 * (1 - (r / 45.0) ** 0.45), 0)
        top = prof > h
        h = np.where(top, prof, h)
        idv[top & (prof > 0)] = 9
        if ids:
            return h, idv
        return h

    def material(self, X, Y, Z, n, idv, t):
        u = X - self.centre(Z)
        N = X.size
        alb = np.zeros((N, 3), F32)
        spec = np.zeros(N, F32)
        emit = np.zeros((N, 3), F32)
        m = idv == 0
        a = asphalt(X[m], Z[m], u[m], t[m], 0.20, lines=((-self.half + 0.35, 0.10), (self.half - 0.35, 0.10)), half=self.half)
        # chequered start line and grid boxes
        chk = (Z[m] > 64) & (Z[m] < 66.4)
        ck = np.mod(np.floor(u[m] / 0.8) + np.floor((Z[m] - 64) / 0.8), 2) == 0
        a = np.where((chk & ck)[:, None], col(0.82, 0.82, 0.80), a)
        grid = (np.mod(Z[m] - 20, 16) < 0.25) & (Z[m] < 60) & (np.abs(np.abs(u[m]) - 3.4) < 1.6)
        alb[m] = np.where(grid[:, None], col(0.78, 0.78, 0.76), a)
        spec[m] = 0.14
        m = idv == 1
        alb[m] = ground_mix(X[m], Z[m], col(0.18, 0.30, 0.07), col(0.26, 0.36, 0.10), 5, 5)
        m = idv == 2
        stripe = np.mod(np.floor(Z[m] / 3.0), 2) == 0
        alb[m] = np.where((Y[m] > 0.55)[:, None], col(0.70, 0.70, 0.68),
                          np.where(stripe[:, None], col(0.65, 0.06, 0.05), col(0.72, 0.72, 0.70)))
        m = idv == 3
        st, row = stand(-u[m] - 14, 26, 0.95, 0.62)
        alb[m] = crowd(X[m], Y[m], Z[m], row, t[m]) * 0.85
        m = idv == 4
        c, s_, e_ = facade(X[m], Y[m], Z[m], n[m], col(0.62, 0.62, 0.64), col(0.10, 0.14, 0.20), 31, lit_p=0.25, wx=2.6, wy=2.5)
        roof = n[m, 1] > 0.7
        alb[m] = np.where(roof[:, None], col(0.30, 0.30, 0.31), c)
        spec[m] = np.where(roof, 0.1, s_ * 0.5)
        emit[m] = e_ * 0.6
        m = idv == 5
        alb[m] = np.where((np.mod(Z[m], 3.0) < 1.5)[:, None], col(0.72, 0.06, 0.05), col(0.82, 0.82, 0.80))
        m = idv == 6
        alb[m] = foliage(X[m], Y[m], Z[m], col(0.05, 0.10, 0.03), col(0.20, 0.27, 0.07))
        m = idv == 7
        alb[m] = col(0.35, 0.36, 0.38)[None] * (0.6 + 0.4 * (np.mod(Z[m] * 4 + Y[m] * 4, 1.0) < 0.15))[:, None]
        m = idv == 8
        c, s_, e_ = facade(X[m], Y[m], Z[m], n[m], col(0.52, 0.56, 0.62), col(0.16, 0.22, 0.32), 51, lit_p=0.08, wx=5, wy=4)
        alb[m] = c
        spec[m] = s_ * 0.3
        emit[m] = e_ * 0.3
        m = idv == 9
        band = np.mod(np.floor(Y[m] / 24.0), 2) == 0
        alb[m] = np.where(band[:, None], col(0.85, 0.22, 0.08), col(0.88, 0.88, 0.86))
        spec[m] = 0.2
        return alb, spec, emit


SCENES = {c.name: c for c in [ArcadeCircuit]}


def _work(args):
    name, W, H, y0, y1 = args
    sc = SCENES[name]()
    return y0, sc.render_rows(W, H, y0, y1)


def render(name, W=1024, H=640, ss=1.25, workers=None):
    RW, RH = int(W * ss), int(H * ss)
    chunk = 8
    jobs = [(name, RW, RH, y, min(RH, y + chunk)) for y in range(0, RH, chunk)]
    hdr = np.zeros((RH, RW, 3), F32)
    with ProcessPoolExecutor(max_workers=workers or os.cpu_count()) as ex:
        for y0, rows in ex.map(_work, jobs):
            hdr[y0:y0 + rows.shape[0]] = rows
    sc = SCENES[name]()
    img = post(sc, hdr)
    im = Image.fromarray((img * 255 + 0.5).astype(np.uint8)).resize((W, H), Image.LANCZOS)
    return np.asarray(im, F32) / 255.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--only')
    ap.add_argument('--size', default='1920x1080')
    ap.add_argument('--ss', type=float, default=1.25)
    a = ap.parse_args()
    W, H = map(int, a.size.split('x'))
    os.makedirs(a.out, exist_ok=True)
    names = a.only.split(',') if a.only else list(SCENES)
    for n in names:
        t0 = time.time()
        img = render(n, W, H, a.ss)
        Image.fromarray((img * 255 + 0.5).astype(np.uint8)).save(os.path.join(a.out, n + '.png'))
        print(f'{n}: {time.time() - t0:.1f}s')


if __name__ == '__main__':
    main()
