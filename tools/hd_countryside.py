"""Japanese countryside for an HD race sky (tools/hd_sky.py 'countryside' entry).

High Speed Ring gets a valley in the Japanese countryside on its horizon in
place of the game's ring of distant hills (the runtime drops the ring when
hd/noring_<course>.png exists): wooded foothills of cedar and broadleaf close
round the track, terraced paddies and farm hamlets with tiled roofs on their
lower slopes, ranges of mountains behind them fading blue into the haze, and
the valley opening on the side the start line faces onto a lone snow-capped
volcano.

It is rendered, not painted: a procedural height field (nested grids, finest
near the track) is ray-marched from the grid's eye height for every column of
the panorama, so the hills have true perspective, occlude each other, are lit
from the sky's own sun (normals from the height field, tree crowns and house
roofs included) and fade by aerial perspective with their distance and height.
The panorama mapping is hd_sky.py's (azimuth across, elevation down).

    layer = countryside(cfg, W, H, el_min)   # float RGBA, straight alpha, sRGB 0..1
"""
import math
import os
from concurrent.futures import ProcessPoolExecutor

import numpy as np

from hd_sky import vnoise, sstep, lin, srgb, hexc, unit

F = np.float32
SS = 2                 # supersampling, both ways
CAM_H = 10.0           # eye height above the valley floor (m)
R_EARTH = 6371000.0 * 7 / 6   # with standard refraction
D_NEAR, D_FAR, D_RATIO = 250.0, 160000.0, 1.0011

# nested height grids: (half span m, cell m); the march uses the finest that covers a distance
GRIDS = [(4200.0, 2.5), (13000.0, 8.0), (36000.0, 24.0), (170000.0, 90.0)]
BLEND = 0.12           # each grid hands over to the next over the last 12% of its reach


# ------------------------------------------------------------------ noise

def fbm(x, y, seed, scale, cell, octaves=9, gain=0.5, lac=2.03):
    """Value-noise fbm in about 0..1 at feature size `scale` (m); octaves finer
    than two grid cells are left out."""
    s = np.zeros_like(x, dtype=F)
    norm = 0.0
    amp, freq = 1.0, 1.0
    for o in range(octaves):
        if scale / freq < 2.0 * cell and o > 0:
            break
        s += F(amp) * vnoise(x / scale * freq + 17.3 * o, y / scale * freq - 9.1 * o, seed + 101 * o)
        norm += amp
        amp *= gain
        freq *= lac
    return s / F(norm)


def ridged(x, y, seed, scale, cell, octaves=9):
    """Ridged multifractal in 0..1: sharp crests, smooth valleys."""
    s = np.zeros_like(x, dtype=F)
    w = np.ones_like(x, dtype=F)
    norm = 0.0
    amp, freq = 1.0, 1.0
    for o in range(octaves):
        if scale / freq < 2.0 * cell and o > 0:
            break
        n = vnoise(x / scale * freq + 31.7 * o, y / scale * freq + 5.3 * o, seed + 57 * o)
        r = 1.0 - np.abs(2.0 * n - 1.0)
        r = r * r
        s += F(amp) * r * w
        w = np.clip(r * 1.6, 0, 1)
        norm += amp
        amp *= 0.48
        freq *= 2.07
    return s / F(norm * 0.62)


def box(a, r):
    """Box blur of radius r cells (separable, edge-clamped)."""
    if r < 1:
        return a
    for ax in (0, 1):
        p = np.pad(a, [(r + 1, r) if k == ax else (0, 0) for k in (0, 1)], mode='edge')
        c = np.cumsum(p, axis=ax, dtype=np.float64)
        n = a.shape[ax]
        hi = np.take(c, np.arange(2 * r + 1, 2 * r + 1 + n), axis=ax)
        lo = np.take(c, np.arange(0, n), axis=ax)
        a = ((hi - lo) / (2 * r + 1)).astype(F)
    return a


def _rand(ix, iy, seed):
    h = (ix * np.int64(73856093) ^ iy * np.int64(19349663) ^ np.int64(seed) * np.int64(83492791)) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * np.int64(1274126177)) & 0xFFFFFFFF
    h = h ^ (h >> 16)
    return (h & 0xFFFFFF).astype(F) / F(0xFFFFFF)


# ------------------------------------------------------------------ terrain

def _dir(az):
    a = math.radians(az)
    return math.sin(a), math.cos(a)


def ground(X, Z, cell, cfg):
    """Bare ground height (m) and the valley-opening weight (1 toward the volcano)."""
    front = cfg['front']
    r = np.sqrt(X * X + Z * Z) + F(1e-3)
    az = np.degrees(np.arctan2(X, Z))
    # the valley opens toward the volcano: hills and ranges low in that direction
    da = (az - (front + cfg['volcano_az']) + 180) % 360 - 180
    gap = np.exp(-0.5 * (da / 17.0) ** 2).astype(F)
    # the bowl the track sits in: radius changes round the horizon (noise on a circle)
    cx, cz = np.sin(np.radians(az)) * 3.0, np.cos(np.radians(az)) * 3.0
    rb = 1050.0 + 900.0 * vnoise(cx + 40.0, cz + 40.0, 7) + 2600.0 * gap
    h = 3.0 * (fbm(X, Z, 3, 420.0, cell, 4) - 0.5)
    # foothills: rounded, wooded, 80..480 m
    foot = sstep(rb, rb + 1900.0, r) * (1 - 0.85 * gap)
    hill = fbm(X, Z, 11, 1500.0, cell, 7)
    hill = np.clip(hill * 1.45 - 0.25, 0, None) ** 1.35
    h += foot * (70.0 + 520.0 * hill + 60.0 * ridged(X, Z, 13, 700.0, cell, 6))
    # the mountains behind: sharp ridges, 400..1500 m
    mtn = sstep(3800.0, 11000.0, r) * (1 - 0.92 * gap)
    h += mtn * (250.0 + 1150.0 * (0.5 * ridged(X, Z, 21, 5200.0, cell) + 0.9 * fbm(X, Z, 23, 4200.0, cell) ** 1.6))
    # the far ranges
    far = sstep(16000.0, 34000.0, r) * (1 - 0.6 * gap)
    h += far * (500.0 + 1700.0 * (0.5 * ridged(X, Z, 29, 13000.0, cell) + 0.9 * fbm(X, Z, 31, 11000.0, cell) ** 1.6))
    # the volcano: concave cone, summit crater, gullies down the upper slopes
    vx, vz = _dir(front + cfg['volcano_az'])
    vd = cfg['volcano_dist']
    dx, dz = X - vx * vd, Z - vz * vd
    R = np.sqrt(dx * dx + dz * dz)
    t = np.clip(1.0 - R / 24000.0, 0, 1)
    cone = 3700.0 * t ** 2.1
    ang = np.arctan2(dx, dz)
    gul = (vnoise(ang * 38.0, R / 900.0, 91) - 0.5) * 120.0 * sstep(0.35, 0.8, t)
    cone = cone + gul
    cone = np.where(R < 350.0, cone - 90.0 * (1 - (R / 350.0) ** 2), cone)   # crater
    h = np.maximum(h, cone)
    return h.astype(F), gap, cone


def terrain(cfg, grid, r0, r1):
    """Rows r0..r1 of one grid: final height (m) and lit colour (linear)."""
    half, cell = grid
    n = int(round(2 * half / cell))
    P = 3
    rows = np.arange(r0 - P, r1 + P)
    cols = np.arange(-P, n + P)
    X, Z = np.meshgrid((-half + (cols + 0.5) * cell).astype(F), (-half + (rows + 0.5) * cell).astype(F))
    g, gap, cone = ground(X, Z, cell, cfg)
    gz, gx = np.gradient(g, cell)
    slope = np.sqrt(gx * gx + gz * gz)
    h = g.copy()
    rng_seed = 5
    near = cell < 4.0

    # --- materials (albedo, linear)
    alb = np.empty(X.shape + (3,), F)
    # valley meadow / paddy green
    paddy_a, paddy_b = lin(hexc('5b8530')), lin(hexc('76a03e'))
    m = fbm(X, Z, 41, 90.0, cell, 4)
    alb[:] = paddy_a + (paddy_b - paddy_a) * m[..., None]
    # forest: cedar (dark, blue-green) and broadleaf (warmer) in patches
    cedar, broad, broad2 = lin(hexc('1b301d')), lin(hexc('2f5224')), lin(hexc('45672a'))
    patch = sstep(0.42, 0.58, fbm(X, Z, 43, 380.0, cell, 5))
    fcol = cedar + (broad - cedar) * patch[..., None]
    fcol = fcol + (broad2 - fcol) * (sstep(0.55, 0.8, fbm(X, Z, 47, 60.0, cell, 4)) * patch * 0.6)[..., None]
    forest = sstep(12.0, 45.0, g) * (1 - sstep(1.3, 2.0, slope))
    # terraced paddies on the gentle lower slopes, in patches
    terr = sstep(0.5, 0.62, fbm(X, Z, 51, 500.0, cell, 4)) * sstep(8.0, 20.0, g) * (1 - sstep(110.0, 150.0, g)) \
        * (1 - sstep(0.18, 0.32, slope)) * (1 - gap)
    forest = forest * (1 - sstep(0.2, 0.5, terr))
    # rock on the steep faces, bare volcanic ash and snow on the cone
    rock = lin(hexc('6d675b'))
    steep = sstep(1.3, 2.0, slope) * sstep(300.0, 700.0, g)
    ash, snow = lin(hexc('5b4a4c')), lin(hexc('f4f7fb'))
    above = (cone >= g - 1.0)
    ashw = (sstep(1500.0, 2100.0, cone) * above).astype(F)
    streak = vnoise(np.arctan2(X - _dir(cfg['front'] + cfg['volcano_az'])[0] * cfg['volcano_dist'],
                               Z - _dir(cfg['front'] + cfg['volcano_az'])[1] * cfg['volcano_dist']) * 90.0,
                    g / 160.0, 97)
    snoww = (sstep(2450.0 + 500.0 * streak, 2650.0 + 500.0 * streak, cone) * above).astype(F)
    forest = forest * (1 - ashw)
    if near:   # hamlets clear the trees round them
        vill = sstep(0.62, 0.74, fbm(X, Z, 81, 520.0, cell, 4)) * (1 - sstep(60.0, 90.0, g)) \
            * (1 - sstep(0.22, 0.35, slope)) * (1 - gap * 0.7)
        forest = forest * (1 - sstep(0.15, 0.5, vill))

    # canopy: the forest stands 14 m above the ground; near the track it has crowns
    if near or cell < 10.0:
        crowns = fbm(X, Z, 61, 9.0, cell, 3) if near else np.full_like(X, 0.5)
        crowns = np.clip(crowns * 1.6 - 0.3, 0, 1)
    else:
        crowns = np.full_like(X, 0.5)
    h = h + forest * (10.0 + 9.0 * crowns)
    alb = alb + (fcol * (0.75 + 0.5 * crowns[..., None]) - alb) * forest[..., None]

    if near:
        # terraces: the slope stepped into 2.2 m benches with bright bunds
        step = 2.2
        q = np.floor(g / step) * step
        frac = (g - q) / step
        bench = q + step * sstep(0.88, 1.0, frac)
        tw = sstep(0.25, 0.6, terr)
        h = h + (bench - g) * tw
        flood = sstep(0.5, 0.7, fbm(X, Z, 53, 70.0, cell, 3))
        tcol = paddy_b * 1.05 + (lin(hexc('9cc0c8')) - paddy_b * 1.05) * (flood * 0.55)[..., None]
        tcol = tcol + (lin(hexc('a7b56a')) - tcol) * sstep(0.85, 0.95, frac)[..., None]
        alb = alb + (tcol - alb) * tw[..., None]
        # paddies on the valley floor: fields in a grid with bunds, some flooded
        fx, fz = X / 34.0, Z / 62.0
        ix, iz = np.floor(fx), np.floor(fz)
        u, v = fx - ix, fz - iz
        fr = _rand(ix.astype(np.int64), iz.astype(np.int64), 71)
        valley = (1 - sstep(4.0, 12.0, g)) * (1 - sstep(0.06, 0.12, slope))
        fcolr = paddy_a + (paddy_b - paddy_a) * fr[..., None]
        fcolr = np.where((fr > 0.9)[..., None], lin(hexc('8eaab0')), fcolr)    # flooded, sky in the water
        fcolr = np.where((fr < 0.1)[..., None], lin(hexc('b9b06a')), fcolr)     # ripening
        bund = (np.minimum(np.minimum(u, 1 - u) * 34.0, np.minimum(v, 1 - v) * 62.0) < 1.2)
        fcolr = np.where(bund[..., None], lin(hexc('8c9a5c')), fcolr)
        alb = alb + (fcolr - alb) * valley[..., None]

        # hamlets: farmhouses with hipped / gabled tiled roofs on the valley floor and lower slopes
        L = 30.0
        hx, hz = np.floor(X / L), np.floor(Z / L)
        hi_x, hi_z = hx.astype(np.int64), hz.astype(np.int64)
        r1_, r2_, r3_, r4_ = (_rand(hi_x, hi_z, s) for s in (101, 103, 107, 109))
        cxh = (hx + 0.5 + (r1_ - 0.5) * 0.3) * L
        czh = (hz + 0.5 + (r2_ - 0.5) * 0.3) * L
        rot = r3_ > 0.5
        lx, lz = np.where(rot, Z - czh, X - cxh), np.where(rot, X - cxh, Z - czh)
        hw, hd = 7.5 + 3.0 * r4_, 5.0 + 1.5 * r1_
        inside = (np.abs(lx) < hw) & (np.abs(lz) < hd) & (r2_ < vill * 0.85)
        # house base from the ground at its centre (blurred ground stands in)
        base = box(g, max(1, int(6.0 / cell)))
        wall = 3.2 + 1.5 * (r3_ > 0.8)
        roof = wall + 3.6 * (1 - np.abs(lz) / hd) * (1 + 0.2 * (np.abs(lx) > hw - 1.2))
        hip = np.minimum(roof, wall + 3.6 * (hw - np.abs(lx)) / 3.0)        # hipped ends on some
        roof = np.where(r4_ > 0.55, hip, roof)
        hh = base + np.maximum(roof, wall)
        h = np.where(inside, np.maximum(h, hh), h)
        rc = np.where((r1_ < 0.7)[..., None], lin(hexc('3f4650')),             # grey kawara
                      np.where((r1_ < 0.88)[..., None], lin(hexc('3d4f66')),     # blue glazed
                               lin(hexc('6a3a2e'))))                            # red-brown
        on_roof = inside & ((hh - base) > wall + 0.2)
        alb = np.where(on_roof[..., None], rc, alb)
        alb = np.where((inside & ~on_roof)[..., None], lin(hexc('c9c1b0')), alb)
        alb = np.where((inside[..., None]) & (r3_ > 0.85)[..., None] & (~on_roof)[..., None],
                       lin(hexc('6a4c33')), alb)

    alb = alb + (rock - alb) * (steep * (1 - forest))[..., None]
    alb = alb + (ash - alb) * ashw[..., None]
    alb = alb + (snow - alb) * snoww[..., None]

    # --- light: sun + sky + bounce, ambient occlusion from the local hollow
    hz_, hx_ = np.gradient(h, cell)
    nrm = np.stack([-hx_, np.ones_like(h), -hz_], -1)
    nrm /= np.linalg.norm(nrm, axis=-1, keepdims=True)
    sun = unit(*cfg['sun_dir'])
    ndl = np.clip(nrm @ sun, 0, None)
    sky_amb = nrm[..., 1] * 0.5 + 0.5
    rad = max(1, int(round(40.0 / cell)))
    cav = np.clip((box(h, rad) - h) / (6.0 + cell * 0.5), -1, 1)
    ao = np.clip(1.0 - 0.45 * cav, 0.45, 1.15)
    if near:
        ao *= np.clip(1.0 - 0.6 * np.clip((box(h, 2) - h) / 3.0, 0, 1), 0.4, 1)   # crown gaps, eaves
    sunc = lin(hexc('fff4df')) * 2.1
    skyc = lin(hexc('a9c8ec')) * 0.55
    bounce = lin(hexc('8a9a6a')) * 0.12
    light = ndl[..., None] * sunc + (sky_amb * ao)[..., None] * skyc + ((1 - sky_amb) * ao)[..., None] * bounce
    col = alb * light
    return h[P:-P, P:-P], col[P:-P, P:-P].astype(F)


def _terrain_job(a):
    cfg, gi, r0, r1 = a
    h, c = terrain(cfg, GRIDS[gi], r0, r1)
    return gi, r0, h, c.astype(np.float16)


def build_grids(cfg):
    grids = []
    jobs = []
    for gi, (half, cell) in enumerate(GRIDS):
        n = int(round(2 * half / cell))
        grids.append((np.empty((n, n), F), np.empty((n, n, 3), np.float16)))
        for r0 in range(0, n, 96):
            jobs.append((cfg, gi, r0, min(n, r0 + 96)))
    with ProcessPoolExecutor(max_workers=os.cpu_count()) as ex:
        for gi, r0, h, c in ex.map(_terrain_job, jobs, chunksize=1):
            grids[gi][0][r0:r0 + h.shape[0]] = h
            grids[gi][1][r0:r0 + h.shape[0]] = c
    return grids


def _bilerp(a, half, cell, X, Z):
    n = a.shape[0]
    fx = np.clip((X + half) / cell - 0.5, 0, n - 1.001)
    fz = np.clip((Z + half) / cell - 0.5, 0, n - 1.001)
    ix, iz = fx.astype(np.int32), fz.astype(np.int32)
    tx, tz = fx - ix, fz - iz
    if a.ndim == 3:
        tx, tz = tx[..., None], tz[..., None]
    a00, a01 = a[iz, ix].astype(F), a[iz, ix + 1].astype(F)
    a10, a11 = a[iz + 1, ix].astype(F), a[iz + 1, ix + 1].astype(F)
    return (a00 + (a01 - a00) * tx) + ((a10 + (a11 - a10) * tx) - (a00 + (a01 - a00) * tx)) * tz


def _sample(grids, X, Z, d, colour):
    """Height (or colour) at world X, Z from the finest grid covering distance d, blended at hand-overs."""
    k = 1 if not colour else 3
    out = np.zeros(X.shape + ((3,) if colour else ()), F)
    wsum = np.zeros(X.shape, F)
    lo = 0.0
    for gi, (half, cell) in enumerate(GRIDS):
        reach = half * 0.92
        last = gi == len(GRIDS) - 1
        w = np.ones_like(d) if last else 1 - sstep(reach * (1 - BLEND), reach, d)
        w = w * (1 - wsum)
        sel = (w > 1e-4) & (d >= lo * (1 - BLEND) - 1)
        if sel.any():
            v = _bilerp(grids[gi][1 if colour else 0], half, cell, X[sel], Z[sel])
            if colour:
                out[sel] += v * w[sel][:, None]
            else:
                out[sel] += v * w[sel]
            wsum[sel] += w[sel]
        lo = reach
    return out


def countryside(cfg, W, H, el_min):
    """RGBA float layer (rows x W x 4, straight alpha, sRGB) and the row it starts at."""
    cs = cfg['countryside']
    cs = dict(cs, sun_dir=cfg['sun'][:2])
    grids = build_grids(cs)
    el0, el1 = -3.0, cs.get('el_top', 14.0)
    y0 = int(math.floor((90.0 - el1) / (90.0 - el_min) * H))
    y1 = int(math.ceil((90.0 - el0) / (90.0 - el_min) * H))
    Wc, Hc = W * SS, (y1 - y0) * SS
    row_el = (90.0 - (y0 + (np.arange(Hc) + 0.5) / SS) / H * (90.0 - el_min)).astype(np.float64)
    col_az = ((np.arange(Wc) + 0.5) / Wc - 0.5) * 360.0
    dists = D_NEAR * D_RATIO ** np.arange(int(math.log(D_FAR / D_NEAR) / math.log(D_RATIO)) + 1)
    S = len(dists)
    drop = (dists * dists / (2 * R_EARTH)).astype(F)
    haze = lin(hexc(cs.get('haze', 'cfe3ee')))
    haze_d = cs.get('haze_dist', 30000.0)
    rgba = np.zeros((Hc, Wc, 4), F)
    CH = 256
    for c0 in range(0, Wc, CH):
        az = np.radians(col_az[c0:c0 + CH])
        sx, sz = np.sin(az).astype(F), np.cos(az).astype(F)
        D = dists[:, None].astype(F)
        X, Z = D * sx[None, :], D * sz[None, :]
        Db = np.broadcast_to(D, X.shape)
        hgt = _sample(grids, X, Z, Db, False)
        el = np.degrees(np.arctan2(hgt - drop[:, None] - CAM_H, D))
        cm = np.maximum.accumulate(el, axis=0)
        # first step whose running-max elevation reaches each row
        hit = np.empty((Hc, X.shape[1]), np.int64)
        for j in range(X.shape[1]):
            hit[:, j] = np.searchsorted(cm[:, j], row_el, side='left')
        m = hit < S
        if not m.any():
            continue
        jj = np.broadcast_to(np.arange(X.shape[1])[None, :], hit.shape)[m]
        si = hit[m]
        d = dists[si].astype(F)
        hx, hz = d * sx[jj], d * sz[jj]
        col = _sample(grids, hx, hz, d, True)
        # aerial perspective: thinner haze higher up
        hh = hgt[si, jj]
        dens = np.exp(-np.clip(0.5 * (hh + CAM_H), 0, None) / 2200.0)
        T = np.exp(-d / haze_d * dens)[:, None]
        col = col * T + haze * (1 - T)
        out = np.zeros((m.sum(), 4), F)
        out[:, :3] = col
        out[:, 3] = 1
        blk = rgba[:, c0:c0 + CH]
        blk[m] = out
        rgba[:, c0:c0 + CH] = blk
    # downsample in linear, premultiplied, then to sRGB
    r = rgba.reshape(Hc // SS, SS, Wc // SS, SS, 4).mean(axis=(1, 3))
    a = r[..., 3:4]
    rgb = np.where(a > 1e-4, r[..., :3] / np.maximum(a, 1e-4), 0)
    out = np.concatenate([srgb(rgb), a], -1).astype(F)
    return out, y0


def composite(img_u8, cfg, el_min):
    """Lay the countryside over an sRGB uint8 panorama (H x W x 3), in place."""
    H, W, _ = img_u8.shape
    layer, y0 = countryside(cfg, W, H, el_min)
    h = layer.shape[0]
    y1 = min(H, y0 + h)
    region = img_u8[y0:y1].astype(F) / 255.0
    a = layer[:y1 - y0, :, 3:4]
    region = region * (1 - a) + layer[:y1 - y0, :, :3] * a
    rng = np.random.default_rng(9)
    region = region * 255 + rng.random(region.shape, dtype=F) - rng.random(region.shape, dtype=F)
    img_u8[y0:y1] = np.clip(np.rint(region), 0, 255).astype(np.uint8)
