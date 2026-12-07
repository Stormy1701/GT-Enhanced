"""Draw the RecompLauncher art to go with the icon (tools/make_icon.py):

  docs/recomplauncher/logo.png       1200x618, transparent: slanted silver "GT" with
                                     a navy outline, the red speed stripe, and a
                                     blue "ENHANCED" tag
  docs/recomplauncher/backdrop.jpg   1920x620 banner: the redrawn Arcade menu's
                                     start-straight scene (hd/ui_fe_menu.png, drawn
                                     by tools/hd_scenes.py), no logo
  docs/recomplauncher/preview-backdrop-with-logo.jpg   the two together

Original artwork, no game data.

    py -3.12 tools/make_logo.py [hd folder]      (default build/bin/hd)
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = os.path.join(ROOT, "docs", "recomplauncher")
K = 2                      # drawn at twice the size, then downsampled
LW, LH = 1200, 618         # logo
BW, BH = 1920, 620         # banner
NAVY = (10, 22, 60, 255)
RED = (226, 32, 40, 255)


def font(size):
    for name in ("bahnschrift.ttf", "arialbd.ttf"):
        try:
            f = ImageFont.truetype(f"C:/Windows/Fonts/{name}", size)
            try:
                f.set_variation_by_name("Bold")
            except Exception:
                pass
            return f
        except OSError:
            continue
    return ImageFont.load_default()


def gradient(size, top, bot, c0, c1):
    g = Image.new("RGBA", size)
    d = ImageDraw.Draw(g)
    for y in range(size[1]):
        t = min(max((y - top) / max(bot - top, 1), 0), 1)
        d.line([(0, y), (size[0], y)], fill=tuple(int(a + (b - a) * t) for a, b in zip(c0, c1)) + (255,))
    return g


def slanted(size, word, fsize, left, cy, stroke, c0, c1, sh=0.24, spacing=0):
    """Lettering filled with a top-to-bottom gradient, a navy outline, sheared to
    slant right about its own centre line; its left edge at `left`."""
    f = font(fsize)
    layer = Image.new("RGBA", size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    mask = Image.new("L", size, 0)
    md = ImageDraw.Draw(mask)
    # letter by letter, so the tag's word can be spaced out
    x = left
    boxes = []
    for ch in word:
        b = d.textbbox((0, 0), ch, font=f)
        boxes.append((ch, x, b))
        x += d.textlength(ch, font=f) + spacing
    top = min(b[1] for _, _, b in boxes)
    bot = max(b[3] for _, _, b in boxes)
    oy = cy - (top + bot) // 2
    for ch, cx, _ in boxes:
        d.text((cx, oy), ch, font=f, fill=NAVY, stroke_width=stroke, stroke_fill=NAVY)
        md.text((cx, oy), ch, font=f, fill=255)
    layer.paste(gradient(size, oy + top, oy + bot, c0, c1), (0, 0), mask)
    layer = layer.transform(size, Image.AFFINE, (1, sh, -sh * cy, 0, 1, 0), Image.BICUBIC)
    return layer, x - spacing


def logo():
    W, H = LW * K, LH * K
    art = Image.new("RGBA", (W, H), (0, 0, 0, 0))

    # "GT": as big as the logo allows, centred over the stripe
    gsize, gstroke = 400 * K, 15 * K
    probe = ImageDraw.Draw(Image.new("L", (1, 1)))
    gw = probe.textlength("GT", font=font(gsize))
    gt, _ = slanted((W, H), "GT", gsize, int(640 * K - gw / 2), 238 * K, gstroke, (255, 255, 255), (184, 200, 240))

    # the red speed stripe under it, with the icon's two short dashes in front
    stripe = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    sd = ImageDraw.Draw(stripe)
    y0, y1 = 432 * K, 466 * K
    x0, x1 = 170 * K, 1080 * K
    lean = 34 * K
    sd.polygon([(x0, y1), (x0 + lean, y0), (x1 + lean, y0), (x1, y1)], fill=RED)
    sd.polygon([(x0 - 46 * K, y1), (x0 - 46 * K + lean, y0), (x0 - 14 * K + lean, y0), (x0 - 14 * K, y1)], fill=RED)
    sd.polygon([(x0 - 86 * K, y1), (x0 - 86 * K + lean, y0), (x0 - 64 * K + lean, y0), (x0 - 64 * K, y1)], fill=RED)

    # "ENHANCED" on a slanted blue tag under the stripe, right-aligned with it
    word, wsize, wsp = "ENHANCED", 76 * K, 9 * K
    probe = ImageDraw.Draw(Image.new("L", (1, 1)))
    fw = sum(probe.textlength(c, font=font(wsize)) for c in word) + wsp * (len(word) - 1)
    tag_y0, tag_y1 = 486 * K, 586 * K
    tag_x1 = x1 + 4 * K
    tag_x0 = tag_x1 - fw - 90 * K
    tl = (tag_y1 - tag_y0) * 0.24
    tag = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    td = ImageDraw.Draw(tag)
    poly = [(tag_x0, tag_y1), (tag_x0 + tl, tag_y0), (tag_x1 + tl, tag_y0), (tag_x1, tag_y1)]
    tmask = Image.new("L", (W, H), 0)
    ImageDraw.Draw(tmask).polygon(poly, fill=255)
    tag.paste(gradient((W, H), tag_y0, tag_y1, (52, 108, 232), (18, 46, 128)), (0, 0), tmask)
    td.line(poly + [poly[0]], fill=NAVY, width=7 * K, joint="curve")
    td.line([(tag_x0 + tl + 8 * K, tag_y0 + 6 * K), (tag_x1 + tl - 8 * K, tag_y0 + 6 * K)], fill=(140, 180, 255, 150), width=3 * K)
    cy = (tag_y0 + tag_y1) // 2
    words, _ = slanted((W, H), word, wsize, int(tag_x0 + 45 * K + tl / 2), cy, 6 * K, (255, 255, 255), (206, 218, 246), spacing=wsp)

    fg = Image.alpha_composite(Image.alpha_composite(Image.alpha_composite(stripe, tag), words), gt)
    shadow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    shadow.paste((0, 0, 0, 170), (12 * K, 16 * K), fg.getchannel("A"))
    art = Image.alpha_composite(art, shadow.filter(ImageFilter.GaussianBlur(14 * K)))
    art = Image.alpha_composite(art, fg)
    return art.resize((LW, LH), Image.LANCZOS)


def banner(hd):
    src = Image.open(os.path.join(hd, "ui_fe_menu.png")).convert("RGB")
    s = BW / src.width
    img = src.resize((BW, round(src.height * s)), Image.LANCZOS)
    top = round(img.height * 0.40) - BH // 2   # the horizon a little above the middle
    return img.crop((0, top, BW, top + BH))


def main():
    hd = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "bin", "hd")
    os.makedirs(OUT, exist_ok=True)
    lg = logo()
    lg.save(os.path.join(OUT, "logo.png"), optimize=True)
    bd = banner(hd)
    bd.save(os.path.join(OUT, "backdrop.jpg"), quality=90, optimize=True, progressive=True)
    pv = bd.convert("RGBA")
    h = 400
    small = lg.resize((round(LW * h / LH), h), Image.LANCZOS)
    pv.alpha_composite(small, (60, (BH - h) // 2))
    pv.convert("RGB").save(os.path.join(OUT, "preview-backdrop-with-logo.jpg"), quality=90, optimize=True)
    print("wrote logo.png, backdrop.jpg, preview-backdrop-with-logo.jpg in", OUT)


if __name__ == "__main__":
    main()
