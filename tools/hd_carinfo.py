"""The car descriptions of GT mode's dealers as text, for the redrawn INFO page
(runtime/gt_dealer.cpp): read from your disc into the HD asset folder.

The game's description pages (CI<car>.slt in MENU_IMG.ARC, see gt_menu_arc.py)
are single 640 x 480 pictures with the text baked in: a title and two columns.
Each title and column is cut out, enlarged and read by Windows' own OCR engine
(tools/winocr.ps1, Windows.Media.Ocr: needs the English OCR language, which
English Windows has). The lines are joined back into paragraphs (a hyphen at a
line's end is dropped where it splits a word) and written to

  <hd>/carinfo.txt    [CINQ15N]              the page (picture) name
                      title=Silvia S14
                      p=The S14 was ...      one line per paragraph

The text comes from your disc and stays in that folder.

    py -3 tools/hd_carinfo.py "<disc .bin or .cue>" build/bin/hd [--keep crops_dir]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

from PIL import Image, ImageOps

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gt_menu_arc import MenuArc  # noqa: E402

SCALES = (3, 4, 2)   # each crop is read at these sizes; the cleanest reading is kept
SUSPECT = re.compile(r"fU\b|\b[I1l|] (?=\d)| [I1l|]$|1iter|[I1l][O0]\b|[^\x20-\x7e\u2018-\u201d\u2013\u2014]")


def grey_image(idx, pal):
    """The picture's grey pixels (the text) as an L image; colours (the EXIT button) dropped."""
    lut = []
    for r, g, b in pal:
        lut.append(g if abs(r - g) < 10 and abs(b - g) < 10 else 0)
    return Image.frombytes("L", (640, 480), bytes(lut[v] for v in idx))


def bands(rows, y0, y1):
    out, y = [], y0
    while y < y1:
        if rows[y]:
            s = y
            while y < y1 and rows[y]:
                y += 1
            out.append((s, y))
        else:
            y += 1
    return out


def layout(im):
    """([title line boxes], [column boxes]) in picture px, or None."""
    px = im.load()
    rows = [sum(1 for x in range(40, 640) if px[x, y] > 40) for y in range(480)]
    lines = [b for b in bands(rows, 180, 480) if b[1] - b[0] >= 4]
    if not lines:
        return None
    # the title: the first tall line (letters about 18 px high), on some pages a second one;
    # body lines are 13-15 px (or more where touching lines run together)
    k = next((i for i, b in enumerate(lines) if b[1] - b[0] >= 16), None)
    if k is None:
        return None
    titles = [lines[k]]
    while (k + 1 < len(lines) and 16 <= lines[k + 1][1] - lines[k + 1][0] <= 28 and lines[k + 1][0] - titles[-1][1] < 12 and
           lines[k + 2][0] - lines[k + 1][1] >= 3 if k + 2 < len(lines) else False):
        k += 1
        titles.append(lines[k])
    body_y0 = titles[-1][1] + 2
    body = [b for b in lines if b[0] >= body_y0]
    if not body:
        return None
    body_y1 = body[-1][1]
    cols = [sum(1 for y in range(body_y0, body_y1) if px[x, y] > 40) for x in range(640)]
    xs = [x for x in range(640) if cols[x]]
    bx0, bx1 = xs[0], xs[-1] + 1
    # the gutter: the widest run of empty columns in the middle third
    best, run, at = 0, 0, None
    for x in range(bx0 + 120, bx1 - 120):
        run = run + 1 if cols[x] == 0 else 0
        if run > best:
            best, at = run, x - run + 1
    tbox = []
    for t in titles:
        tcols = [x for x in range(640) if any(px[x, y] > 40 for y in range(t[0], t[1]))]
        tbox.append((max(0, tcols[0] - 4), t[0] - 3, min(640, tcols[-1] + 5), t[1] + 3))
    if at is None or best < 6:
        return tbox, [(bx0 - 4, body_y0 - 3, bx1 + 4, body_y1 + 3)]
    return tbox, [(bx0 - 4, body_y0 - 3, at + 2, body_y1 + 3), (at + best - 2, body_y0 - 3, bx1 + 4, body_y1 + 3)]


def crop_for_ocr(im, box, scale):
    c = im.crop(box)
    c = c.resize((c.width * scale, c.height * scale), Image.LANCZOS)
    c = ImageOps.invert(c)
    pad = Image.new("L", (c.width + 80, c.height + 80), 255)
    pad.paste(c, (40, 40))
    return pad


def run_ocr(folder):
    ps = os.path.join(os.path.dirname(os.path.abspath(__file__)), "winocr.ps1")
    out = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", ps, folder],
                         capture_output=True, timeout=1800)
    if out.returncode != 0:
        sys.exit("OCR failed: " + out.stderr.decode("utf-8", "replace"))
    res, cur = {}, None
    for line in out.stdout.decode("utf-8-sig", "replace").splitlines():
        if line.startswith("## "):
            cur = res.setdefault(line[3:].strip(), [])
        elif cur is not None and line.count("\t") >= 4:
            x, y, w, h, t = line.split("\t", 4)
            cur.append((float(x), float(y), float(w), float(h), t.strip()))
    return res


FIXES = [
    (re.compile("[\u2018\u2019\u00b4`]"), "'"), (re.compile("[\u201c\u201d]"), '"'),
    (re.compile("[\u2013\u2014]"), "-"), (re.compile("\u2026"), "..."),
    (re.compile(r"(?<=[\d\s.-])1b(?=[\s.,/-]|$)"), "lb"), (re.compile(r"\b1b\.?ft\b"), "lb ft"),
    (re.compile(r"\blbft\b"), "lb ft"), (re.compile(r"(?<=\d)(?=hp\b)"), " "),
    # "/" read as I, 1, l or U: 276 hp / 6500 rpm, 79.5 lb ft / 4000 rpm, 10.6 lb / hp
    (re.compile(r"\b(hp|ft|ps) ?[I1l|] (?=\d)"), r"\1 / "),
    (re.compile(r"\b(hp|ft|ps) 1(\d{4}) ?rpm\b"), r"\1 / \2 rpm"),
    (re.compile(r"\bft ?U (?=rpm)"), "ft / "),
    (re.compile(r"\b(lb|kg) [I1l|] (hp|ps)\b"), r"\1 / \2"),
    # 10 read as IO, 1 as I or l, "liter" as "1iter" (and run into the next word)
    (re.compile(r"\bV[I1l][O0]\b"), "V10"), (re.compile(r"/[I1l][O0]\b"), "/10"),
    (re.compile(r"\b1iter"), "liter"), (re.compile(r"liter(?=V\d)"), "liter "),
    (re.compile(r"\bLT[I1l]\b"), "LT1"), (re.compile(r"\bZR-[Il]\b"), "ZR-1"),
    (re.compile(r",(?=[A-Za-z])"), ", "),
    (re.compile(r"\s+([,.;:!?])"), r"\1"), (re.compile(r"\(\s+"), "("), (re.compile(r"\s+\)"), ")"),
    (re.compile(r" {2,}"), " "),
]


def clean(s):
    for rx, rep in FIXES:
        s = rx.sub(rep, s)
    return "".join(ch for ch in s if 32 <= ord(ch) < 127).strip()


def paragraphs(lines):
    """OCR lines (x, y, w, h, text, column width), in reading order -> paragraphs."""
    paras, cur = [], ""
    for i, (x, y, w, h, t, col_w) in enumerate(lines):
        t = clean(t)
        if not t:
            continue
        if cur.endswith("-") and t[:1].islower():
            left = re.search(r"([A-Za-z]+)-$", cur)
            right = re.match(r"[a-z]+", t)
            # a word split over the lines (buy-ers, des-igned), not a compound (multi-ring)
            if left and right and (len(left.group(1)) <= 3 or len(right.group(0)) <= 3):
                cur = cur[:-1] + t
            else:
                cur += t
        elif cur:
            cur += " " + t
        else:
            cur = t
        # a short line ending a sentence closes the paragraph
        if t[-1:] in ".!?" and w < col_w * 0.8 and i + 1 < len(lines):
            paras.append(cur)
            cur = ""
    if cur:
        paras.append(cur)
    return [clean(p) for p in paras]   # again: some fixes span a line break


TITLE_FIXES = [
    (re.compile(r"(?<=[A-Za-z0-9] )[I1l|](?= [A-Z])"), "/"),   # Levin / Sprinter
    (re.compile(r"\b([a-z])(?=[A-Z0-9]+\b)"), lambda m: m.group(1).upper()),   # 180 sX
    (re.compile(r"\bIll\b"), "III"), (re.compile(r"(?<=Mark )11\b"), "II"),
]
TITLE_SUSPECT = re.compile(r"\b[a-z]+[A-Z]|\b[a-z]{1,3}$|\bIll\b| [I1l|] ")


def best_reading(res, name, box, title=False):
    """The cleanest of a crop's readings: [(x, y, w, h, text, column width)] in picture-scaled px."""
    best = None
    for s in SCALES:
        ls = sorted(res.get("%s@%d.png" % (name, s), []), key=lambda l: l[1])
        text = " ".join(l[4] for l in ls)
        if title:
            score = (len(SUSPECT.findall(text)) + len(TITLE_SUSPECT.findall(text))) * 10 - len(text)
        else:
            score = len(SUSPECT.findall(text)) * 10 - len(text) // 40
        score += 1000 if not text else 0
        if best is None or score < best[0]:
            w = box[2] - box[0] - 8
            best = (score, [(x / s, y / s, lw / s, h / s, t, w) for x, y, lw, h, t in ls])
    return best[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("disc")
    ap.add_argument("hd")
    ap.add_argument("--keep", help="keep the OCR crops in this folder")
    a = ap.parse_args()
    disc = a.disc
    if disc.lower().endswith(".cue"):
        m = re.search(r'FILE\s+"([^"]+)"', open(disc, encoding="latin-1").read())
        disc = os.path.join(os.path.dirname(disc), m.group(1))
    arc = MenuArc(disc)
    names = [n for n in arc.pic_names if n.startswith("ci") and n.endswith(".slt")]
    work = a.keep or tempfile.mkdtemp(prefix="gt_carinfo_")
    os.makedirs(work, exist_ok=True)
    boxes = {}
    for n in names:
        im = grey_image(*arc.picture(n))
        lay = layout(im)
        if not lay:
            print("no text layout:", n)
            continue
        key = n[:-4].upper()
        tbox, cols = lay
        boxes[key] = (tbox, cols)
        for s in SCALES:
            for i, t in enumerate(tbox):
                crop_for_ocr(im, t, s).save(os.path.join(work, "%s_0%d@%d.png" % (key, i, s)))
            for i, c in enumerate(cols):
                crop_for_ocr(im, c, s).save(os.path.join(work, "%s_%d@%d.png" % (key, i + 1, s)))
    print("reading %d pages ..." % len(boxes))
    res = run_ocr(work)
    os.makedirs(a.hd, exist_ok=True)
    out = ["# GT mode's car descriptions, read from the disc's pictures by tools/hd_carinfo.py", ""]
    for key in sorted(boxes):
        tbox, cols = boxes[key]
        heads = []
        for i, t in enumerate(tbox):
            h = clean(" ".join(l[4] for l in best_reading(res, "%s_0%d" % (key, i), t, True)))
            for rx, rep in TITLE_FIXES:
                h = rx.sub(rep, h)
            heads.append(h)
        heads = [h for h in heads if h]
        lines = []
        for i, c in enumerate(cols):
            lines += best_reading(res, "%s_%d" % (key, i + 1), c)
        paras = paragraphs(lines)
        out.append("[%s]" % key)
        out.append("title=" + (heads[0] if heads else ""))
        out += ["sub=" + h for h in heads[1:]]
        out += ["p=" + p for p in paras]
        out.append("")
    path = os.path.join(a.hd, "carinfo.txt")
    open(path, "w", encoding="ascii", errors="replace", newline="\n").write("\n".join(out))
    print("wrote", path)
    if not a.keep:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
