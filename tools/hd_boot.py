"""The opening screens redrawn from scratch: the publisher card, the NOTICE
screen and the title screen (runtime/front_end.cpp FE_TITLE).

  <sony key>.png            "... Presents" in crisp white on transparent (the
                            boot EXE's 640x480 4-bit picture be7f19a5ad34b160)
  <notice key>.png, _l, _r  the NOTICE text over a blurred, blue-graded night
                            street (picture 83503b07943f1484), with widescreen
                            side strips
  ui_fe_title.png           the title backdrop: a city street at night, wet
                            asphalt mirroring the towers, light trails (16:9)
  ui_gt_logo.png            the GT emblem (blue G, red T), alpha; --logo PATH uses a
                            supplied picture instead (cropped, white keyed out)
  refmean.txt               the original pictures' mean colours, so the game's
                            palette fades carry over to the new art

    py -3.12 tools/hd_boot.py build/bin/hd [--size 2560x1440]

Nothing here comes from the game's pictures (only their mean colours).
"""
import argparse
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hd_scenes as hs  # noqa: E402

F32 = np.float32
FONTS = os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'Fonts')

SONY_KEY = 'be7f19a5ad34b160'
NOTICE_KEY = '83503b07943f1484'
# mean colour of each original picture's visible texels at full brightness
REFMEAN = {SONY_KEY: (233.08, 244.29, 244.29), NOTICE_KEY: (96.0, 91.0, 117.0)}


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def font(name, size, variation=None):
    f = ImageFont.truetype(os.path.join(FONTS, name), size)
    if variation:
        try:
            f.set_variation_by_name(variation)
        except Exception:
            pass
    return f


# ------------------------------------------------------------------ city street at night


def city(W, H, seed=5):
    """A city street at night from low down: towers with lit windows in three
    hazy layers, a wet road in perspective mirroring them, street lamps, and
    red / white light trails down the road."""
    rng = np.random.default_rng(seed)
    ys, xs = np.mgrid[0:H, 0:W].astype(F32)
    u = (xs + 0.5) / W
    v = (ys + 0.5) / H
    hz = 0.60
    img = np.zeros((H, W, 3), F32)
    # sky: navy, a warm haze of city light over the horizon
    t = np.clip((hz - v) / hz, 0, 1)
    img[:] = (np.array([0.06, 0.06, 0.12], F32) * (1 - t[..., None]) ** 2 + np.array([0.004, 0.008, 0.03], F32))
    haze = np.exp(-((v - hz) / 0.16) ** 2) * (0.6 + 0.4 * np.exp(-((u - 0.55) / 0.35) ** 2))
    img += haze[..., None] * np.array([0.10, 0.06, 0.09], F32)
    # towers: three layers, far to near; per column which building, per pixel window grid
    layers = [  # (count, min h, max h, base brightness, window brightness, haze)
        (46, 0.06, 0.20, 0.018, 0.35, 0.55),
        (26, 0.12, 0.38, 0.012, 0.75, 0.30),
        (12, 0.25, 0.62, 0.008, 1.10, 0.08),
    ]
    sky_col = img.copy()
    for li, (n, h0, h1, base, wb, hz_amt) in enumerate(layers):
        edges = np.sort(rng.uniform(-0.05, 1.05, n + 1))
        # keep the middle of the street open on the nearest layer
        tops = rng.uniform(h0, h1, n)
        if li == 2:
            mid = (edges[:-1] + edges[1:]) / 2
            tops = np.where(np.abs(mid - 0.56) < 0.14, tops * 0.15, tops)
        idx = np.clip(np.searchsorted(edges, u[0]) - 1, 0, n - 1)
        top_v = hz - tops[idx]                          # per column
        bx0 = edges[idx]
        inb = v < hz
        inb &= v > top_v[None, :]
        # windows: cells in building-local units
        cw = 0.0045 + 0.002 * li
        ch = 0.010 + 0.004 * li
        lx = (u - bx0[None, :]) / cw
        ly = (v - top_v[None, :]) / ch
        cx = np.floor(lx)
        cy = np.floor(ly)
        fx = lx - cx
        fy = ly - cy
        pane = (fx > 0.25) & (fx < 0.8) & (fy > 0.3) & (fy < 0.8) & (cy >= 1)
        h = np.sin(cx * 12.9898 + cy * 78.233 + idx[None, :] * 37.719 + li * 11.0) * 43758.5453
        h = h - np.floor(h)
        lit = pane & (h < 0.38 + 0.1 * li)
        warm = (h * 7.0) % 1.0
        wcol = np.stack([0.95 + 0 * warm, 0.70 + 0.25 * warm, 0.35 + 0.55 * warm * warm], -1)
        b = np.zeros((H, W, 3), F32) + np.array([base, base * 1.05, base * 1.5], F32)
        b += (lit[..., None] * wcol * wb * (0.5 + 0.5 * h[..., None]))
        b = b * (1 - hz_amt) + sky_col * hz_amt
        img = np.where(inb[..., None], b, img)
        # red aviation lights on the tallest
        if li >= 1:
            for k in range(n):
                if tops[k] > h0 + 0.7 * (h1 - h0):
                    ax = (edges[k] + edges[k + 1]) / 2
                    ay = hz - tops[k] - 0.006
                    g = np.exp(-(((u - ax) * W / H) ** 2 + (v - ay) ** 2) / 0.000012)
                    img += g[..., None] * np.array([1.6, 0.1, 0.05], F32)
    # street: perspective, wet
    below = v > hz
    z = np.where(below, 1.0 / np.maximum(v - hz, 1e-4), 1e4)
    vpx = 0.56
    x = (u - vpx) * z * 1.4
    road = np.abs(x) < 7.0
    n = hs.fbm(x * 3, z * 3, 1.0, seed=3)
    asphalt = np.where(road, 0.012 + 0.006 * n, 0.02 + 0.006 * n)
    ground = np.stack([asphalt, asphalt, asphalt * 1.2], -1)
    # mirror of the scene above the horizon, rippled and blurred
    my = np.clip(2 * hz - v + 0.004 * hs.fbm(x * 8, z * 2, 1.0, seed=9), 0, hz - 1e-3)
    myi = np.clip((my * H).astype(int), 0, H - 1)
    refl = img[myi, xs.astype(int)]
    # streaked vertically, as a wet road smears reflections
    refl_im = Image.fromarray((np.clip(refl, 0, 1) * 255).astype(np.uint8))
    refl_im = refl_im.resize((W // 2, max(8, H // 40)), Image.BILINEAR).resize((W, H), Image.BICUBIC)
    refl = np.asarray(refl_im.filter(ImageFilter.GaussianBlur(H * 0.002)), F32) / 255
    wet = 0.55 * np.clip(1 - (v - hz) / 0.5, 0.2, 1)[..., None]
    ground = ground + refl * wet
    # lane marks
    dash = (np.abs(np.abs(x) - 2.4) < 0.08) & (np.floor(z * 0.12) % 2 == 0) & below
    ground = np.where(dash[..., None], ground + 0.08, ground)
    img = np.where(below[..., None], ground, img)
    # light trails down the road
    for lx, col in [(-4.2, (1.0, 0.1, 0.05)), (-3.6, (1.0, 0.2, 0.08)), (-1.2, (1.0, 0.9, 0.75)), (-0.6, (0.9, 0.9, 1.0)),
                    (1.0, (1.0, 0.1, 0.05)), (1.6, (1.0, 0.3, 0.1)), (3.7, (0.95, 0.92, 1.0)), (4.3, (1.0, 0.8, 0.5))]:
        d = np.abs(x - lx)
        w = 0.04 + 0.015 * rng.random()
        tr = (np.exp(-(d / w) ** 2) + 0.2 * np.exp(-(d / (w * 6)) ** 2)) * np.clip(1.2 - z / 160, 0, 1) * below
        img += tr[..., None] * np.array(col, F32) * 1.3
    # street lamps both sides, glow above and pools of light below
    for side in (-1, 1):
        for k in range(7):
            zz = 6 + k * 9
            lx = side * 8.0
            sx = vpx + lx / (zz * 1.4)
            sy_base = hz + 1.0 / zz
            sy_top = hz - 5.5 / (zz * 1.4) * (W / H) * 0.56
            if not (-0.05 < sx < 1.05):
                continue
            pole = (np.abs(u - sx) < 0.0012 + 0.006 / zz) & (v > sy_top) & (v < sy_base)
            img = np.where(pole[..., None], img * 0.25, img)
            r = 0.004 + 0.06 / zz
            g = np.exp(-(((u - sx) * W / H) ** 2 + (v - sy_top) ** 2) / (r * r))
            img += g[..., None] * np.array([1.4, 1.1, 0.75], F32)
            pool = np.exp(-(((x - lx * 0.9) / 3.0) ** 2) - ((z - zz) / 3.0) ** 2) * below * 0.18
            img += pool[..., None] * np.array([1.0, 0.8, 0.55], F32)
    # bloom
    hi = np.clip(img - 0.6, 0, None)
    bl = Image.fromarray((np.clip(hi / 2.0, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(H * 0.012))
    img += np.asarray(bl, F32) / 255 * 1.2
    # vignette, tone curve, grain
    rr = np.hypot((u - 0.5) * 1.4, (v - 0.5) * 1.2)
    img *= (1 - 0.5 * smooth((rr - 0.35) / 0.7))[..., None]
    img = img / (1 + img) * 1.3
    img += rng.standard_normal((H, W, 1)).astype(F32) * 0.004
    return np.clip(img, 0, 1) ** (1 / 1.05)


def to_im(a):
    return Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8))


# ------------------------------------------------------------------ cards


def split_sides(im, out, stem, side_gain=1.0):
    """4:3 middle + side strips; side_gain matches the strips to the middle,
    which the renderer scales by the game's palette (refmean)."""
    w, H = im.size
    cw = int(round(H * 4 / 3))
    x0 = (w - cw) // 2
    im.crop((x0, 0, x0 + cw, H)).save(os.path.join(out, stem + '.png'))

    def gain(p):
        return p if side_gain == 1.0 else to_im(np.asarray(p, F32) / 255 * side_gain)
    gain(im.crop((0, 0, x0, H))).save(os.path.join(out, stem + '_l.png'))
    gain(im.crop((x0 + cw, 0, w, H))).save(os.path.join(out, stem + '_r.png'))
    return x0, cw


def sony_card(out, H):
    """White text on transparent, 4:3 (the bars are black anyway)."""
    W = int(round(H * 4 / 3))
    ss = 2
    im = Image.new('RGBA', (W * ss, H * ss), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    f = font('arialbd.ttf', int(H * ss * 0.062))
    lines = ['Sony Computer Entertainment America', 'Presents']
    y = H * ss * 0.455
    for ln in lines:
        w = d.textlength(ln, font=f)
        d.text(((W * ss - w) / 2, y), ln, font=f, fill=(244, 250, 252, 255), anchor='lm')
        y += H * ss * 0.068
    im.resize((W, H), Image.LANCZOS).save(os.path.join(out, SONY_KEY + '.png'))


def notice_card(out, W, H, street):
    """The NOTICE text over the street scene, blurred and graded blue."""
    base = to_im(street).resize((W, H), Image.LANCZOS).filter(ImageFilter.GaussianBlur(H * 0.006))
    a = np.asarray(base, F32) / 255
    lum = a @ np.array([0.3, 0.55, 0.15], F32)
    blue = lum[..., None] * np.array([0.55, 0.62, 1.35], F32) + a * 0.25
    blue = blue * 0.75
    im = to_im(blue).convert('RGBA')
    ov = Image.new('RGBA', im.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)
    cw = H * 4 / 3
    x0 = (W - cw) / 2
    # darker band behind the text
    d.rectangle([0, H * 0.16, W, H * 0.86], fill=(2, 4, 16, 110))
    ov = ov.filter(ImageFilter.GaussianBlur(H * 0.04))
    im = Image.alpha_composite(im, ov)
    d = ImageDraw.Draw(im)
    head = font('bahnschrift.ttf', int(H * 0.085), 'Bold Condensed')
    body = font('bahnschrift.ttf', int(H * 0.064), 'Bold Condensed')
    hx = x0 + cw * 0.5
    hy = H * 0.195
    d.text((hx + H * 0.004, hy + H * 0.005), 'NOTICE', font=head, fill=(0, 0, 0, 160), anchor='mm')
    d.text((hx, hy), 'NOTICE', font=head, fill=(255, 196, 18, 255), anchor='mm')
    hw = d.textlength('NOTICE', font=head)
    d.rectangle([hx - hw / 2, hy + H * 0.048, hx + hw / 2, hy + H * 0.056], fill=(255, 196, 18, 255))
    lines = ['All manufacturers, cars, names, brands', 'and associated imagery featured in this',
             'game are trade marks and/or copyright', 'material of their respective owners.', 'All rights reserved.']
    tx = x0 + cw * 0.105
    y = H * 0.36
    for ln in lines:
        d.text((tx + H * 0.003, y + H * 0.004), ln, font=body, fill=(0, 0, 0, 170), anchor='lm')
        d.text((tx, y), ln, font=body, fill=(238, 240, 248, 255), anchor='lm')
        y += H * 0.1
    split_sides(im.convert('RGB'), out, NOTICE_KEY, side_gain=4.8)


# ------------------------------------------------------------------ the GT emblem


def gt_logo(out, H=1024):
    """Blue G and red T, italic, each with a thin dark outline; alpha."""
    ss = 3
    S = H * ss
    W = int(S * 1.6)
    im = Image.new('RGBA', (W, S), (0, 0, 0, 0))
    shear = 0.24

    def P(x, y):   # design units (0..1000 tall, y down) -> px with italic shear
        k = S / 1000
        return ((x + (1000 - y) * shear) * k, y * k)

    def ring(cx, cy, ro, ri, a0, a1, n=96):
        pts = [P(cx + ro * math.cos(math.radians(a)), cy - ro * math.sin(math.radians(a)))
               for a in np.linspace(a0, a1, n)]
        pts += [P(cx + ri * math.cos(math.radians(a)), cy - ri * math.sin(math.radians(a)))
                for a in np.linspace(a1, a0, n)]
        return pts

    blue, red = (20, 52, 230, 255), (205, 8, 14, 255)
    edge = (8, 10, 24, 255)
    d = ImageDraw.Draw(im)
    # G: a thick arc open to the right, a flat top running right, a hooked inner bar
    g_arc = ring(420, 520, 420, 245, 90, 312)
    g_top = [P(410, 100), P(770, 100), P(715, 275), P(410, 275)]
    g_bar = [P(470, 520), P(670, 520), P(605, 940), P(405, 940)]
    t_bar = [P(820, 100), P(1300, 100), P(1245, 275), P(765, 275)]
    t_stem = [P(945, 275), P(1125, 275), P(995, 940), P(815, 940)]
    o = S * 0.012
    for poly, col in [(g_arc, blue), (g_top, blue), (g_bar, blue), (t_bar, red), (t_stem, red)]:
        d.polygon(poly, fill=edge)
        d.line(poly + [poly[0]], fill=edge, width=int(o * 2), joint='curve')
    for poly, col in [(g_arc, blue), (g_top, blue), (g_bar, blue)]:
        d.polygon(poly, fill=col)
    for poly, col in [(t_bar, red), (t_stem, red)]:
        d.polygon(poly, fill=col)
    # a soft sheen across the top of each piece
    a = np.asarray(im, F32)
    yy = np.linspace(0, 1, S)[:, None]
    sheen = 1.0 + 0.22 * np.exp(-((yy - 0.18) / 0.12) ** 2) - 0.12 * smooth((yy - 0.6) / 0.4)
    a[..., :3] = np.clip(a[..., :3] * sheen[..., None] + (a[..., :3] > 60) * 18 * np.exp(-((yy - 0.15) / 0.06) ** 2)[..., None], 0, 255)
    im = Image.fromarray(a.astype(np.uint8), 'RGBA')
    bbox = im.getbbox()
    im = im.crop(bbox)
    im = im.resize((im.size[0] // ss, im.size[1] // ss), Image.LANCZOS)
    im.save(os.path.join(out, 'ui_gt_logo.png'))
    print('logo', im.size)


def logo_from(path, out, H=1024):
    """A supplied emblem picture (transparent background) as ui_gt_logo.png,
    cropped to its edges, at most H pixels tall."""
    im = Image.open(path).convert('RGBA')
    a = np.asarray(im)
    if a[..., 3].min() == 255:   # no transparency: key out a white background
        rgb = a[..., :3].astype(F32)
        al = np.clip((255 - rgb.min(-1)) / 40.0, 0, 1)
        a = np.dstack([a[..., :3], (al * 255).astype(np.uint8)])
        im = Image.fromarray(a, 'RGBA')
    im = im.crop(im.getbbox())
    if im.size[1] > H:
        im = im.resize((round(im.size[0] * H / im.size[1]), H), Image.LANCZOS)
    im.save(os.path.join(out, 'ui_gt_logo.png'))
    print('logo', path, im.size)


def write_refmean(out):
    p = os.path.join(out, 'refmean.txt')
    lines = []
    if os.path.exists(p):
        lines = [ln for ln in open(p).read().splitlines() if ln.split()[:1] and ln.split()[0] not in REFMEAN]
    for k, m in REFMEAN.items():
        lines.append('%s %.2f %.2f %.2f' % (k, *m))
    open(p, 'w').write('# stem  mean R G B of the original picture (palette fades)\n' +
                       '\n'.join(ln for ln in lines if not ln.startswith('#')) + '\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out')
    ap.add_argument('--size', default='2560x1440')
    ap.add_argument('--only')
    ap.add_argument('--logo', help='use this picture for the title emblem instead of drawing one')
    a = ap.parse_args()
    W, H = map(int, a.size.split('x'))
    os.makedirs(a.out, exist_ok=True)
    only = set(a.only.split(',')) if a.only else {'sony', 'notice', 'title', 'logo'}
    street = None
    if only & {'notice', 'title'}:
        street = city(W, H)
    if 'title' in only:
        to_im(street).save(os.path.join(a.out, 'ui_fe_title.png'))
    if 'notice' in only:
        notice_card(a.out, W, H, street)
    if 'sony' in only:
        sony_card(a.out, H)
    if a.logo:
        logo_from(a.logo, a.out)
    elif 'logo' in only:
        gt_logo(a.out)
    write_refmean(a.out)
    print('done')


if __name__ == '__main__':
    main()
