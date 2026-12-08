"""Draw a version banner for the recomp-news feed (1280x400, like the site's banners):
the loading screen's backdrop, the RecompLauncher logo (tools/make_logo.py) and
"VERSION x.y.z".

    py -3.12 tools/make_news_banner.py 0.9.1 [out.png]
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
ART = os.path.join(ROOT, "docs", "recomplauncher")
BG = os.path.join(ROOT, "build", "bin", "hd", "ui_fe_loading.png")   # tools/hd_scenes.py
BG_Y = 0.17                # where the band sits in the backdrop, 0 top .. 1 bottom
W, H = 1280, 400
K = 2
RED = (226, 32, 40, 255)
BLUE = (30, 74, 190, 255)
NAVY = (10, 22, 60, 255)


def font(size, italic=False):
    names = ("bahnschrift.ttf", "arialbi.ttf" if italic else "arialbd.ttf")
    for name in names:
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


def slant(img, k=0.18):
    w, h = img.size
    return img.transform((w + int(h * k), h), Image.AFFINE, (1, k, -h * k, 0, 1, 0), Image.BICUBIC)


def text_layer(txt, size, fill, outline=None, ow=0):
    f = font(size)
    l, t, r, b = f.getbbox(txt, stroke_width=ow)
    im = Image.new("RGBA", (r - l + 8, b - t + 8), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((4 - l, 4 - t), txt, font=f, fill=fill,
                            stroke_width=ow, stroke_fill=outline)
    return slant(im)


def main():
    ver = sys.argv[1] if len(sys.argv) > 1 else "0.9.1"
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "build", f"news_v{ver}.png")
    w, h = W * K, H * K

    # backdrop: the loading screen's night straight (light trails under the lamps),
    # a band through the horizon, a little darker behind the text on the right
    bd = Image.open(BG).convert("RGBA")
    s = max(w / bd.width, h / bd.height)
    bd = bd.resize((round(bd.width * s), round(bd.height * s)), Image.LANCZOS)
    x = (bd.width - w) // 2
    y = int((bd.height - h) * BG_Y)
    img = bd.crop((x, y, x + w, y + h))

    shade = Image.new("RGBA", (w, h))
    sd = ImageDraw.Draw(shade)
    for i in range(w):
        a = int(max(0.0, (i / w - 0.45) / 0.55) ** 1.2 * 120)
        sd.line([(i, 0), (i, h)], fill=(6, 8, 18, a))
    img = Image.alpha_composite(img, shade)

    # logo on the left
    logo = Image.open(os.path.join(ART, "logo.png")).convert("RGBA")
    lh = int(h * 0.86)
    logo = logo.resize((round(logo.width * lh / logo.height), lh), Image.LANCZOS)
    sh = Image.new("RGBA", logo.size, (0, 0, 0, 0))
    sh.putalpha(logo.getchannel("A").point(lambda v: v * 0.55))
    sh = sh.filter(ImageFilter.GaussianBlur(14 * K))
    lx, ly = int(10 * K), (h - lh) // 2
    img.alpha_composite(sh, (lx + 8 * K, ly + 10 * K))
    img.alpha_composite(logo, (lx, ly))

    # right: red stripe, "VERSION", the number, a blue tag
    cx = int(w * 0.585)
    d = ImageDraw.Draw(img)
    sy = int(h * 0.20)
    d.polygon([(cx + 40 * K, sy), (w, sy), (w, sy + 12 * K), (cx + 28 * K, sy + 12 * K)], fill=RED)

    lab = text_layer("VERSION", 44 * K, (235, 240, 252, 255))
    img.alpha_composite(lab, (cx + 44 * K, sy + 26 * K))

    num = text_layer(ver, 150 * K, (255, 255, 255, 255), NAVY, 7 * K)
    glow = Image.new("RGBA", num.size, (0, 0, 0, 0))
    glow.putalpha(num.getchannel("A").point(lambda v: v * 0.6))
    glow = glow.filter(ImageFilter.GaussianBlur(10 * K))
    ny = sy + 78 * K
    img.alpha_composite(glow, (cx + 30 * K, ny + 8 * K))
    img.alpha_composite(num, (cx + 24 * K, ny))

    tag = text_layer("UPDATE OUT NOW", 30 * K, (255, 255, 255, 255))
    ty = ny + num.height + 12 * K
    tw, th = tag.size
    px0 = cx + 40 * K
    d = ImageDraw.Draw(img)
    sk = int((th + 20 * K) * 0.18)
    d.polygon([(px0 + sk, ty), (px0 + tw + 40 * K + sk, ty), (px0 + tw + 40 * K, ty + th + 20 * K),
               (px0, ty + th + 20 * K)], fill=BLUE, outline=NAVY, width=3 * K)
    img.alpha_composite(tag, (px0 + 20 * K, ty + 10 * K))

    img = img.resize((W, H), Image.LANCZOS)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    img.save(out)
    print(out)


if __name__ == "__main__":
    main()
