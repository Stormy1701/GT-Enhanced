#!/usr/bin/env python3
"""GTMENU's page and picture archives on the Gran Turismo (USA) disc.

  MENU_RAW.ARC   GT-ARC of sections: 0 page names (*.htm), 1 picture names
                 (*.slt / *.tim), 5 the compiled pages (GTHTML), one per name
  MENU_IMG.ARC   six GT-ARC copies of the pictures (index = MENU_RAW section
                 1's name list); copy 0 is the one used here
  GT-ARC         "@(#)GT-ARC", u16 at +14 = entry count (bit 15: entries are
                 compressed), then {u32 offset, u32 stored size, u32 size}
  LZ             flag byte LSB first: 0 = a literal, 1 = a length byte (+3),
                 then an offset byte (high bit set: 15 bits with the next byte);
                 copy from out[-offset - 1]
  .slt picture   GT-ARC: a 16-colour CLUT (15-bit BGR), then 4-bit tiles,
                 256 / 256 / 128 wide, two rows (256 + 224 high) = 640 x 480

Usage: gt_menu_arc.py <disc .bin> png <name.slt> <out.png>
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from psxiso import Disc, walk  # noqa: E402


def lz(b, size):
    o = bytearray()
    i = 0
    while len(o) < size and i < len(b):
        f = b[i]
        i += 1
        for k in range(8):
            if len(o) >= size or i >= len(b):
                break
            if not (f >> k) & 1:
                o.append(b[i])
                i += 1
            else:
                ln = b[i] + 3
                off = b[i + 1]
                i += 2
                if off & 0x80:
                    off = ((off & 0x7F) << 8) | b[i]
                    i += 1
                for _ in range(ln):
                    o.append(o[-off - 1])
    return bytes(o)


def arc_entries(d, base=0):
    assert d[base:base + 10] == b"@(#)GT-ARC", "not a GT-ARC"
    n = struct.unpack_from("<H", d, base + 14)[0] & 0x7FFF
    return [struct.unpack_from("<III", d, base + 16 + 12 * i) for i in range(n)]


def arc_item(d, e, base=0):
    off, cs, us = e
    s = d[base + off:base + off + cs]
    return lz(s, us) if cs != us else s


class MenuArc:
    def __init__(self, disc_path):
        disc = Disc(disc_path)
        files = {p.upper().lstrip("/"): (lba, ln) for p, lba, ln, isdir in walk(disc) if not isdir}
        self.raw = disc.read(*files["MENU_RAW.ARC"])
        self.img = disc.read(*files["MENU_IMG.ARC"])
        rs = arc_entries(self.raw)
        self.page_names = arc_item(self.raw, rs[0]).decode("latin-1").split("\n")
        self.pic_names = arc_item(self.raw, rs[1]).decode("latin-1").split("\n")
        self.pages_arc = arc_item(self.raw, rs[5])
        self.pages = arc_entries(self.pages_arc)
        self.img_base = arc_entries(self.img)[0][0]
        self.pics = arc_entries(self.img, self.img_base)

    def page(self, name):
        return arc_item(self.pages_arc, self.pages[self.page_names.index(name.lower())])

    def picture_data(self, name):
        return arc_item(self.img, self.pics[self.pic_names.index(name.lower())], self.img_base)

    def picture(self, name):
        """(indices: 640 x 480 bytes of CLUT indices, clut: 16 x (r, g, b))"""
        p = self.picture_data(name)
        ents = arc_entries(p)
        parts = [arc_item(p, e) for e in ents]
        clut = struct.unpack("<16H", parts[0][:32])
        pal = [((c & 31) * 255 // 31, ((c >> 5) & 31) * 255 // 31, ((c >> 10) & 31) * 255 // 31) for c in clut]
        idx = bytearray(640 * 480)
        widths, xs = (256, 256, 128), (0, 256, 512)
        k, y = 1, 0
        for row in range(2):
            h = 0
            for col in range(3):
                t = parts[k]
                k += 1
                w = widths[col]
                h = len(t) * 2 // w
                for j in range(h):
                    if y + j >= 480:
                        break
                    line = (y + j) * 640 + xs[col]
                    rowb = t[j * w // 2:(j + 1) * w // 2]
                    for i, b in enumerate(rowb):
                        idx[line + 2 * i] = b & 15
                        idx[line + 2 * i + 1] = b >> 4
            y += h
        return bytes(idx), pal


def to_image(idx, pal):
    from PIL import Image
    im = Image.frombytes("P", (640, 480), idx)
    flat = []
    for c in pal:
        flat += list(c)
    im.putpalette(flat + [0] * (768 - len(flat)))
    return im.convert("RGB")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    arc = MenuArc(sys.argv[1])
    if sys.argv[2] == "png":
        idx, pal = arc.picture(sys.argv[3])
        to_image(idx, pal).save(sys.argv[4])
    elif sys.argv[2] == "list":
        for n in arc.pic_names:
            print(n)
