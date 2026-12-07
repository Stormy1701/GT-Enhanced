"""Draw the application icon: a dark blue rounded tile with a slanted "GT",
a red speed stripe under it and "Enhanced" below.
Original artwork, no game data.

    py tools/make_icon.py            -> runtime/gtrecomp.ico + docs/recomplauncher/icon.png
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

S = 1024  # drawn large, downsampled into every size
R0, R1, RAD = 24, S - 24, 200  # tile rect and corner radius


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


def slanted_text(word, size, cy, max_w, stroke, sh=0.24):
    """White-to-silver lettering with a dark navy outline, sheared to slant right,
    centred on the tile at height cy and shrunk to fit max_w."""
    f = font(size)
    probe = ImageDraw.Draw(Image.new("L", (1, 1)))
    while probe.textbbox((0, 0), word, font=f, stroke_width=stroke)[2] > max_w and size > 20:
        size -= 8
        f = font(size)
    txt = Image.new("RGBA", (S * 2, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(txt)
    box = d.textbbox((0, 0), word, font=f)
    tw, th = box[2] - box[0], box[3] - box[1]
    ox, oy = (S * 2 - tw) // 2 - box[0], cy - th // 2 - box[1]
    d.text((ox, oy), word, font=f, fill=(255, 255, 255, 255), stroke_width=stroke, stroke_fill=(10, 22, 60, 255))
    # vertical gradient fill: bright white top to cool silver-blue bottom
    grad = Image.new("RGBA", txt.size)
    gd = ImageDraw.Draw(grad)
    top, bot = oy + box[1], oy + box[1] + th
    for y in range(txt.size[1]):
        t = min(max((y - top) / max(bot - top, 1), 0), 1)
        gd.line([(0, y), (txt.size[0], y)], fill=(int(255 - 70 * t), int(255 - 55 * t), int(255 - 15 * t), 255))
    fill_mask = Image.new("L", txt.size, 0)
    ImageDraw.Draw(fill_mask).text((ox, oy), word, font=f, fill=255)
    txt.paste(grad, (0, 0), fill_mask)
    # shear about the text's own centre line so it stays centred
    txt = txt.transform(txt.size, Image.AFFINE, (1, sh, -sh * cy, 0, 1, 0), Image.BICUBIC)
    return txt.crop((S // 2, 0, S // 2 + S, S))


def draw():
    tile_mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(tile_mask).rounded_rectangle([R0, R0, R1, R1], radius=RAD, fill=255)

    # background: deep blue to near black, with a soft glow behind the letters
    bg = Image.new("RGBA", (S, S))
    bd = ImageDraw.Draw(bg)
    for y in range(S):
        t = y / S
        bd.line([(0, y), (S, y)], fill=(int(18 + 10 * (1 - t)), int(40 + 22 * (1 - t)), int(92 + 40 * (1 - t)), 255))
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([140, 60, 884, 560], fill=(70, 140, 255, 90))
    bg = Image.alpha_composite(bg, glow.filter(ImageFilter.GaussianBlur(120)))

    txt = Image.alpha_composite(slanted_text("GT", 520, 355, 760, 24),
                                slanted_text("Enhanced", 210, 780, 800, 14))

    # red speed stripe under the letters
    stripe = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sd = ImageDraw.Draw(stripe)
    sy0, sy1 = 595, 639
    sd.polygon([(150, sy1), (196, sy0), (900, sy0), (854, sy1)], fill=(226, 32, 40, 255))
    sd.polygon([(110, sy1), (130, sy0), (170, sy0), (150, sy1)], fill=(226, 32, 40, 255))
    sd.polygon([(70, sy1), (84, sy0), (112, sy0), (96, sy1)], fill=(226, 32, 40, 255))

    shadow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    shadow.paste((0, 0, 0, 180), (16, 22), Image.alpha_composite(txt, stripe).getchannel("A"))
    bg = Image.alpha_composite(bg, shadow.filter(ImageFilter.GaussianBlur(18)))
    bg = Image.alpha_composite(bg, stripe)
    bg = Image.alpha_composite(bg, txt)

    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    img.paste(bg, (0, 0), tile_mask)
    ImageDraw.Draw(img).rounded_rectangle([R0, R0, R1, R1], radius=RAD, outline=(255, 255, 255, 46), width=10)
    return img


def main():
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    ico = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "runtime", "gtrecomp.ico")
    png = sys.argv[2] if len(sys.argv) > 2 else os.path.join(root, "docs", "recomplauncher", "icon.png")
    img = draw()
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    img.resize((256, 256), Image.LANCZOS).save(ico, sizes=[(s, s) for s in sizes])
    os.makedirs(os.path.dirname(png), exist_ok=True)
    img.resize((512, 512), Image.LANCZOS).save(png, optimize=True)
    print("wrote", ico, "and", png)


if __name__ == "__main__":
    main()
