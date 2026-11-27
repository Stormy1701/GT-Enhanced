"""GT race sky models ("@(#)GT-SKY" blocks in the course data).

A sky model is a list of int16 vertices (world orientation, Y up) and a list of
polygon records, each a pair of vertex-index words followed by a ready-made
GPU packet (the game only writes the projected XY into it): flat / Gouraud
polygons for the dome, 4-bit textured quads for the ring of distant mountains
around the horizon.

GT_SKYLOG=1 makes the runtime write the model of the course being raced to
sky_<course>.bin (gt_sky.cpp). This module parses it and rasterises it into an
equirectangular panorama (same mapping as the runtime's HD sky lookup:
u = atan2(x, z) / 2pi + 0.5, v = acos(y) / pi), the reference the HD skies of
tools/hd_sky.py are painted over.

    py -3.12 tools/sky_model.py sky_<course>.bin [vram.bmp] [out.png]
"""
import math
import struct
import sys

import numpy as np

BASE = 0x800D000C   # where the model sits in RAM in every course seen so far


class Poly:
    def __init__(self, cmd, verts, cols, uvs, clut, tpage):
        self.cmd, self.verts, self.cols, self.uvs, self.clut, self.tpage = cmd, verts, cols, uvs, clut, tpage

    @property
    def textured(self):
        return bool(self.cmd & 4)

    @property
    def semi(self):
        return bool(self.cmd & 2)


def parse(d, base=BASE):
    def u32(a):
        return struct.unpack_from('<I', d, a - base)[0]
    assert d[:10] == b'@(#)GT-SKY', 'not a GT sky model'
    vb, prims, nv = u32(base + 0x18), u32(base + 0x1C), u32(base + 0x24)
    counts = struct.unpack_from('<6H', d, 0x28)
    verts = np.array([struct.unpack_from('<hhh', d, vb - base + 8 * i) for i in range(nv)], np.float64)
    polys = []
    a = prims
    for _ in range(sum(counts)):
        w0, w1, tag = u32(a), u32(a + 4), u32(a + 8)
        n = tag >> 24
        w = [u32(a + 12 + 4 * k) for k in range(n)]
        cmd = w[0] >> 24
        quad, shaded, tex = cmd & 8, cmd & 0x10, cmd & 4
        nvx = 4 if quad else 3
        idx = [w0 & 0xFFF, (w0 >> 12) & 0xFFF, w1 & 0xFFF, (w1 >> 12) & 0xFFF][:nvx]
        cols, uvs, clut, tpage = [], [], None, None
        pos, col = 1, w[0] & 0xFFFFFF
        for v in range(nvx):
            if shaded and v > 0:
                col = w[pos] & 0xFFFFFF
                pos += 1
            pos += 1   # xy
            if tex:
                t = w[pos]
                pos += 1
                uvs.append((t & 0xFF, (t >> 8) & 0xFF))
                if v == 0:
                    clut = t >> 16
                elif v == 1:
                    tpage = t >> 16
            cols.append(col)
        polys.append(Poly(cmd, idx, cols, uvs, clut, tpage))
        a += 12 + 4 * n
    return verts, polys


def fill_colours(d):
    """The two flat fills drawn under the sky (sky colour, ground colour) as 0xBBGGRR."""
    a, b = struct.unpack_from('<II', d, 0x10)
    return a & 0xFFFFFF, b & 0xFFFFFF


def bgr(c):
    return np.array([c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF], np.float64)


def directions(W, H):
    ys, xs = np.mgrid[0:H, 0:W].astype(np.float64)
    az = ((xs + 0.5) / W - 0.5) * 2 * math.pi
    el = (0.5 - (ys + 0.5) / H) * math.pi
    return np.stack([np.cos(el) * np.sin(az), np.sin(el), np.cos(el) * np.cos(az)], -1)


def vram_from_bmp(path):
    """Raw 15-bit VRAM from the headless dump (vram_NNNNN.bmp, 24-bit, 1024x512)."""
    from PIL import Image
    a = np.asarray(Image.open(path).convert('RGB')).astype(np.uint32)
    return (a[..., 0] >> 3) | ((a[..., 1] >> 3) << 5) | ((a[..., 2] >> 3) << 10)


def c15(c):
    return np.stack([(c & 31), (c >> 5) & 31, (c >> 10) & 31], -1) * (255.0 / 31.0)


def tex_lookup(vram, tpage, clut, u, v):
    """Texels (RGB 0..255, alpha 0/1) of a 4/8-bit page at integer u, v."""
    tx, ty = (tpage & 15) * 64, ((tpage >> 4) & 1) * 256
    depth = (tpage >> 7) & 3
    cx, cy = (clut & 0x3F) * 16, (clut >> 6) & 0x1FF
    u = np.clip(u, 0, 255).astype(np.int64)
    v = np.clip(v, 0, 255).astype(np.int64)
    if depth == 0:
        word = vram[ty + v, tx + u // 4]
        i = (word >> (4 * (u % 4))) & 15
    else:
        word = vram[ty + v, tx + u // 2]
        i = (word >> (8 * (u % 2))) & 255
    c = vram[cy, cx + i]
    return c15(c), (c != 0).astype(np.float64)


def rasterise(verts, polys, W=1024, H=512, vram=None, dome=True, ring=True):
    """RGBA panorama (0..255 colour, alpha = covered) of the model."""
    D = directions(W, H).reshape(-1, 3)
    out = np.zeros((D.shape[0], 3))
    alpha = np.zeros(D.shape[0])
    unit = verts / np.linalg.norm(verts, axis=1, keepdims=True)
    for p in polys:
        if p.textured and (not ring or vram is None):
            continue
        if not p.textured and not dome:
            continue
        tris = [(0, 1, 2)] + ([(1, 3, 2)] if len(p.verts) == 4 else [])
        for t in tris:
            P = [unit[p.verts[k]] for k in t]
            # rays from the origin through the triangle: barycentrics of the
            # direction in the basis of the three vertex directions
            M = np.stack(P, 1)
            try:
                Mi = np.linalg.inv(M)
            except np.linalg.LinAlgError:
                continue
            # cheap reject by angle to the triangle's centre
            ctr = sum(P) / 3
            ctr /= np.linalg.norm(ctr)
            rad = max(math.acos(np.clip(np.dot(ctr, q), -1, 1)) for q in P) + 1e-3
            sel = np.nonzero(D @ ctr > math.cos(rad))[0]
            if not len(sel):
                continue
            b = D[sel] @ Mi.T
            inside = (b >= -1e-9).all(1)
            sel, b = sel[inside], b[inside]
            if not len(sel):
                continue
            b = b / b.sum(1, keepdims=True)
            if p.textured:
                uv = np.array([p.uvs[k] for k in t], np.float64)
                u = b @ uv[:, 0]
                v = b @ uv[:, 1]
                rgb, a = tex_lookup(vram, p.tpage, p.clut, np.floor(u), np.floor(v))
                cm = np.stack([bgr(p.cols[0])] * len(sel)) / 128.0
                rgb = np.clip(rgb * cm, 0, 255)
                keep = a > 0
                out[sel[keep]] = rgb[keep]
                alpha[sel[keep]] = 1
            else:
                cols = np.stack([bgr(p.cols[k]) for k in t])
                out[sel] = b @ cols
                alpha[sel] = 1
    return out.reshape(H, W, 3), alpha.reshape(H, W)


if __name__ == '__main__':
    from PIL import Image
    d = open(sys.argv[1], 'rb').read()
    verts, polys = parse(d)
    vram = vram_from_bmp(sys.argv[2]) if len(sys.argv) > 2 else None
    rgb, a = rasterise(verts, polys, vram=vram)
    sky, ground = fill_colours(d)
    bg = np.where(directions(*rgb.shape[1::-1])[..., 1:2] >= 0, bgr(sky), bgr(ground))
    img = rgb * a[..., None] + bg * (1 - a[..., None])
    out = sys.argv[3] if len(sys.argv) > 3 else sys.argv[1].rsplit('.', 1)[0] + '_ref.png'
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(out)
    el = np.degrees(np.arctan2(verts[:, 1], np.hypot(verts[:, 0], verts[:, 2])))
    print(out, 'polys', len(polys), 'textured', sum(p.textured for p in polys),
          'ring elevations %.1f..%.1f' % (min(el[v] for p in polys if p.textured for v in p.verts),
                                         max(el[v] for p in polys if p.textured for v in p.verts)) if any(p.textured for p in polys) else '')
