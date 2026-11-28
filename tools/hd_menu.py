"""New high-resolution front-end art for Gran Turismo, drawn from scratch: the
title screen's menu items and the Arcade menus, written to the HD asset
folder (hd/<hash>.png, see runtime/hd_assets.h).

    py -3.12 tools/hd_menu.py --run build/bin/gtrecomp.exe "path/to/game.cue" build/bin/hd

As in Destruction Derby 2 Enhanced (tools/hd_art.py), nothing is resampled
from the game's pixels. The game is played windowed through the title screen
and the Arcade menus with GT_HDDUMP=1 (about a minute, a window opens), and
the dump is only used for
  * which pictures exist and their sizes (the art covers the same texels),
  * what each one is (the title items by their colour swatch and text width,
    the difficulty banners by their colour) and its layout (where the swatch
    and the words sit, how tall they are),
  * colours: plate and swatch colours, bright (selected) or dim text, and a
    text-free estimate of the title movie behind each item.
What is drawn:
  * the title items (Arcade Mode / Simulation Mode / Replay Theater /
    Options, selected and not): a skewed colour swatch or chequered flag and
    the label in a heavy oblique face (Windows' Impact, sheared), white with a
    black outline and drop shadow, or dimmed;
  * EASY / NORMAL / DIFFICULT: the plate, its border and the word (Arial
    Black, sheared) as vector shapes;
  * the Arcade menus' backdrop: a new 16:9 scene (tools/hd_scenes.py: a
    circuit's start straight at golden hour, grandstand, pits, a city
    skyline), its 4:3 centre as <hash>.png and the parts either side as
    <hash>_l.png / <hash>_r.png for the widescreen bars.
Menu text needs no art: the runtime draws GTOS's strings in the HD vector
font (gt_hud.cpp hook_front_text). The title screen's own background is the
game's movie and stays as it is.

Without --run: py -3.12 tools/hd_menu.py <capture folder> <out> reuses a
capture (hd_dump/ and arcade.bmp in that folder).
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageDraw, ImageFont

K = 8                        # output texels per original texel
SS = 4                       # supersampling for the vector shapes
FONTS = os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'Fonts')

# windowed frame numbers (--unthrottled; the HD build reaches the title at ~5150)
DUMP_SCRIPT = "start@5000,right@5100,down@5140,left@5180,up@5220,start@5280"
ARCADE_SCRIPT = "start@5000,start@5200,cross@5500"   # Arcade menu, then the difficulty banners
ARCADE_SHOT = 5450           # the Arcade Mode menu


def run_game(exe, cue, folder, script, frames, shots, env_extra):
    with open(os.path.join(folder, 'gtrecomp.ini'), 'w') as f:
        f.write('[game]\ndisc=%s\n[video]\nmenu_art=1\nhud=2\nwidescreen=1\n' % cue)
    env = dict(os.environ)
    env.update(env_extra)
    cmd = [os.path.abspath(exe), '--no-launcher', '--unthrottled', '--frames', str(frames), '--shots', shots]
    if script:
        cmd += ['--press', script]
    print('running', ' '.join(cmd[1:]))
    subprocess.run(cmd, cwd=folder, env=env, check=False, timeout=1200,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def capture(exe, cue, folder):
    os.makedirs(folder, exist_ok=True)
    a = tempfile.mkdtemp(prefix='gt_menu_')
    run_game(exe, cue, a, DUMP_SCRIPT, 5600, '5590', {'GT_HDDUMP': '1', 'GT_HDLOG': '1'})
    shutil.copy(os.path.join(a, 'gtrecomp.log'), os.path.join(folder, 'title.log'))
    b = tempfile.mkdtemp(prefix='gt_menu_')
    run_game(exe, cue, b, ARCADE_SCRIPT, ARCADE_SHOT + 300, '%d,%d' % (ARCADE_SHOT, ARCADE_SHOT + 280), {'GT_HDDUMP': '1'})
    for d in (a, b):
        if os.path.isdir(os.path.join(d, 'hd_dump')):
            shutil.copytree(os.path.join(d, 'hd_dump'), os.path.join(folder, 'hd_dump'), dirs_exist_ok=True)
    shutil.copy(os.path.join(b, 'native_%05d.bmp' % ARCADE_SHOT), os.path.join(folder, 'arcade.bmp'))
    for d in (a, b):
        shutil.rmtree(d, ignore_errors=True)


# ------------------------------------------------------------------ basics

def font(name, size):
    return ImageFont.truetype(os.path.join(FONTS, name), max(1, int(size)))


def luma(a):
    return a[..., 0] * 0.299 + a[..., 1] * 0.587 + a[..., 2] * 0.114


def sheared_text(text, face, cap_px, fill, shear, outline=0, outline_fill=(0, 0, 0)):
    """The text as RGBA, drawn at cap height cap_px and sheared (oblique)."""
    f = font(face, cap_px * 1.42)
    # cap height of this face at this size, to fit cap_px exactly
    l, t, r, b = f.getbbox('H')
    f = font(face, cap_px * 1.42 * cap_px / max(1, b - t))
    l, t, r, b = f.getbbox(text, stroke_width=outline)
    w, h = r - l + 4 + int(abs(shear) * (b - t)), b - t + 4
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.text((2 - l + int(shear * (b - t)), 2 - t), text, font=f, fill=fill, stroke_width=outline, stroke_fill=outline_fill)
    im = im.transform(im.size, Image.AFFINE, (1, shear, 0, 0, 1, 0), Image.BICUBIC)
    bb = im.getbbox()
    return im.crop(bb) if bb else im


def down(im, w, h):
    return im.resize((w, h), Image.LANCZOS)


def decode24(raw_path):
    """Raw halfwords (hd_dump/<hash>.raw: u16 w, h, data) that hold 24-bit pixels."""
    d = np.fromfile(raw_path, np.uint16)
    w, h = int(d[0]), int(d[1])
    hw = d[2:2 + w * h].reshape(h, w)
    b = np.zeros((h, w * 2), np.uint8)
    b[:, 0::2] = hw & 0xFF
    b[:, 1::2] = hw >> 8
    n = (w * 2) // 3
    return Image.fromarray(b[:, :n * 3].reshape(h, n, 3), 'RGB')


# ------------------------------------------------------------------ title items

def text_free(a, rows=(0, 4, 36, 40)):
    """The movie behind an item: each column interpolated between its top and
    bottom rows (outside the swatch and words), smoothed across."""
    h, w = a.shape[:2]
    top = a[rows[0]:rows[1]].mean(0)
    bot = a[rows[2]:rows[3]].mean(0)
    t = (np.arange(h, dtype=np.float32)[:, None, None] - 2) / max(1, h - 4)
    bg = top[None] * (1 - np.clip(t, 0, 1)) + bot[None] * np.clip(t, 0, 1)
    k = 9
    pad = np.pad(bg, ((0, 0), (k, k), (0, 0)), mode='edge')
    c = np.cumsum(pad, 1)
    c = np.concatenate([np.zeros_like(c[:, :1]), c], 1)
    return (c[:, 2 * k + 1:] - c[:, :-2 * k - 1]) / (2 * k + 1)


# where the title screen uploads each item (VRAM halfwords) -> its label
SLOTS = {(168, 336): 'Arcade Mode', (504, 336): 'Replay Theater', (168, 376): 'Simulation Mode', (504, 376): 'Options'}


def item_slots(log):
    """hash -> label, from the title run's HD upload log."""
    out = {}
    if not os.path.exists(log):
        return out
    for line in open(log, errors='replace'):
        if not line.startswith('HD upload'):
            continue
        p = line.replace(',', ' ').split()
        try:
            x, y, key = int(p[2]), int(p[3]), p[p.index('key') + 1]
        except (ValueError, IndexError):
            continue
        if (x, y) in SLOTS:
            out[key[:16]] = SLOTS[(x, y)]
    return out


def runs(mask):
    r, start = [], None
    for i, m in enumerate(list(mask) + [False]):
        if m and start is None:
            start = i
        elif not m and start is not None:
            r.append((start, i))
            start = None
    return r


def analyse_item(img, label):
    """Layout and state of one 224x40 title item: swatch and word columns
    (runs of strong ink; the drop shadow bridges small gaps), text rows."""
    a = np.asarray(img, np.float32) / 255.0
    bg = text_free(a)
    diff = np.abs(a - bg).max(2)
    prof = (diff[8:32] > 0.25).sum(0)
    rs = [r for r in runs(prof > 4) if r[1] - r[0] >= 3]
    layout = None
    if len(rs) >= 2:
        sw = rs[0]
        words = [r for r in rs[1:]]
        # drop stray runs far past the words (movie detail)
        while len(words) > 1 and words[-1][0] - words[-2][1] > 12:
            words.pop()
        tx0, tx1 = words[0][0], words[-1][1]
        ink = diff > 0.25
        rows = np.where(ink[:, tx0:tx1].sum(1) > 2)[0]
        layout = dict(swatch=sw, text=(tx0, tx1), rows=(int(rows.min()), int(rows.max()) + 1))
    sw_px = a[12:28, 10:40].reshape(-1, 3)
    m = sw_px.mean(0)
    text_l = luma(a[12:28])
    bright = (m.max() - m.min() > 0.45) or (label in ('Replay Theater', 'Options') and np.percentile(text_l, 97) > 0.85)
    return dict(bg=bg, label=label, bright=bool(bright), checker=label in ('Replay Theater', 'Options'), layout=layout)


def draw_item(img, info, layout):
    w, h = img.size
    S = K * SS
    bg = Image.fromarray(np.clip(info['bg'] * 255, 0, 255).astype(np.uint8), 'RGB').resize((w * S, h * S), Image.BICUBIC)
    canvas = bg.convert('RGBA')
    cap = layout['cap']
    mid = layout['mid']
    bright = info['bright']
    shear = 0.22
    # swatch / chequered flag, a parallelogram leaning like the words
    sx0, sx1 = layout['swatch']
    sh = cap * 0.72
    sy0, sy1 = mid - sh / 2, mid + sh / 2
    lean = shear * sh
    shadow = Image.new('RGBA', canvas.size, (0, 0, 0, 0))
    ds = ImageDraw.Draw(shadow)
    layer = Image.new('RGBA', canvas.size, (0, 0, 0, 0))
    dl = ImageDraw.Draw(layer)
    poly = [((sx0 + lean) * S, sy0 * S), (sx1 * S, sy0 * S), ((sx1 - lean) * S, sy1 * S), (sx0 * S, sy1 * S)]
    off = 1.4 * S
    ds.polygon([(x + off, y + off) for x, y in poly], fill=(0, 0, 0, 150))
    if info['checker']:
        hi, lo = ((250, 250, 250), (12, 12, 14)) if bright else ((92, 92, 94), (16, 16, 18))
        dl.polygon(poly, fill=lo + (255,))
        cols, rws = 5, 2
        for j in range(rws):
            for i in range(cols):
                if (i + j) % 2:
                    continue
                v0, v1 = j / rws, (j + 1) / rws
                u0, u1 = i / cols, (i + 1) / cols

                def P(u, v):
                    x = sx0 + lean * (1 - v) + (sx1 - lean - sx0) * u
                    return (x * S, (sy0 + (sy1 - sy0) * v) * S)
                dl.polygon([P(u0, v0), P(u1, v0), P(u1, v1), P(u0, v1)], fill=hi + (255,))
    else:
        base = np.array([0.05, 0.12, 0.95]) if info['label'] == 'Arcade Mode' else np.array([0.86, 0.04, 0.04])
        if not bright:
            base = base * 0.32 + 0.04
        top = tuple(int(c * 255) for c in np.clip(base * 1.12 + 0.04, 0, 1))
        bot = tuple(int(c * 255) for c in np.clip(base * 0.82, 0, 1))
        # vertical gradient inside the parallelogram
        grad = Image.new('RGBA', canvas.size, (0, 0, 0, 0))
        gy0, gy1 = int(sy0 * S), int(sy1 * S)
        gd = ImageDraw.Draw(grad)
        for y in range(gy0, gy1 + 1):
            t = (y - gy0) / max(1, gy1 - gy0)
            c = tuple(int(top[k] * (1 - t) + bot[k] * t) for k in range(3)) + (255,)
            gd.line([(0, y), (canvas.size[0], y)], fill=c)
        mask = Image.new('L', canvas.size, 0)
        ImageDraw.Draw(mask).polygon(poly, fill=255)
        layer.paste(grad, (0, 0), mask)
        dl.line(poly + [poly[0]], fill=(0, 0, 0, 200), width=max(1, int(0.6 * S)))
    # the words
    fill = (248, 248, 248, 255) if bright else (78, 78, 80, 255)
    t = sheared_text(info['label'], 'impact.ttf', cap * S, fill, shear, outline=int(0.9 * S), outline_fill=(0, 0, 0, 255))
    tx0 = layout['text'][0]
    # centre the cap height on the line (descenders hang below)
    ty = int(mid * S - cap * S * 0.5 - 0.9 * S)
    sa = np.asarray(t, np.float32)
    shade = Image.fromarray(np.dstack([np.zeros(sa.shape[:2]), np.zeros(sa.shape[:2]), np.zeros(sa.shape[:2]),
                                       sa[..., 3] * 0.6]).astype(np.uint8), 'RGBA')
    shadow.alpha_composite(shade, (int(tx0 * S + off), int(ty + off)))
    layer.alpha_composite(t, (int(tx0 * S), ty))
    canvas.alpha_composite(shadow)
    canvas.alpha_composite(layer)
    return down(canvas.convert('RGB'), w * K, h * K)


# ------------------------------------------------------------------ banners

def draw_banner(img):
    """EASY / NORMAL / DIFFICULT: a coloured plate with a black border and the word."""
    a = np.asarray(img.convert('RGB'), np.float32) / 255.0
    h, w = a.shape[:2]
    inner = a[3:h - 3, 3:w - 3].reshape(-1, 3)
    sat = inner.max(1) - inner.min(1)
    plate = np.median(inner[sat > 0.5], 0) if (sat > 0.5).sum() > 20 else np.median(inner, 0)
    far = np.abs(a - plate).max(2) > 0.25
    far[:2] = far[-2:] = False
    far[:, :2] = far[:, -2:] = False
    word = a[far]
    dark_word = luma(word).mean() < luma(plate[None])[0] if word.size else False
    import colorsys
    hue = colorsys.rgb_to_hsv(*[float(c) for c in plate])[0]
    text = 'EASY' if 0.5 < hue < 0.8 else 'NORMAL' if 0.06 < hue < 0.2 else 'DIFFICULT'
    ys, xs = np.where(far)
    S = K * SS
    W, H = w * S, h * S
    canvas = Image.new('RGBA', (W, H), (0, 0, 0, 255))
    d = ImageDraw.Draw(canvas)
    pc = np.clip(plate, 0, 1)
    top = tuple(int(c * 255) for c in np.clip(pc * 1.10 + 0.03, 0, 1))
    bot = tuple(int(c * 255) for c in np.clip(pc * 0.86, 0, 1))
    b = int(1.0 * S)
    for y in range(b, H - b):
        t = (y - b) / max(1, H - 2 * b)
        d.line([(b, y), (W - b - 1, y)], fill=tuple(int(top[k] * (1 - t) + bot[k] * t) for k in range(3)) + (255,))
    # a soft highlight along the top edge of the plate
    d.line([(b, b + S // 2), (W - b - 1, b + S // 2)], fill=tuple(min(255, c + 40) for c in top) + (255,), width=max(1, S // 2))
    fill = (10, 10, 12, 255) if dark_word else (250, 250, 250, 255)
    cap = min((ys.max() - ys.min() + 1) * 0.9 if ys.size else h * 0.66, (h - 4) * 0.8)
    t = sheared_text(text, 'ariblk.ttf', cap * S, fill, 0.24)
    if xs.size:
        x0, x1 = xs.min(), xs.max() + 1
        k = (x1 - x0) * S / max(1, t.size[0])
        t = t.resize((max(1, int(t.size[0] * k)), t.size[1]), Image.LANCZOS)
        cx, cy = (x0 + x1) * 0.5 * S, H / 2
    else:
        cx, cy = W / 2, H / 2
    canvas.alpha_composite(t, (int(cx - t.size[0] / 2), int(cy - t.size[1] / 2)))
    return down(canvas.convert('RGB'), w * K, h * K), text


# ------------------------------------------------------------------ backdrop

def find_backdrop(dumps, shot):
    """The picture behind the Arcade menu: the full-screen dump whose colours
    best match the Arcade menu shot (the menu's items cover only part of it)."""
    if not os.path.exists(shot):
        return None
    ref = np.asarray(Image.open(shot).convert('RGB').resize((160, 120)), np.float32)
    best, score = None, 0.4
    for path in dumps:
        im = Image.open(path)
        if im.size[0] < 320 or im.size[1] < 240 or len(os.path.basename(path)) <= 20:
            continue   # palette pictures only (<hash>_<clut>)
        g = np.asarray(im.convert('RGB').resize((160, 120)), np.float32)
        if g.std() == 0:
            continue
        c = np.corrcoef(g.ravel(), ref.ravel())[0, 1]
        if c > score:
            best, score = path, c
    return best


def write_backdrop(stem, out):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import hd_scenes
    H = 1920
    img = hd_scenes.render('arcade', 1920, 1080, 1.25)
    im = Image.fromarray((img * 255 + 0.5).astype(np.uint8)).resize((int(round(H * 16 / 9)), H), Image.LANCZOS)
    w = im.size[0]
    cw = int(round(H * 4 / 3))
    x0 = (w - cw) // 2
    im.crop((x0, 0, x0 + cw, H)).save(os.path.join(out, stem + '.png'))
    im.crop((0, 0, x0, H)).save(os.path.join(out, stem + '_l.png'))
    im.crop((x0 + cw, 0, w, H)).save(os.path.join(out, stem + '_r.png'))
    print('backdrop', stem, (cw, H), 'sides', x0)


# ------------------------------------------------------------------ main

def process(folder, out, skip_scene=False):
    dumps = sorted(glob.glob(os.path.join(folder, 'hd_dump', '*.png')))
    if not dumps:
        sys.exit('no hd_dump/ in %s' % folder)
    os.makedirs(out, exist_ok=True)
    n = 0
    slots = item_slots(os.path.join(folder, 'title.log'))
    items = {}
    for path in dumps:
        stem = os.path.basename(path)[:-4]
        raw = path[:-4] + '.raw'
        if len(stem) == 16 and Image.open(path).size == (336, 40) and os.path.exists(raw) and stem in slots:
            img = decode24(raw)
            items[stem] = (img, analyse_item(img, slots[stem]))
    # each label's layout from its clearest (selected) picture
    layouts = {}
    for img, info in items.values():
        if info['layout'] and (info['bright'] or info['label'] not in layouts):
            layouts[info['label']] = info['layout']
    # common to all items: cap height (from the labels without descenders) and the swatch,
    # its width and its gap to the words (from Arcade Mode, the cleanest)
    plain = [layouts[k] for k in ('Arcade Mode', 'Simulation Mode') if k in layouts] or list(layouts.values())
    cap = min(l['rows'][1] - l['rows'][0] for l in plain) * 0.86 if plain else 14
    ref = layouts.get('Arcade Mode') or (plain[0] if plain else None)
    if ref:
        # the title menu's two columns: Arcade / Simulation on the left, Replay / Options on the
        # right, each column aligned on its swatch (from its selected, clearest item)
        mid = (ref['rows'][0] + ref['rows'][1]) * 0.5
        sw_w = ref['swatch'][1] - ref['swatch'][0]
        gap = ref['text'][0] - ref['swatch'][1]
        column = {'Arcade Mode': 'Arcade Mode', 'Simulation Mode': 'Arcade Mode',
                  'Replay Theater': 'Replay Theater', 'Options': 'Replay Theater'}
        fixed = {}
        for lab, lead in column.items():
            src = layouts.get(lead) or ref
            fixed[lab] = dict(swatch=(src['swatch'][0], src['swatch'][0] + sw_w),
                              text=(src['swatch'][0] + sw_w + gap, None), cap=cap, mid=mid)
        layouts = fixed
    for stem, (img, info) in items.items():
        lay = layouts.get(info['label'])
        if not lay:
            print('title item', stem, info['label'], ': no layout, skipped')
            continue
        draw_item(img, info, lay).save(os.path.join(out, stem + '.png'))
        print('title item', stem, info['label'], 'selected' if info['bright'] else 'dim')
        n += 1
    for path in dumps:
        stem = os.path.basename(path)[:-4]
        if Image.open(path).size == (208, 25):
            art, text = draw_banner(Image.open(path))
            art.save(os.path.join(out, stem + '.png'))
            print('banner', stem, text)
            n += 1
    back = find_backdrop(dumps, os.path.join(folder, 'arcade.bmp'))
    if back and not skip_scene:
        write_backdrop(os.path.basename(back)[:16], out)
    print('%d pictures drawn into %s' % (n, out))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('paths', nargs='+', help='<capture folder> <out>, or with --run: <disc.cue> <out>')
    ap.add_argument('--run', metavar='EXE', help='capture first with this windowed build')
    ap.add_argument('--no-scene', action='store_true', help='skip rendering the backdrop scene (a few minutes)')
    a = ap.parse_args()
    if a.run:
        if len(a.paths) != 2:
            sys.exit('--run needs <disc.cue> <out>')
        cue, out = a.paths
        folder = tempfile.mkdtemp(prefix='gt_menu_capture_')
        capture(a.run, os.path.abspath(cue), folder)
        process(folder, out, a.no_scene)
        shutil.rmtree(folder, ignore_errors=True)
    else:
        if len(a.paths) != 2:
            sys.exit('need <capture folder> <out>')
        process(*a.paths, skip_scene=a.no_scene)


if __name__ == '__main__':
    main()
