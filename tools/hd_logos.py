"""Car maker emblems for the redrawn front end, drawn from scratch as vector
shapes (nothing taken from the game's pictures) and written to the HD asset
folder as ui_logo_<maker>.png: 512 x 512, transparent, the emblem centred
and fitted to the square, made to read on the front end's dark panels.

  nissan honda acura mazda mitsubishi aston chevrolet toyota subaru dodge tvr

    py -3.12 tools/hd_logos.py build/bin/hd [--only nissan,tvr] [--size 512] [--sheet sheet.png]
                                            [--src tools/logos] [--vector]

A picture tools/logos/<maker>.png (any size, transparent background) takes the
place of that maker's drawn emblem; --vector ignores the pictures.

runtime/front_end.cpp shows them on the Arcade maker / car screens, Custom
Race, GT mode's town map (dealers) and its current-car box.
"""
import argparse
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

F32 = np.float32
SS = 4             # supersampling
U = 1000           # design units across the square
FONTS = 'C:/Windows/Fonts/'


class Canvas:
    """Layers drawn in design units (0..1000, y down), composited back to front."""

    def __init__(self, size):
        self.N = size * SS
        self.k = self.N / U
        self.rgba = np.zeros((self.N, self.N, 4), F32)

    def P(self, pts):
        return [(x * self.k, y * self.k) for x, y in pts]

    def mask(self):
        return Image.new('L', (self.N, self.N), 0)

    def put(self, m, fill, alpha=1.0):
        """Composite mask m (PIL L) coloured by fill: an RGB tuple or a
        function (y01 array) -> HxWx3 colours in 0..1."""
        a = np.asarray(m, F32)[..., None] / 255.0 * alpha
        if callable(fill):
            yy = (np.arange(self.N, dtype=F32)[:, None] + 0.5) / self.N
            col = fill(np.broadcast_to(yy, (self.N, self.N)))
        else:
            col = np.array(fill[:3], F32) / 255.0
        dst = self.rgba
        out_a = a + dst[..., 3:4] * (1 - a)
        dst[..., :3] = (col * a + dst[..., :3] * dst[..., 3:4] * (1 - a)) / np.maximum(out_a, 1e-6)
        dst[..., 3:4] = out_a

    def outline(self, m, width, fill=(6, 7, 10)):
        """A dark rim round mask m (behind what follows)."""
        r = max(1, int(width * self.k))
        g = m.filter(ImageFilter.MaxFilter(r * 2 + 1))
        self.put(g, fill)

    def image(self, size):
        a = np.clip(self.rgba, 0, 1)
        a[..., :3] *= a[..., 3:4]   # premultiply for the resize, undo after
        im = Image.fromarray((a * 255 + 0.5).astype(np.uint8), 'RGBA')
        im = im.resize((size, size), Image.LANCZOS)
        b = np.asarray(im, F32) / 255.0
        b[..., :3] /= np.maximum(b[..., 3:4], 1e-6)
        return Image.fromarray((np.clip(b, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')


# ------------------------------------------------------------------ finishes

def chrome(y):
    """Polished metal: bright sky above a dark horizon line, warm ground below."""
    t = y
    v = (0.95 - 0.55 * smooth((t - 0.10) / 0.38)
         + 0.55 * smooth((t - 0.50) / 0.05) * (1 - 0.5 * smooth((t - 0.55) / 0.4)))
    v = np.clip(v, 0.25, 1.0)
    return np.stack([v * 0.97, v * 0.99, v * 1.03], -1).clip(0, 1)


def local(fill, y0, y1):
    """Fill's gradient stretched over design rows y0..y1 instead of the square."""
    def f(y):
        return fill(np.clip((y * U - y0) / (y1 - y0), 0, 1))
    return f


def tint(r, g, b, lift=0.35):
    """A colour with a soft highlight at the top and a darker bottom."""
    base = np.array([r, g, b], F32) / 255.0

    def f(y):
        hi = 1.0 + lift * (1 - smooth(y / 0.55)) - 0.25 * smooth((y - 0.55) / 0.45)
        return np.clip(base * hi[..., None], 0, 1)
    return f


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def font(name, px):
    return ImageFont.truetype(FONTS + name, int(px))


def text_mask(c, s, fnt, cx, cy, sx=1.0, shear=0.0, track=0.0):
    """Text centred on (cx, cy) in design units: font size in px of the canvas,
    stretched sx across, sheared for italic, letter spacing track (units)."""
    tmp = Image.new('L', (c.N * 2, c.N), 0)
    d = ImageDraw.Draw(tmp)
    x = 0.0
    boxes = []
    for ch in s:
        bb = d.textbbox((0, 0), ch, font=fnt)
        boxes.append((ch, x, bb))
        x += d.textlength(ch, font=fnt) + track * c.k
    w = x - track * c.k
    for ch, xo, bb in boxes:
        d.text((xo + c.N * 0.1, c.N * 0.3), ch, font=fnt, fill=255)
    bb = tmp.getbbox()
    if not bb:
        return c.mask()
    tmp = tmp.crop(bb)
    tw, th = tmp.size
    tw2 = int(tw * sx)
    tmp = tmp.resize((max(1, tw2), th), Image.BICUBIC)
    if shear:
        off = int(abs(shear) * th)
        tmp = tmp.transform((tw2 + off, th), Image.AFFINE, (1, shear, -off if shear > 0 else 0, 0, 1, 0), Image.BICUBIC)
    m = c.mask()
    m.paste(tmp, (int(cx * c.k - tmp.size[0] / 2), int(cy * c.k - th / 2)))
    return m


def poly(c, pts):
    m = c.mask()
    ImageDraw.Draw(m).polygon(c.P(pts), fill=255)
    return m


def ellipse(c, cx, cy, rx, ry, ring=None, m=None):
    m = m or c.mask()
    d = ImageDraw.Draw(m)
    d.ellipse(c.P([(cx - rx, cy - ry), (cx + rx, cy + ry)]), fill=255)
    if ring is not None:
        d.ellipse(c.P([(cx - rx + ring, cy - ry + ring), (cx + rx - ring, cy + ry - ring)]), fill=0)
    return m


def stroke(c, pts, w, m=None):
    m = m or c.mask()
    d = ImageDraw.Draw(m)
    d.line(c.P(pts), fill=255, width=max(1, int(w * c.k)), joint='curve')
    r = w * c.k / 2
    for x, y in c.P([pts[0], pts[-1]]):
        d.ellipse([x - r, y - r, x + r, y + r], fill=255)
    return m


def arc_pts(cx, cy, rx, ry, a0, a1, n=64):
    return [(cx + rx * math.cos(math.radians(a)), cy + ry * math.sin(math.radians(a))) for a in np.linspace(a0, a1, n)]


def sub(a, b):
    return Image.fromarray(np.clip(np.asarray(a, np.int16) - np.asarray(b, np.int16), 0, 255).astype(np.uint8), 'L')


def add(*ms):
    out = np.zeros_like(np.asarray(ms[0], np.int16))
    for m in ms:
        out = np.maximum(out, np.asarray(m, np.int16))
    return Image.fromarray(out.astype(np.uint8), 'L')


# ------------------------------------------------------------------ emblems

def nissan(c):
    """The 1990s badge: a chrome ring with a blue name bar across it."""
    ring = ellipse(c, 500, 500, 400, 400, ring=62)
    bar = poly(c, [(40, 405), (960, 405), (960, 595), (40, 595)])
    ring = sub(ring, poly(c, [(0, 380), (1000, 380), (1000, 620), (0, 620)]))
    c.outline(add(ring, bar), 10)
    c.put(ring, chrome)
    c.put(bar, (235, 238, 245))
    inner = poly(c, [(60, 425), (940, 425), (940, 575), (60, 575)])
    c.put(inner, tint(24, 58, 170))
    c.put(text_mask(c, 'NISSAN', font('ariblk.ttf', 120 * c.k), 500, 500, sx=1.25, track=14), (250, 252, 255))


def honda(c):
    """The H in its rounded frame, wider at the top."""
    frame = poly(c, rounded([(110, 170), (890, 170), (820, 840), (180, 840)], 90))
    hole = poly(c, rounded([(160, 215), (840, 215), (778, 795), (222, 795)], 60))
    h = poly(c, [(260, 255), (380, 270), (395, 455), (605, 455), (620, 270), (740, 255), (705, 760), (595, 750),
                 (600, 560), (400, 560), (405, 750), (295, 760)])
    m = add(sub(frame, hole), h)
    c.outline(m, 10)
    c.put(sub(frame, hole), chrome)
    c.put(h, chrome)


def acura(c):
    """The caliper: a pointed A on two legs whose feet turn in, a bar under its peak."""
    outer = poly(c, [(440, 110), (560, 110), (850, 800), (850, 890), (640, 890), (640, 830), (720, 830), (500, 210),
                     (280, 830), (360, 830), (360, 890), (150, 890), (150, 800)])
    bar = poly(c, [(468, 300), (532, 300), (552, 350), (448, 350)])
    m = add(outer, bar)
    c.outline(m, 10)
    c.put(m, chrome)


def rounded(pts, r, n=10):
    """A polygon with its corners rounded by r design units."""
    out = []
    k = len(pts)
    for i in range(k):
        p0, p1, p2 = np.array(pts[i - 1], F32), np.array(pts[i], F32), np.array(pts[(i + 1) % k], F32)
        a = (p0 - p1) / np.linalg.norm(p0 - p1)
        b = (p2 - p1) / np.linalg.norm(p2 - p1)
        s = p1 + a * r
        e = p1 + b * r
        for t in np.linspace(0, 1, n):
            q = (1 - t) ** 2 * s + 2 * (1 - t) * t * p1 + t * t * e
            out.append((float(q[0]), float(q[1])))
    return out


def mazda(c):
    """The winged emblem in its oval (1997): wings sweep down from the oval's
    shoulders to a point low in the middle, where a V opens back up."""
    ring = ellipse(c, 500, 500, 440, 340, ring=50)
    left = [(x, 390 + 240 * ((x - 120) / 380) ** 0.6) for x in np.linspace(120, 500, 40)]
    right = [(1000 - x, y) for x, y in reversed(left)]
    wing = stroke(c, left + right, 58)
    vee = stroke(c, [(405, 250), (440, 440), (500, 630), (560, 440), (595, 250)], 54)
    wing = add(wing, vee)
    m = add(ring, wing)
    c.outline(m, 10)
    c.put(ring, chrome)
    c.put(wing, chrome)


def mitsubishi(c):
    """Three red diamonds about a centre."""
    m = c.mask()
    L = 290            # diamond length (centre to tip)
    W = L * math.tan(math.radians(30))
    ox, oy = 500, 560
    for ang in (-90, 30, 150):
        a = math.radians(ang)
        ux, uy = math.cos(a), math.sin(a)
        px, py = -uy, ux
        pts = [(ox, oy), (ox + ux * L / 2 + px * W / 2, oy + uy * L / 2 + py * W / 2), (ox + ux * L, oy + uy * L),
               (ox + ux * L / 2 - px * W / 2, oy + uy * L / 2 - py * W / 2)]
        ImageDraw.Draw(m).polygon(c.P(pts), fill=255)
    c.outline(m, 12, (250, 250, 252))
    c.put(m, tint(222, 16, 24))


def aston(c):
    """Spread wings either side of a name panel."""
    feathers = c.mask()
    for side in (-1, 1):
        for i in range(9):
            y = 330 + i * 34
            x0 = 500 + side * 120
            ln = 330 - i * 26
            rise = 120 - i * 9
            pts = [(x0, y), (x0 + side * ln * 0.55, y - rise * 0.55), (x0 + side * ln, y - rise)]
            stroke(c, pts, 20 - i * 0.8, feathers)
    panel = poly(c, [(250, 455), (750, 455), (750, 545), (250, 545)])
    c.outline(add(feathers, panel), 10)
    c.put(feathers, chrome)
    c.put(panel, (14, 64, 44))
    c.put(sub(panel, poly(c, [(262, 467), (738, 467), (738, 533), (262, 533)])), (230, 232, 236))
    c.put(text_mask(c, 'ASTON MARTIN', font('georgiab.ttf', 44 * c.k), 500, 500, sx=1.0, track=6), (240, 242, 246))


def chevrolet(c):
    """The gold bowtie in a chrome rim."""
    outer = [(60, 400), (360, 400), (395, 300), (640, 300), (610, 400), (940, 400), (880, 600), (580, 600),
             (545, 700), (300, 700), (330, 600), (0, 600)]
    o = poly(c, [(x + 30 if x < 500 else x - 30, y) for x, y in outer])
    inner = [(x * 0.9 + 50, (y - 500) * 0.8 + 500) for x, y in outer]
    i = poly(c, inner)
    c.outline(o, 10)
    c.put(o, chrome)
    c.put(i, tint(238, 178, 40, 0.5))


def toyota(c):
    """Three ellipses: the oval, and the T made by two inside it."""
    outer = ellipse(c, 500, 500, 440, 300, ring=58)
    top = ellipse(c, 500, 365, 300, 120, ring=50)
    stem = ellipse(c, 500, 545, 120, 230, ring=50)
    stem = sub(stem, ellipse(c, 500, 365, 300 - 50, 120 - 50))
    m = add(outer, top, stem)
    c.outline(m, 10)
    c.put(m, chrome)


def star(cx, cy, r, ri=0.42, rot=-90):
    pts = []
    for i in range(10):
        a = math.radians(rot + i * 36)
        rr = r if i % 2 == 0 else r * ri
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    return pts


def subaru(c):
    """The Pleiades: six stars on a blue oval in a chrome rim."""
    rim = ellipse(c, 500, 500, 460, 300)
    blue = ellipse(c, 500, 500, 430, 272)
    c.outline(rim, 10)
    c.put(rim, chrome)
    c.put(blue, tint(18, 52, 150))
    stars = c.mask()
    d = ImageDraw.Draw(stars)
    d.polygon(c.P(star(320, 420, 120)), fill=255)
    for x, y in [(560, 360), (680, 420), (560, 560), (690, 600), (790, 500)]:
        d.polygon(c.P(star(x, y, 62)), fill=255)
    c.put(stars, (246, 248, 252))


def dodge(c):
    """The ram's head: a long face between two horns curling down past its cheeks."""
    face = poly(c, [(410, 250), (590, 250), (625, 380), (600, 600), (560, 790), (500, 880), (440, 790), (400, 600),
                    (375, 380)])
    horns = c.mask()
    for side in (-1, 1):
        cx, cy = 500 + side * 235, 470
        pts = []
        for t in np.linspace(0, 1, 80):
            a = math.radians(-150 + 330 * t)      # from above the brow, out, down and back in
            r = 205 * (1 - 0.5 * t)
            pts.append((cx + side * r * math.cos(a), cy + r * math.sin(a)))
        for w, k in ((96, 0.0), (80, 0.45), (60, 0.8)):
            n = int(len(pts) * k)
            stroke(c, pts[n:], w, horns)
    eyes = c.mask()
    d = ImageDraw.Draw(eyes)
    d.polygon(c.P([(430, 440), (480, 455), (476, 480), (436, 468)]), fill=255)
    d.polygon(c.P([(570, 440), (520, 455), (524, 480), (564, 468)]), fill=255)
    d.polygon(c.P([(468, 790), (532, 790), (500, 850)]), fill=255)
    c.outline(add(face, horns), 10)
    c.put(horns, chrome)
    c.put(face, chrome)
    c.put(eyes, (24, 26, 32))


def tvr(c):
    """The name, wide and slanted, on a red badge."""
    badge = poly(c, rounded([(90, 330), (930, 330), (910, 670), (70, 670)], 60))
    c.outline(badge, 10, (240, 242, 246))
    c.put(badge, tint(200, 16, 22, 0.4))
    c.put(text_mask(c, 'TVR', font('ariblk.ttf', 250 * c.k), 490, 505, sx=1.3, shear=0.22, track=10), (250, 251, 255))


EMBLEMS = {
    'nissan': nissan, 'honda': honda, 'acura': acura, 'mazda': mazda, 'mitsubishi': mitsubishi, 'aston': aston,
    'chevrolet': chevrolet, 'toyota': toyota, 'subaru': subaru, 'dodge': dodge, 'tvr': tvr,
}


def fit(im, size, margin=0.06):
    """Crop to the drawing and centre it in the square with a margin."""
    a = im.getchannel('A').point(lambda v: 255 if v > 8 else 0)
    bb = a.getbbox()
    if not bb:
        return im
    im = im.crop(bb)
    w, h = im.size
    s = size * (1 - 2 * margin) / max(w, h)
    im = im.resize((max(1, round(w * s)), max(1, round(h * s))), Image.LANCZOS)
    out = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    out.paste(im, ((size - im.size[0]) // 2, (size - im.size[1]) // 2), im)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--only', default='')
    ap.add_argument('--size', type=int, default=512)
    ap.add_argument('--sheet', default='')
    ap.add_argument('--src', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), 'logos'))
    ap.add_argument('--vector', action='store_true')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    names = [n for n in a.only.split(',') if n] or list(EMBLEMS)
    made = []
    for n in names:
        pic = os.path.join(a.src, n + '.png')
        if not a.vector and os.path.exists(pic):
            im = fit(Image.open(pic).convert('RGBA'), a.size)
        else:
            c = Canvas(a.size)
            EMBLEMS[n](c)
            im = fit(c.image(a.size), a.size)
        im.save(os.path.join(a.out, 'ui_logo_%s.png' % n))
        made.append((n, im))
        print('logo', n)
    if a.sheet:
        cell = 260
        sheet = Image.new('RGBA', (cell * 6, cell * ((len(made) + 5) // 6)), (22, 24, 32, 255))
        for i, (n, im) in enumerate(made):
            sheet.alpha_composite(im.resize((cell - 20, cell - 20), Image.LANCZOS), ((i % 6) * cell + 10, (i // 6) * cell + 10))
        sheet.save(a.sheet)


if __name__ == '__main__':
    main()
