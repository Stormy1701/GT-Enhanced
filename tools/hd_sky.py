"""HD race skies for Gran Turismo: one equirectangular panorama per course
(hd/sky_<course>.png), drawn by the runtime in place of the game's sky dome.

Each course's original sky is a low-poly Gouraud dome (tools/sky_model.py
rasterises it). The colours here are measured from those domes, elevation by
elevation, plus the azimuth of each course's glow (the sunset over Deep
Forest's hills, the city lights behind Special Stage Route 11), so the new sky
keeps the course's look and still meets the game's own ring of distant
mountains / skyline, which keeps being drawn on top. What is new is detail
the dome could never carry: smooth gradients, a sun with its halo,
procedurally generated clouds lit from the sun's side, stars at night.

Mapping (must match render_d3d11.cpp sky_hd): u = atan2(x, z) / 2pi + 0.5
(world axes, Y up), v = (90 - elevation) / (90 - EL_MIN) with EL_MIN = -10
degrees, so the image spends its rows on the sky that can be seen.

    py -3.12 tools/hd_sky.py <out folder> [--only testline,end] [--size 8192x2304]
"""
import argparse
import math
import os
import sys
import time
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image

F = np.float32
EL_MIN = -10.0          # degrees at the bottom row
GROUND_DAY = (0x46, 0x46, 0x46)


def hexc(s):
    return np.array([int(s[i:i + 2], 16) for i in (0, 2, 4)], F) / 255.0


def lin(c):
    c = np.asarray(c, F)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4).astype(F)


def srgb(c):
    c = np.clip(c, 0, None)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(c, 1 / 2.4) - 0.055)


def smooth(x):
    x = np.clip(x, 0, 1)
    return x * x * (3 - 2 * x)


def sstep(a, b, x):
    return smooth((x - a) / (b - a))


# ------------------------------------------------------------------ courses
#
# stops: (elevation, sRGB hex) measured from the course's dome (the side away
#        from any glow); the last stop is extended to the zenith
# glow:  (azimuth, half width deg, elevation of peak, height deg, hex, strength)
# sun:   (azimuth, elevation, hex colour, disk) or None
# clouds: kind, coverage 0..1, scale (features per layer height), lit / shade
#        colours (hex, linear multipliers on top), seed
# stars: count (night skies)
# ground: colour below the horizon (the game's ground fill)

DAY_BLUE = dict(
    stops=[(0, 'fdfeff'), (3, 'd5f8ff'), (6, 'aef2ff'), (10, '7aeaff'), (15, '3ae0ff'),
           (20, '19cdff'), (25, '10b5ff'), (30, '079dff'), (40, '0088ff'), (90, '0068e0')],
    sun=(-35, 58, 'fffaf0', True),
    clouds=dict(kind='cumulus', cover=0.34, scale=1.25, lit='ffffff', shade='a9bcd6', seed=11),
)

COURSES = {
    # High Speed Ring: bright summer blue, white at the horizon, and a valley in
    # the Japanese countryside in place of the game's hills (tools/hd_countryside.py):
    # the start line faces azimuth -95, the valley opens onto a volcano straight down it, between the pits and the grandstand
    'testline': dict(DAY_BLUE, countryside=dict(front=-95.0, volcano_az=-3.0, volcano_dist=34000.0,
                                                haze='c3d8e8', haze_dist=11000.0)),
    # Grand Valley (Speedway and East): deep blue, pale horizon
    'circuit': dict(
        stops=[(0, 'a9c3ea'), (3, '7fa3de'), (6, '7195d5'), (10, '5e83ca'), (15, '476dbc'), (20, '3359b0'),
               (25, '3056ad'), (30, '2d54ab'), (40, '2950a7'), (90, '213f8e')],
        sun=(120, 52, 'fff8ea', True),
        clouds=dict(kind='cumulus', cover=0.40, scale=1.05, lit='ffffff', shade='9fb0cc', seed=23),
    ),
    # Autumn Ring: soft, hazy autumn blue; high thin cloud
    'autumn': dict(
        stops=[(0, 'b4c8da'), (3, '8fb2d1'), (6, '86a9cd'), (10, '7a9ec9'), (15, '6b90c3'), (20, '5c82bb'),
               (25, '4e75ac'), (30, '41689e'), (40, '2d5689'), (90, '22446f')],
        sun=(-140, 34, 'fff1d6', True),
        clouds=dict(kind='cirrus', cover=0.42, scale=0.55, lit='fffaf2', shade='b6c4d4', seed=37),
    ),
    # Trial Mountain: overcast, grey, a few breaks of blue high up
    'mountain': dict(
        stops=[(0, '6e777b'), (3, '6f797e'), (6, '717c81'), (10, '788388'), (15, '7f8b91'), (20, '838e96'),
               (25, '848d98'), (30, '838b99'), (40, '677587'), (50, '51667d'), (60, '3a5773'), (90, '2f4b68')],
        sun=(-75, 40, 'f4f2ea', False),
        clouds=dict(kind='overcast', cover=0.78, scale=0.45, lit='bfc4c6', shade='858d92', seed=41, haze=0.2),
    ),
    # Deep Forest: sunset behind the hills; dusk slate on the far side
    'test_in2': dict(
        stops=[(0, '1c232a'), (5, '1e252c'), (10, '2a3139'), (18, '313f4e'), (28, '36414f'), (40, '31404f'),
               (90, '1d2c40')],
        glow=[(-90, 42, 11, 13, 'f5af5b', 1.0), (-90, 75, 6, 24, 'a3765a', 0.55)],
        sun=(-90, 12, 'fff0b0', True),
        clouds=dict(kind='strato', cover=0.50, scale=0.85, lit='ffb070', shade='3b3f4c', seed=53),
    ),
    # Sunset Coast Road: golden horizon over the sea, dusk blue overhead
    'end': dict(
        stops=[(0, 'ffed73'), (3, 'ffe070'), (6, 'ffd36c'), (10, 'ffc267'), (15, 'ffad61'), (20, 'f89b5e'),
               (25, 'df9762'), (30, 'd28e60'), (40, 'aa786c'), (50, '686677'), (60, '245382'), (90, '183c66')],
        sun=(25, 3.5, 'fff2b8', True),
        glow=[(25, 60, 4, 14, 'ffe8a0', 0.45)],
        clouds=dict(kind='strato', cover=0.42, scale=0.7, lit='ffa07a', shade='a06e7c', seed=61),
    ),
    # Special Stage Route 5 / Clubman Stage Route 5: city night, navy glow low down
    'highway': dict(
        stops=[(0, '17174a'), (3, '161646'), (6, '141442'), (10, '13133c'), (15, '111136'), (20, '0c0c28'),
               (25, '08081a'), (30, '04040d'), (40, '010104'), (90, '000002')],
        glow=[(135, 55, 0, 14, '24246a', 0.6)],
        clouds=dict(kind='night', cover=0.30, scale=0.8, lit='2c2c66', shade='06060f', seed=71),
        stars=2600, ground=(0, 0, 0),
    ),
    # Special Stage Route 11: city night with a pink-violet glow off to one side
    'outbahn': dict(
        stops=[(0, '2a2240'), (5, '201e3a'), (10, '1c1d37'), (18, '15182d'), (28, '080a12'), (40, '010103'),
               (90, '000001')],
        glow=[(150, 44, 0, 5, 'c69597', 1.0), (150, 80, 0, 11, '4a3a58', 0.8)],
        clouds=dict(kind='night', cover=0.34, scale=0.8, lit='6a4a66', shade='08080f', seed=83),
        stars=2200, ground=(0, 0, 0),
    ),
}
ALIASES = {'short': 'circuit', 'mini': 'autumn', 'shortway': 'highway'}


# ------------------------------------------------------------------ noise

def _hash(ix, iy, seed):
    h = (ix * np.int64(374761393) + iy * np.int64(668265263) + np.int64(seed) * np.int64(2246822519)) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * np.int64(1274126177)) & 0xFFFFFFFF
    h = h ^ (h >> 16)
    return (h & 0xFFFFFF).astype(F) / F(0xFFFFFF)


def vnoise(x, y, seed):
    """Smooth value noise in 0..1."""
    xf, yf = np.floor(x), np.floor(y)
    ix, iy = xf.astype(np.int64), yf.astype(np.int64)
    fx, fy = (x - xf).astype(F), (y - yf).astype(F)
    fx = fx * fx * fx * (fx * (fx * 6 - 15) + 10)
    fy = fy * fy * fy * (fy * (fy * 6 - 15) + 10)
    a, b = _hash(ix, iy, seed), _hash(ix + 1, iy, seed)
    c, d = _hash(ix, iy + 1, seed), _hash(ix + 1, iy + 1, seed)
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy


def fbm(x, y, seed, octaves, foot, gain=0.5, lac=2.03):
    """Fractal noise, octaves fading out where their features fall below the
    pixel footprint `foot` (same units as x, y) so grazing angles do not alias."""
    s = np.zeros_like(x, dtype=F)
    norm = np.zeros_like(x, dtype=F)
    amp, freq = 1.0, 1.0
    for o in range(octaves):
        w = F(amp) * (1 - sstep(0.25, 0.9, foot * freq)).astype(F)
        s += w * (vnoise(x * freq + 17.3 * o, y * freq - 9.1 * o, seed + 101 * o) - 0.5)
        norm += F(amp)
        amp *= gain
        freq *= lac
    return s / np.maximum(norm, 1e-6) * 2.0   # roughly -1..1


# ------------------------------------------------------------------ sky

def unit(az, el):
    az, el = math.radians(az), math.radians(el)
    return np.array([math.cos(el) * math.sin(az), math.sin(el), math.cos(el) * math.cos(az)], F)


def gradient(cfg, el):
    """Base sky colour (linear) by elevation (degrees)."""
    st = cfg['stops']
    els = np.array([e for e, _ in st], F)
    cols = lin(np.stack([hexc(c) for _, c in st]))
    out = np.empty(el.shape + (3,), F)
    e = np.clip(el, els[0], els[-1])
    for k in range(3):
        out[..., k] = np.interp(e, els, cols[:, k])
    return out


def glow(cfg, az, el):
    g = np.zeros(az.shape + (3,), F)
    for gaz, wid, gel, hgt, col, k in cfg.get('glow', []):
        da = (az - gaz + 180) % 360 - 180
        lobe = np.exp(-0.5 * (da / (wid * 0.6)) ** 2)
        vert = np.exp(-0.5 * ((el - gel) / hgt) ** 2)
        g += (lobe * vert * k)[..., None] * lin(hexc(col))
    return g


def clouds(cfg, d, az, el, pix):
    """Cloud colour (linear) and opacity for directions d."""
    c = cfg['clouds']
    kind, cover, scale, seed = c['kind'], c['cover'], c['scale'], c['seed']
    y = np.maximum(d[:, 1], F(0.012))
    # cloud layer at height 1: plane coordinates of the ray, and how far one
    # pixel spans there (for the octave fade)
    px, pz = d[:, 0] / y, d[:, 2] / y
    dist = 1.0 / y
    foot = pix * dist / y * scale
    if kind == 'cirrus':
        # streaks: stretched along one direction, finer
        ang = math.radians(28)
        u = (px * math.cos(ang) - pz * math.sin(ang)) * scale
        v = (px * math.sin(ang) + pz * math.cos(ang)) * scale
        wx = fbm(u * 0.6, v * 0.6, seed + 5, 3, foot * 0.6)
        n = fbm(u * 0.35 + 0.8 * wx, v * 2.6, seed, 6, foot * 2.6, gain=0.55)
        dens = sstep(1 - cover * 1.2, 1.25 - cover * 0.6, n * 0.5 + 0.5)
        dens *= 0.75
        oct_light = None
    else:
        u, v = px * scale, pz * scale
        wx = fbm(u * 0.45 + 3.1, v * 0.45, seed + 7, 3, foot * 0.45)
        wz = fbm(u * 0.45, v * 0.45 - 4.2, seed + 9, 3, foot * 0.45)
        warp = {'cumulus': 0.32, 'overcast': 0.22, 'strato': 0.3, 'night': 0.3}[kind]
        u2, v2 = u + warp * wx, v + warp * wz
        oct_ = 5 if kind == 'overcast' else 7
        n = fbm(u2, v2, seed, oct_, foot, gain=0.42 if kind == 'overcast' else 0.5)
        if kind == 'strato':
            n = 0.6 * n + 0.4 * fbm(u2 * 0.5, v2 * 1.8, seed + 3, 5, foot * 1.8)
        lo = {'cumulus': 0.62, 'overcast': 0.36, 'strato': 0.5, 'night': 0.55}[kind]
        t = n * 0.5 + 0.5
        thr = 1 - cover
        dens = sstep(thr - 0.04, thr + (0.22 if kind != 'overcast' else 0.35), t)
        if kind == 'cumulus':
            dens = np.power(dens, 0.7)
        oct_light = (u2, v2, oct_, lo)
    # lighting: compare the density a little way towards the sun
    sun = cfg.get('sun')
    lit, shade = lin(hexc(c['lit'])), lin(hexc(c['shade']))
    if sun is not None and oct_light is not None:
        s = unit(sun[0], max(sun[1], 2.0))
        sx, sz = s[0], s[2]
        ln = math.hypot(sx, sz) or 1.0
        u2, v2, o, _ = oct_light
        n2 = fbm(u2 + 0.12 * sx / ln, v2 + 0.12 * sz / ln, seed, o, foot)
        light = np.clip(0.55 + 3.0 * (n - n2), 0, 1)
    elif oct_light is not None:
        # no sun: lit from above, darker where thick
        light = np.clip(1.0 - 0.9 * dens, 0, 1)
    else:
        light = np.full_like(dens, 0.8)
    col = shade[None] + (lit - shade)[None] * light[:, None]
    # thick cores darker underneath
    col *= (1.0 - 0.28 * dens * (1 - light))[:, None]
    if sun is not None:
        s = unit(sun[0], sun[1])
        cs = np.clip(d @ s, 0, 1)
        if sun[1] < 20:
            # low sun: cloud colour from the sun's colour near it, the shade
            # colour away from it
            near = np.power(cs, 6)[:, None]
            col = col * (0.45 + 0.55 * near) + lin(hexc(sun[2]))[None] * (np.power(cs, 40) * 0.6)[:, None]
        # silver lining: thin edges glow towards the sun
        col += lin(hexc(sun[2]))[None] * (np.power(cs, 24) * (1 - dens) * dens * 2.5)[:, None]
    if kind == 'night':
        # lit from below by the city: the glow colour near the horizon
        g = glow(cfg, az, np.zeros_like(el))
        col = col + g * (0.6 * (1 - sstep(4, 30, el)))[:, None]
    # distance haze: far clouds melt into the horizon colour; none below the
    # horizon and fading out in the last few degrees above it
    haze = np.exp(-dist * c.get('haze', 0.11))[:, None]
    hcol = gradient(cfg, np.full_like(el, 1.0)) + glow(cfg, az, np.full_like(el, 1.0))
    col = col * haze + hcol * (1 - haze)
    alpha = dens * sstep(0.6, 6.0, el)
    return col, alpha


def shade_rows(args):
    name, W, H, y0, y1 = args
    cfg = COURSES[name]
    ys, xs = np.mgrid[y0:y1, 0:W].astype(F)
    az = ((xs + 0.5) / W - 0.5) * 360.0
    el = 90.0 - (ys + 0.5) / H * (90.0 - EL_MIN)
    azr, elr = np.radians(az), np.radians(el)
    d = np.stack([np.cos(elr) * np.sin(azr), np.sin(elr), np.cos(elr) * np.cos(azr)], -1).reshape(-1, 3).astype(F)
    az, el = az.reshape(-1), el.reshape(-1)
    pix = F(math.radians((90.0 - EL_MIN) / H))
    elc = np.maximum(el, 0)
    ec = np.radians(elc).reshape(-1)
    azr = np.radians(az)
    dc = np.stack([np.cos(ec) * np.sin(azr), np.sin(ec), np.cos(ec) * np.cos(azr)], -1).astype(F)
    sky = gradient(cfg, elc) + glow(cfg, az, elc)
    sun = cfg.get('sun')
    if sun is not None:
        s = unit(sun[0], sun[1])
        cs = np.clip(dc @ s, -1, 1)
        scol = lin(hexc(sun[2]))
        low = sun[1] < 20
        halo = 0.35 * np.power(np.clip(cs, 0, 1), 900) + (0.22 if low else 0.10) * np.power(np.clip(cs, 0, 1), 60) \
            + (0.20 if low else 0.05) * np.power(np.clip(cs, 0, 1), 6)
        sky = sky + scol[None] * halo[:, None]
    if 'clouds' in cfg:
        ccol, ca = clouds(cfg, d, az, el, pix)
        sky = sky * (1 - ca[:, None]) + ccol * ca[:, None]
    else:
        ca = np.zeros_like(el)
    if sun is not None and sun[2] and sun[3]:
        ang = np.degrees(np.arccos(np.clip(cs, -1, 1)))
        disk = 1 - sstep(0.24, 0.30, ang)
        k = disk * (1 - ca) * sstep(-0.3, 0.3, el - 0.0)
        sky = sky * (1 - k[:, None]) + (scol * 6.0)[None] * k[:, None]
    # below the horizon: the horizon haze, then the game's ground fill
    gnd = lin(np.array(cfg.get('ground', GROUND_DAY), F) / 255.0)
    b = sstep(0.0, 6.0, -el)[:, None]
    sky = sky * (1 - b) + gnd[None] * b
    return y0, sky.reshape(y1 - y0, W, 3)


def stars(img, cfg, seed):
    n = cfg.get('stars', 0)
    if not n:
        return
    H, W, _ = img.shape
    rng = np.random.default_rng(seed)
    z = rng.uniform(math.sin(math.radians(3)), 1, n)          # uniform over the sphere cap
    el = np.degrees(np.arcsin(z))
    az = rng.uniform(-180, 180, n)
    mag = rng.pareto(2.2, n) + 1
    b = np.minimum(mag / 6.0, 1.6) * 0.18
    b *= sstep(4, 28, el)                                      # city glow and haze low down
    tint = np.stack([1 - rng.uniform(0, 0.25, n), np.ones(n), 1 - rng.uniform(-0.05, 0.25, n)], -1)
    x = (az / 360 + 0.5) * W
    y = (90 - el) / (90 - EL_MIN) * H
    sx = 0.75 / np.maximum(np.cos(np.radians(el)), 0.08)       # wider rows near the zenith
    for dy in range(-2, 3):
        for dx in range(-6, 7):
            xi = np.floor(x).astype(int) + dx
            yi = np.floor(y).astype(int) + dy
            fx = (xi + 0.5 - x) / sx
            fy = (yi + 0.5 - y) / 0.75
            w = np.exp(-0.5 * (fx * fx + fy * fy)) / sx
            ok = (yi >= 0) & (yi < H) & (w > 1e-3)
            np.add.at(img, (yi[ok], xi[ok] % W), (b[ok] * w[ok])[:, None] * tint[ok])


def render(name, W, H):
    chunk = 32
    jobs = [(name, W, H, y, min(H, y + chunk)) for y in range(0, H, chunk)]
    img = np.zeros((H, W, 3), F)
    with ProcessPoolExecutor(max_workers=os.cpu_count()) as ex:
        for y0, rows in ex.map(shade_rows, jobs):
            img[y0:y0 + rows.shape[0]] = rows
    stars(img, COURSES[name], 1000 + len(name))
    out = srgb(img)
    # triangular dither: no banding in the long gradients
    rng = np.random.default_rng(7)
    out = out * 255 + rng.random(out.shape, dtype=F) - rng.random(out.shape, dtype=F)
    out = np.clip(np.rint(out), 0, 255).astype(np.uint8)
    if 'countryside' in COURSES[name]:
        import hd_countryside
        hd_countryside.composite(out, COURSES[name], EL_MIN)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--only', default='')
    ap.add_argument('--size', default='8192x2304')
    a = ap.parse_args()
    W, H = (int(v) for v in a.size.lower().split('x'))
    names = list(COURSES) + list(ALIASES)
    if a.only:
        names = [n for n in a.only.split(',') if n]
    os.makedirs(a.out, exist_ok=True)
    done = {}
    for n in names:
        src = ALIASES.get(n, n)
        if src not in COURSES:
            sys.exit('unknown course %s (have %s)' % (n, ', '.join(names)))
        t = time.time()
        if src not in done:
            done[src] = render(src, W, H)
        path = os.path.join(a.out, 'sky_%s.png' % n)
        Image.fromarray(done[src]).save(path, optimize=False, compress_level=6)
        # a rendered horizon replaces the game's ring of hills: the runtime drops
        # the ring for courses with a noring_<course>.png marker
        marker = os.path.join(a.out, 'noring_%s.png' % n)
        if 'countryside' in COURSES[src]:
            Image.new('RGBA', (1, 1), (0, 0, 0, 0)).save(marker)
        elif os.path.exists(marker):
            os.remove(marker)
        print('%s  %.1fs' % (path, time.time() - t))


if __name__ == '__main__':
    main()
