"""Tuning shop part pictures for the redrawn GT mode shops (runtime/gt_dealer.cpp),
drawn from scratch and written to the HD asset folder:

  ui_partpic_<name>.png   a part page's drawing: white technical line art on a
                          black silhouette (transparent round it), like the
                          game's own part pictures, 1600 x 727 (the page's
                          picture box). Each part is a small 3D model built
                          here from solids (lathed profiles, cylinders, swept
                          pipes, helical springs, gears, extruded plates,
                          boxes) and drawn by a z-buffered rasteriser in numpy;
                          the lines come from its buffers (silhouettes, depth
                          jumps, creases, part boundaries), so hidden lines are
                          really hidden. Weight reduction is an exploded
                          body shell (doors off, bonnet and boot lid lifted).
  ui_parttile_<name>.png  the shop hub's eight category pictures: flat grey
                          pictograms with dark detail lines, the same subjects
                          and layout as the game's, as 2D vector shapes, 512
                          square

    py -3.12 tools/hd_parts.py build/bin/hd [--only brake,turbo] [--sheet sheet.png]

Nothing here comes from the game's pictures: they were only looked at for
what each one shows and from which side.
"""
import argparse
import math
import os
import time

import numpy as np
from PIL import Image, ImageFilter

F32 = np.float32


# ------------------------------------------------------------------ geometry

def norm(v):
    v = np.asarray(v, F32)
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    return v / np.maximum(n, 1e-9)


def basis(axis):
    """An orthonormal frame (u, v, w) with w along axis."""
    w = norm(axis)
    a = np.array([0, 1, 0], F32) if abs(w[1]) < 0.9 else np.array([1, 0, 0], F32)
    u = norm(np.cross(a, w))
    v = np.cross(w, u)
    return u, v, w


def cam(yaw=0.0, pitch=0.0, roll=0.0):
    """A view: the model spun yaw degrees about the vertical, then tilted pitch
    degrees toward the viewer (looking down on it), then rolled in the picture."""
    y, p, r = (math.radians(a) for a in (yaw, pitch, roll))
    Ry = np.array([[math.cos(y), 0, math.sin(y)], [0, 1, 0], [-math.sin(y), 0, math.cos(y)]], F32)
    Rx = np.array([[1, 0, 0], [0, math.cos(p), -math.sin(p)], [0, math.sin(p), math.cos(p)]], F32)
    Rz = np.array([[math.cos(r), -math.sin(r), 0], [math.sin(r), math.cos(r), 0], [0, 0, 1]], F32)
    return Rz @ Rx @ Ry


def scale(x, y, z):
    return np.diag([x, y, z]).astype(F32)


def rot(yaw=0.0, pitch=0.0, roll=0.0):
    """Rotation matrix: roll about z, then pitch about x, then yaw about y (degrees)."""
    y, p, r = (math.radians(a) for a in (yaw, pitch, roll))
    Ry = np.array([[math.cos(y), 0, math.sin(y)], [0, 1, 0], [-math.sin(y), 0, math.cos(y)]], F32)
    Rx = np.array([[1, 0, 0], [0, math.cos(p), -math.sin(p)], [0, math.sin(p), math.cos(p)]], F32)
    Rz = np.array([[math.cos(r), -math.sin(r), 0], [math.sin(r), math.cos(r), 0], [0, 0, 1]], F32)
    return Ry @ Rx @ Rz


class Model:
    """Triangles with per-vertex normals, a part id and a material per triangle.
    Materials: 'steel' (bright metal), 'dark' (rubber, holes, grooves),
    'alu' (cast, duller), 'paint' (a darker painted part)."""

    MATS = {'steel': 0, 'alu': 1, 'dark': 2, 'paint': 3, 'hole': 4}

    def __init__(self):
        self.P, self.N, self.T, self.I, self.M = [], [], [], [], []
        self.n = 0
        self.ids = 0
        self.xf = [(np.eye(3, dtype=F32), np.zeros(3, F32))]

    # a transform stack: everything added inside `with m.at(...)` is moved
    def at(self, R=None, t=(0, 0, 0)):
        m = self

        class Ctx:
            def __enter__(self_):
                R0, t0 = m.xf[-1]
                R1 = np.eye(3, dtype=F32) if R is None else np.asarray(R, F32)
                m.xf.append((R0 @ R1, R0 @ np.asarray(t, F32) + t0))

            def __exit__(self_, *a):
                m.xf.pop()
        return Ctx()

    def add(self, P, N, T, mat='steel', pid=None):
        R, t = self.xf[-1]
        P = np.asarray(P, F32) @ R.T + t
        N = norm(np.asarray(N, F32) @ np.linalg.inv(R).astype(F32))
        T = np.asarray(T, np.int64)
        if pid is None:
            self.ids += 1
            pid = self.ids
        self.P.append(P)
        self.N.append(N)
        self.T.append(T + self.n)
        self.I.append(np.full(len(T), pid, np.int32))
        self.M.append(np.full(len(T), self.MATS[mat], np.int32))
        self.n += len(P)
        return pid

    def arrays(self):
        return (np.concatenate(self.P), np.concatenate(self.N), np.concatenate(self.T),
                np.concatenate(self.I), np.concatenate(self.M))

    # ---- primitives -----------------------------------------------------------

    def lathe(self, prof, c=(0, 0, 0), axis=(0, 0, 1), seg=96, mat='steel', a0=0.0, a1=2 * math.pi, pid=None,
              smooth=False):
        """Revolve a profile [(r, z), ...] about axis through c. Each profile
        segment gets its own ring of vertices (a crease at every profile
        point) unless smooth."""
        u, v, w = basis(axis)
        c = np.asarray(c, F32)
        prof = [(float(r), float(z)) for r, z in prof]
        full = abs(a1 - a0 - 2 * math.pi) < 1e-6
        na = seg + (0 if full else 1)
        ang = a0 + (a1 - a0) * np.arange(na) / seg
        ca, sa = np.cos(ang).astype(F32), np.sin(ang).astype(F32)
        radial = ca[:, None] * u + sa[:, None] * v   # na x 3
        P, N, T = [], [], []
        k = 0
        if smooth:
            # vertex normals from neighbouring segments
            pn = []
            for i in range(len(prof)):
                r0, z0 = prof[max(0, i - 1)]
                r1, z1 = prof[min(len(prof) - 1, i + 1)]
                dr, dz = r1 - r0, z1 - z0
                pn.append((dz, -dr))
            rings = [(prof[i], pn[i]) for i in range(len(prof))]
            for (r, z), (nr, nz) in rings:
                P.append(c + radial * r + w * z)
                nn = radial * nr + w * nz
                N.append(norm(nn))
            for i in range(len(prof) - 1):
                for j in range(seg):
                    a, b = i * na + j, i * na + (j + 1) % na
                    cc, d = a + na, b + na
                    T += [(a, b, d), (a, d, cc)]
            P = np.concatenate(P)
            N = np.concatenate(N)
            return self.add(P, N, T, mat, pid)
        for i in range(len(prof) - 1):
            (r0, z0), (r1, z1) = prof[i], prof[i + 1]
            dr, dz = r1 - r0, z1 - z0
            if abs(dr) + abs(dz) < 1e-9:
                continue
            nn = norm(radial * dz - w * dr)   # outward for a profile going up the axis with r
            P.append(c + radial * r0 + w * z0)
            P.append(c + radial * r1 + w * z1)
            N.append(nn)
            N.append(nn)
            for j in range(seg):
                a, b = k + j, k + (j + 1) % na
                cc, d = a + na, b + na
                T += [(a, b, d), (a, d, cc)]
            k += 2 * na
        return self.add(np.concatenate(P), np.concatenate(N), T, mat, pid)

    def cyl(self, c, axis, r, h, ri=0.0, seg=96, mat='steel', pid=None, bevel=0.0):
        """A cylinder (or tube with inner radius ri) centred on c, h long."""
        z0, z1 = -h / 2, h / 2
        b = min(bevel, h / 3, (r - ri) / 3) if bevel else 0
        if ri > 0:
            prof = [(ri, z0), (r - b, z0), (r, z0 + b), (r, z1 - b), (r - b, z1), (ri, z1), (ri, z0)]
        else:
            prof = [(0, z0), (r - b, z0), (r, z0 + b), (r, z1 - b), (r - b, z1), (0, z1)]
        prof = [p for i, p in enumerate(prof) if i == 0 or p != prof[i - 1]]
        # the inner wall must face inwards: lathe orients by profile direction
        return self.lathe(prof, c, axis, seg, mat, pid=pid)

    def box(self, c, size, R=None, mat='steel', pid=None):
        sx, sy, sz = (s / 2 for s in size)
        R = np.eye(3, dtype=F32) if R is None else np.asarray(R, F32)
        c = np.asarray(c, F32)
        P, N, T = [], [], []
        faces = [((1, 0, 0), (0, 1, 0), (0, 0, 1)), ((-1, 0, 0), (0, 0, 1), (0, 1, 0)),
                 ((0, 1, 0), (0, 0, 1), (1, 0, 0)), ((0, -1, 0), (1, 0, 0), (0, 0, 1)),
                 ((0, 0, 1), (1, 0, 0), (0, 1, 0)), ((0, 0, -1), (0, 1, 0), (1, 0, 0))]
        s = np.array([sx, sy, sz], F32)
        for n, a, b in faces:
            n, a, b = (np.array(x, F32) for x in (n, a, b))
            k = len(P)
            for du, dv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                P.append(c + R @ ((n + a * du + b * dv) * s))
                N.append(R @ n)
            T += [(k, k + 1, k + 2), (k, k + 2, k + 3)]
        return self.add(P, N, T, mat, pid)

    def extrude(self, poly, c=(0, 0, 0), axis=(0, 0, 1), depth=0.1, mat='steel', pid=None, up=None):
        """A flat 2D polygon (x, y) in the plane through c normal to axis,
        extruded depth along it (centred). Convex or star-shaped about its
        mean point (fan triangulation)."""
        u, v, w = basis(axis)
        if up is not None:
            v = norm(np.asarray(up, F32) - w * np.dot(up, w))
            u = np.cross(v, w)
        c = np.asarray(c, F32)
        poly = np.asarray(poly, F32)
        n = len(poly)
        ctr = poly.mean(0)
        P, N, T = [], [], []
        for side, sgn in ((depth / 2, 1), (-depth / 2, -1)):
            k = len(P)
            P.append(c + u * ctr[0] + v * ctr[1] + w * side)
            N.append(w * sgn)
            for x, y in poly:
                P.append(c + u * x + v * y + w * side)
                N.append(w * sgn)
            for i in range(n):
                a, b = k + 1 + i, k + 1 + (i + 1) % n
                T.append((k, a, b) if sgn > 0 else (k, b, a))
        for i in range(n):
            p0, p1 = poly[i], poly[(i + 1) % n]
            e = p1 - p0
            nn = norm(u * e[1] - v * e[0])
            k = len(P)
            for (x, y), s in ((p0, 1), (p1, 1), (p1, -1), (p0, -1)):
                P.append(c + u * x + v * y + w * depth / 2 * s)
                N.append(nn)
            T += [(k, k + 1, k + 2), (k, k + 2, k + 3)]
        return self.add(P, N, T, mat, pid)

    def tube(self, path, r, seg=32, mat='steel', pid=None, caps=True, closed=False):
        """A pipe of radius r along a 3D polyline (frames by parallel transport)."""
        path = np.asarray(path, F32)
        n = len(path)
        tang = np.zeros_like(path)
        if closed:
            tang = norm(np.roll(path, -1, 0) - np.roll(path, 1, 0))
        else:
            tang[1:-1] = path[2:] - path[:-2]
            tang[0] = path[1] - path[0]
            tang[-1] = path[-1] - path[-2]
            tang = norm(tang)
        u, _, _ = basis(tang[0])
        frames = []
        for i in range(n):
            t = tang[i]
            u = norm(u - t * np.dot(u, t))
            frames.append((u, np.cross(t, u)))
        ang = 2 * math.pi * np.arange(seg) / seg
        rs = np.broadcast_to(np.asarray(r, F32), (n,))
        P, N, T = [], [], []
        for i in range(n):
            u, v = frames[i]
            ring = np.cos(ang)[:, None] * u + np.sin(ang)[:, None] * v
            P.append(path[i] + ring * rs[i])
            N.append(ring)
        rows = n if closed else n - 1
        for i in range(rows):
            for j in range(seg):
                a, b = i * seg + j, i * seg + (j + 1) % seg
                cc, d = ((i + 1) % n) * seg + j, ((i + 1) % n) * seg + (j + 1) % seg
                T += [(a, cc, d), (a, d, b)]
        P = list(np.concatenate(P))
        N = list(np.concatenate(N))
        if caps and not closed:
            for i, sgn in ((0, -1), (n - 1, 1)):
                k = len(P)
                P.append(path[i])
                N.append(tang[i] * sgn)
                u, v = frames[i]
                for j in range(seg):
                    P.append(path[i] + (math.cos(ang[j]) * u + math.sin(ang[j]) * v) * rs[i])
                    N.append(tang[i] * sgn)
                for j in range(seg):
                    a, b = k + 1 + j, k + 1 + (j + 1) % seg
                    T.append((k, b, a) if sgn < 0 else (k, a, b))
        return self.add(P, N, T, mat, pid)

    def gear(self, c, axis, r, h, teeth, depth=None, ri=0.0, mat='steel', pid=None, helix=0.0):
        """A spur gear: a toothed outline extruded h along axis (as a lathe
        would be too smooth: built from a 2D outline)."""
        depth = depth or r * 0.12
        pts = []
        for i in range(teeth):
            a = 2 * math.pi * i / teeth
            da = 2 * math.pi / teeth
            for f, rr in ((0.0, r - depth), (0.18, r - depth), (0.3, r), (0.62, r), (0.74, r - depth)):
                aa = a + f * da
                pts.append((math.cos(aa) * rr, math.sin(aa) * rr))
        pid = self.extrude(pts, c, axis, h, mat, pid)
        return pid

    def helix(self, c, axis, R, r, turns, length, seg=24, steps=None, mat='steel', pid=None, flat_ends=True):
        u, v, w = basis(axis)
        c = np.asarray(c, F32)
        steps = steps or int(turns * 48)
        pts = []
        for i in range(steps + 1):
            t = i / steps
            a = 2 * math.pi * turns * t
            z = -length / 2 + length * t
            if flat_ends:   # closed coils at each end
                e = 0.6 / turns
                if t < e:
                    z = -length / 2 + length * e * 0.35 * (t / e)
                elif t > 1 - e:
                    z = length / 2 - length * e * 0.35 * ((1 - t) / e)
                else:
                    z = -length / 2 + length * (e * 0.35 + (t - e) / (1 - 2 * e) * (1 - 2 * e * 0.35))
            pts.append(c + (math.cos(a) * u + math.sin(a) * v) * R + w * z)
        return self.tube(pts, r, seg, mat, pid)


# ------------------------------------------------------------------ rendering

class Buffers:
    pass


def raster(model, R, size, margin=0.08, fit=None, height=None):
    """Orthographic render of model rotated by R into size wide x height
    (default size) buffers: depth (larger = nearer), normal (view space), id,
    material. The model is centred and fitted inside the margin."""
    P, N, T, I, M = model.arrays()
    V = P @ R.T
    Nv = N @ R.T
    # fit: centre and scale to the square
    Wd, Hd = size, height or size
    lo, hi = V[:, :2].min(0), V[:, :2].max(0)
    ctr = (lo + hi) / 2
    m = margin * min(Wd, Hd)
    sc = min((Wd - 2 * m) / float(hi[0] - lo[0]), (Hd - 2 * m) / float(hi[1] - lo[1]))
    sx = (V[:, 0] - ctr[0]) * sc + Wd / 2
    sy = Hd / 2 - (V[:, 1] - ctr[1]) * sc
    sz = V[:, 2]
    depth = np.full((Hd, Wd), -1e9, F32)
    nbuf = np.zeros((Hd, Wd, 3), F32)
    ibuf = np.zeros((Hd, Wd), np.int32)
    mbuf = np.full((Hd, Wd), -1, np.int32)
    X, Y, Z = sx[T], sy[T], sz[T]   # m x 3
    # back faces are kept (thin parts and inner walls need them); z-test decides
    x0 = np.clip(np.floor(X.min(1)).astype(int), 0, Wd - 1)
    x1 = np.clip(np.ceil(X.max(1)).astype(int), 0, Wd - 1)
    y0 = np.clip(np.floor(Y.min(1)).astype(int), 0, Hd - 1)
    y1 = np.clip(np.ceil(Y.max(1)).astype(int), 0, Hd - 1)
    NT = Nv[T]   # m x 3 x 3
    for k in range(len(T)):
        if x1[k] < x0[k] or y1[k] < y0[k]:
            continue
        xs = np.arange(x0[k], x1[k] + 1, dtype=F32) + 0.5
        ys = np.arange(y0[k], y1[k] + 1, dtype=F32) + 0.5
        gx, gy = np.meshgrid(xs, ys)
        (xa, xb, xc), (ya, yb, yc) = X[k], Y[k]
        den = (yb - yc) * (xa - xc) + (xc - xb) * (ya - yc)
        if abs(den) < 1e-12:
            continue
        l0 = ((yb - yc) * (gx - xc) + (xc - xb) * (gy - yc)) / den
        l1 = ((yc - ya) * (gx - xc) + (xa - xc) * (gy - yc)) / den
        l2 = 1 - l0 - l1
        inside = (l0 >= -1e-4) & (l1 >= -1e-4) & (l2 >= -1e-4)
        if not inside.any():
            continue
        z = l0 * Z[k, 0] + l1 * Z[k, 1] + l2 * Z[k, 2]
        sl = (slice(y0[k], y1[k] + 1), slice(x0[k], x1[k] + 1))
        dz = depth[sl]
        win = inside & (z > dz)
        if not win.any():
            continue
        dz[win] = z[win]
        n = l0[..., None] * NT[k, 0] + l1[..., None] * NT[k, 1] + l2[..., None] * NT[k, 2]
        nb = nbuf[sl]
        nb[win] = n[win]
        ibuf[sl][win] = I[k]
        mbuf[sl][win] = M[k]
    nbuf = norm(nbuf)
    # normals facing away (back faces seen through): flip toward the viewer
    flip = nbuf[..., 2] < 0
    nbuf[flip] *= -1
    b = Buffers()
    b.depth, b.n, b.id, b.mat, b.cover = depth, nbuf, ibuf, mbuf, mbuf >= 0
    b.scale = sc
    return b


def edges(b, crease_deg=34.0, depth_jump=None):
    """Feature lines: silhouettes, depth jumps, creases, id changes."""
    cover = b.cover
    d = b.depth
    n = b.n
    ids = b.id
    jump = depth_jump if depth_jump is not None else 6.0 / b.scale   # ~6 px worth of depth
    cosc = math.cos(math.radians(crease_deg))
    e = np.zeros(cover.shape, bool)
    for dy, dx in ((0, 1), (1, 0), (1, 1), (1, -1)):
        a = (slice(max(0, -dy), cover.shape[0] - max(0, dy)), slice(max(0, -dx), cover.shape[1] - max(0, dx)))
        c = (slice(max(0, dy), cover.shape[0] - max(0, -dy) if dy < 0 else None),
             slice(max(0, dx), cover.shape[1] - max(0, -dx) if dx < 0 else None))
        c = (slice(a[0].start + dy, a[0].stop + dy), slice(a[1].start + dx, a[1].stop + dx))
        ca, cb = cover[a], cover[c]
        sil = ca != cb
        both = ca & cb
        dj = both & (np.abs(d[a] - d[c]) > jump)
        cr = both & ((n[a] * n[c]).sum(-1) < cosc) & (n[a][..., 2] > 0.12) & (n[c][..., 2] > 0.12)
        idc = both & (ids[a] != ids[c])
        hit = sil | dj | cr | idc
        e[a] |= hit
        e[c] |= hit & cb
    return e


def dilate(m, r):
    if r <= 0:
        return m
    im = Image.fromarray((m * 255).astype(np.uint8))
    return np.asarray(im.filter(ImageFilter.MaxFilter(2 * r + 1)), F32) / 255.0


def blur(a, r):
    im = Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8))
    return np.asarray(im.filter(ImageFilter.GaussianBlur(r)), F32) / 255.0


def down(rgba, out, out_h=None):
    a = np.clip(rgba, 0, 1).copy()
    a[..., :3] *= a[..., 3:4]
    im = Image.fromarray((a * 255 + 0.5).astype(np.uint8), 'RGBA').resize((out, out_h or out), Image.LANCZOS)
    b = np.asarray(im, F32) / 255.0
    b[..., :3] /= np.maximum(b[..., 3:4], 1e-6)
    return Image.fromarray((np.clip(b, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')


ASPECT = 2.2   # the part page's picture box (gt_dealer.cpp shop_part), width / height


def render_lines(model, view, out=1024, ss=2, line=1.0, margin=0.06):
    """White line art over a black silhouette, transparent outside: out x
    out / ASPECT, the model fitted to it."""
    S = out * ss
    SH = int(S / ASPECT)
    b = raster(model, view, S, margin, height=SH)
    e = edges(b).astype(F32)
    w = max(1, int(round(line * ss * S / 2048 * 1.2)))
    lines = dilate(e, w // 2) if w > 1 else e
    lines = np.maximum(lines, blur(lines, 0.6 * ss) * 0.9)
    cover = dilate(b.cover.astype(F32), w + 1)
    rgba = np.zeros((SH, S, 4), F32)
    g = 0.04 + 0.92 * lines
    rgba[..., 0] = g
    rgba[..., 1] = g
    rgba[..., 2] = g * 1.0 + 0.01
    rgba[..., 3] = np.maximum(cover * 0.94, lines)
    return down(rgba, out, int(out / ASPECT))


# ------------------------------------------------------------------ the parts

MODELS = {}


def part(name, view, tile=None):
    def deco(f):
        MODELS[name] = (f, view, tile)
        return f
    return deco


def holes_on_face(m, c, axis, pts, r, mat='hole', h=0.004, seg=20):
    """Little discs standing just proud of a face (drill holes, bolt heads):
    they draw as rings in line art and dark spots when shaded."""
    u, v, w = basis(axis)
    c = np.asarray(c, F32)
    for x, y in pts:
        m.cyl(c + u * x + v * y + w * h, w, r, h * 1.5, seg=seg, mat=mat)


def ring_pts(n, R, a0=0.0):
    return [(math.cos(a0 + 2 * math.pi * i / n) * R, math.sin(a0 + 2 * math.pi * i / n) * R) for i in range(n)]


def rotor(m, c, axis, R=1.0, th=0.11, slots=True, drill=True):
    """A ventilated disc with its hat, lug holes, drillings and slots."""
    u, v, w = basis(axis)
    c = np.asarray(c, F32)
    m.cyl(c, w, R, th, ri=R * 0.56, seg=128, bevel=0.012)
    # the hat: a cup standing out of the face
    m.lathe([(R * 0.56, -th / 2), (R * 0.56, th / 2), (R * 0.5, th / 2 + 0.02), (R * 0.47, th / 2 + 0.2),
             (R * 0.2, th / 2 + 0.2), (R * 0.2, th / 2 + 0.17)], c, w, 96)
    face = c + w * (th / 2 + 0.2)
    holes_on_face(m, face, w, ring_pts(5, R * 0.32, 0.3), R * 0.045)
    face2 = c + w * (th / 2)
    if drill:
        for k in range(3):
            holes_on_face(m, face2, w, ring_pts(12, R * (0.66 + 0.1 * k), 0.12 + 0.17 * k), R * 0.022, seg=12)
    if slots:
        for i in range(6):
            a = i * math.pi / 3 + 0.45
            arc = []
            for t in np.linspace(0, 1, 14):
                rr = R * (0.63 + 0.33 * t)
                aa = a + 0.5 * t
                arc.append(face2 + (math.cos(aa) * u + math.sin(aa) * v) * rr + w * 0.004)
            m.tube(arc, R * 0.008, seg=8, mat='hole')
    return face


def caliper(m, c, axis, R=1.0, a0=0.25, a1=1.25, th=0.11):
    """A four-pot caliper straddling the disc edge between angles a0..a1."""
    u, v, w = basis(axis)
    c = np.asarray(c, F32)
    def sector(r0, r1, b0, b1, n=14):
        pts = [(math.cos(b) * r1, math.sin(b) * r1) for b in np.linspace(b0, b1, n)]
        pts += [(math.cos(b) * r0, math.sin(b) * r0) for b in np.linspace(b1, b0, n)]
        return pts
    body = sector(R * 0.66, R * 1.12, a0, a1)
    for s in (1, -1):
        m.extrude(body, c + w * s * (th / 2 + 0.13), w, 0.24, mat='paint')
        m.extrude(sector(R * 0.72, R * 1.06, a0 + 0.06, a1 - 0.06), c + w * s * (th / 2 + 0.255), w, 0.012, mat='hole')
    m.extrude(sector(R * 0.98, R * 1.14, a0 + 0.04, a1 - 0.04), c, w, th + 0.1, mat='paint')
    # pots / bleed nipples on the outer face
    mid = (a0 + a1) / 2
    for b in (mid - 0.22, mid + 0.22):
        p = c + w * (th / 2 + 0.26) + (math.cos(b) * u + math.sin(b) * v) * R * 0.9
        m.cyl(p + w * 0.02, w, R * 0.09, 0.03, mat='paint')
    # mounting ears
    for b in (a0 - 0.05, a1 + 0.05):
        p = c + w * (th / 2 + 0.13) + (math.cos(b) * u + math.sin(b) * v) * R * 0.8
        m.cyl(p, w, R * 0.12, 0.24, ri=R * 0.05, mat='paint')


def place(view, x, y, z=0.0):
    """A model-space offset that moves a part x right, y up and z toward the
    viewer in the picture made with view (for laying parts out side by side)."""
    return tuple(float(v) for v in np.asarray(view, F32).T @ np.array([x, y, z], F32))


def chaikin(pts, n=3):
    """Round a polyline's corners (the ends stay)."""
    p = np.asarray(pts, F32)
    for _ in range(n):
        q = [p[0]]
        for i in range(len(p) - 1):
            q.append(p[i] * 0.75 + p[i + 1] * 0.25)
            q.append(p[i] * 0.25 + p[i + 1] * 0.75)
        q.append(p[-1])
        p = np.asarray(q, F32)
    return p


# ---- brakes ------------------------------------------------------------------------

V_BRAKE = cam(-48, 12)


@part('brake', V_BRAKE)
def m_brake(m):
    """Sports brake kit / balance controller: a disc up behind, a disc with its
    caliper in front, a loose caliper at the right."""
    with m.at(t=place(V_BRAKE, -1.55, 0.25, -1.0)):
        rotor(m, (0, 0, 0), (0, 0, 1), R=0.95)
    with m.at(t=place(V_BRAKE, 0.35, -0.1, 0.0)):
        rotor(m, (0, 0, 0), (0, 0, 1), R=0.85)
        caliper(m, (0, 0, 0), (0, 0, 1), R=0.85, a0=2.35, a1=3.45)
    with m.at(t=place(V_BRAKE, 2.05, -0.2, 0.6)):
        caliper(m, (0, 0, 0), (0, 0, 1), R=0.8, a0=-0.55, a1=0.55)


# ---- muffler -----------------------------------------------------------------------

V_MUFF = cam(-28, 24)


@part('muffler', V_MUFF)
def m_muffler(m):
    """A sports silencer (an oval can, its inlet pipe, a big tail) above a
    panel air filter."""
    with m.at(rot(0, 0, -14), (0.35, 0.55, 0)):
        with m.at(scale(1, 0.62, 1)):
            m.lathe([(0, -0.95), (0.4, -0.95), (0.5, -0.86), (0.5, 0.86), (0.4, 0.95), (0, 0.95)], (0, 0, 0), (1, 0, 0), 96)
            m.cyl((-0.56, 0, 0), (1, 0, 0), 0.5, 0.06, seg=96)   # seam bands
            m.cyl((0.56, 0, 0), (1, 0, 0), 0.5, 0.06, seg=96)
        path = chaikin([(-0.9, 0.12, 0), (-1.35, 0.12, 0), (-1.65, 0.45, -0.05), (-2.05, 0.6, -0.15), (-2.45, 0.62, -0.2)], 3)
        m.tube(path, 0.1, 32)
        m.cyl((-2.45, 0.62, -0.2), (1, 0, 0), 0.19, 0.05, ri=0.07)   # the flange
        m.tube(chaikin([(0.9, -0.05, 0), (1.2, -0.05, 0), (1.45, 0.1, 0.05)], 2), 0.1, 32)
        m.cyl((1.72, 0.18, 0.06), (1, 0.3, 0.1), 0.24, 0.62, ri=0.2, seg=72)   # the tail
    # the air filter: a frame, pleats, a mesh
    with m.at(rot(-8, 0, 0), place(V_MUFF, 2.75, -1.0, 1.0)):
        m.box((0, 0, 0), (1.9, 0.14, 0.8))
        m.box((0, 0.075, 0), (1.74, 0.02, 0.64), mat='alu')
        for i in range(16):
            x = -0.8 + i * 1.6 / 15
            m.box((x, 0.09, 0), (0.008, 0.012, 0.64), mat='hole')
        for j in range(6):
            z = -0.27 + j * 0.54 / 5
            m.box((0, 0.09, z), (1.74, 0.012, 0.008), mat='hole')


# ---- engine ------------------------------------------------------------------------

def dip(m, c, R=None):
    """A ROM chip: a 28-pin package with its window."""
    with m.at(R, c):
        m.box((0, 0, 0), (1.6, 0.16, 0.62), mat='paint')
        m.box((0, 0.085, 0), (0.46, 0.02, 0.38))
        m.cyl((0, 0.1, 0), (0, 1, 0), 0.14, 0.014, seg=48)
        m.cyl((-0.74, 0.082, 0), (0, 1, 0), 0.05, 0.01, seg=24, mat='hole')   # the notch
        for i in range(14):
            x = -0.72 + i * 1.44 / 13
            for sz in (1, -1):
                m.box((x, -0.02, sz * 0.35), (0.05, 0.03, 0.1))
                m.box((x, -0.13, sz * 0.4), (0.05, 0.22, 0.03))


V_ROM = cam(-18, 38)


@part('rom', V_ROM)
def m_rom(m):
    dip(m, place(V_ROM, -2.05, 0.25, 0.0), rot(8))
    dip(m, place(V_ROM, 0.0, -0.15, 0.5), rot(8))
    dip(m, place(V_ROM, 2.05, 0.2, 1.0), rot(8))


@part('ports', cam(-12, 62))
def m_ports(m):
    """A cylinder head's underside: the chambers, their valves and plugs, water
    and oil passages."""
    out = [(math.cos(a) * 2.3, math.sin(a) * 1.0) for a in np.linspace(0, 2 * math.pi, 64, endpoint=False)]
    m.extrude(out, (0, 0, 0), (0, 1, 0), 0.3, up=(0, 0, -1))
    top = 0.15
    for i, x in enumerate((-1.35, -0.45, 0.45, 1.35)):
        c = np.array([x, top, 0.05], F32)
        m.cyl(c + (0, 0.004, 0), (0, 1, 0), 0.42, 0.006, seg=72, mat='hole')
        m.cyl(c + (0, 0.008, 0), (0, 1, 0), 0.4, 0.006, seg=72)
        for vx, vz, r in ((-0.15, -0.14, 0.15), (0.15, -0.14, 0.15), (-0.15, 0.16, 0.13), (0.15, 0.16, 0.13)):
            m.lathe([(0, 0.0), (r, 0.0), (r * 0.86, 0.04), (r * 0.3, 0.06)], c + (vx, 0.01, vz), (0, 1, 0), 48)
        m.cyl(c + (0.0, 0.03, 0.0), (0, 1, 0), 0.07, 0.04, seg=32)
        m.cyl(c + (0.0, 0.05, 0.0), (0, 1, 0), 0.04, 0.03, seg=32, mat='hole')
    for x in np.linspace(-1.9, 1.9, 9):   # passages round the edge
        for z in (-0.68, 0.72):
            m.cyl((x, top + 0.003, z * (1 - 0.15 * (x / 2) ** 2)), (0, 1, 0), 0.06 + 0.03 * ((int(x * 5) % 2)), 0.006, seg=24,
                  mat='hole')


def piston(m, c, R=0.5, H=0.78):
    z0, z1 = -H / 2, H / 2
    prof = [(R * 0.86, z0), (R, z0), (R, z1 - 0.2)]
    for k in range(3):   # ring lands and grooves
        zz = z1 - 0.2 + k * 0.055
        prof += [(R * 0.95, zz), (R * 0.95, zz + 0.025), (R, zz + 0.025), (R, zz + 0.055)]
    prof += [(R, z1 - 0.02), (R * 0.97, z1), (0, z1)]
    m.lathe(prof, c, (0, 1, 0), 96)
    c = np.asarray(c, F32)
    # the gudgeon pin boss, both sides
    for s in (1, -1):
        m.cyl(c + (0, -0.06, s * (R + 0.002)), (0, 0, 1), 0.13, 0.006, seg=36, mat='hole')
        m.cyl(c + (0, -0.06, s * (R + 0.006)), (0, 0, 1), 0.08, 0.006, seg=36)


def conrod(m, c, R=None, L=1.35):
    with m.at(R, c):
        m.cyl((0, 0, 0), (0, 0, 1), 0.3, 0.17, ri=0.19, seg=72)
        m.box((0, -0.27, 0), (0.78, 0.1, 0.17))   # the cap
        for x in (-0.3, 0.3):
            m.cyl((x, -0.12, 0), (0, 1, 0), 0.055, 0.42, seg=24)
            m.cyl((x, -0.36, 0), (0, 1, 0), 0.08, 0.08, seg=6)
        m.extrude([(-0.16, 0.24), (0.16, 0.24), (0.075, L - 0.1), (-0.075, L - 0.1)], (0, 0, 0), (0, 0, 1), 0.13)
        m.extrude([(-0.09, 0.34), (0.09, 0.34), (0.04, L - 0.2), (-0.04, L - 0.2)], (0, 0, 0.068), (0, 0, 1), 0.004,
                  mat='hole')
        m.cyl((0, L, 0), (0, 0, 1), 0.14, 0.13, ri=0.08, seg=48)


V_BAL = cam(-20, 28)


@part('balance', V_BAL)
def m_balance(m):
    for i in range(4):
        piston(m, place(V_BAL, -2.55 + (i % 2) * 1.05 + (i // 2) * 0.3, 0.42 - (i // 2) * 0.78, i * 0.5))
    for i in range(4):
        conrod(m, place(V_BAL, -0.35 + i * 0.8, -0.3, 2 + i * 0.1), rot(0, -70, 52))


@part('bore', cam(-20, 26))
def m_bore(m):
    for (x, z) in ((-1.4, 0.4), (-0.5, -0.5), (0.4, 0.5), (1.25, -0.45), (2.0, 0.55)):
        piston(m, (x, 0, z), R=0.55, H=0.8)


def camshaft(m, c, L=3.2, R=None):
    with m.at(R, c):
        m.cyl((0, 0, 0), (1, 0, 0), 0.07, L, seg=32)
        m.cyl((-L / 2 - 0.08, 0, 0), (1, 0, 0), 0.13, 0.16, seg=48)   # the pulley end
        lobe = []
        for a in np.linspace(0, 2 * math.pi, 40, endpoint=False):
            r = 0.13 + 0.07 * max(0.0, math.cos(a)) ** 3
            lobe.append((math.cos(a) * r, math.sin(a) * r))
        for i in range(8):
            x = -L / 2 + 0.25 + i * (L - 0.4) / 8
            with m.at(rot(0, 0, 0), (x, 0, 0)):
                with m.at(np.array([[0, 0, 1], [0, 1, 0], [-1, 0, 0]], F32) @ rot(0, 0, i * 77)):
                    m.extrude(lobe, (0, 0, 0), (0, 0, 1), 0.1)
            if i % 2:
                m.cyl((x + 0.17, 0, 0), (1, 0, 0), 0.11, 0.09, seg=40)


def crankshaft(m, c, R=None):
    with m.at(R, c):
        web = [(-0.22, -0.12), (0.22, -0.12), (0.3, 0.34), (0.0, 0.46), (-0.3, 0.34)]
        for i in range(5):
            x = -1.2 + i * 0.6
            m.cyl((x, 0, 0), (1, 0, 0), 0.12, 0.16, seg=40)
            if i < 4:
                ang = (0, 180, 180, 0)[i]
                for dx in (0.12, 0.48):
                    with m.at(rot(0, 0, ang), (x + dx, 0, 0)):
                        with m.at(np.array([[0, 0, 1], [0, 1, 0], [-1, 0, 0]], F32)):
                            m.extrude(web, (0, 0, 0), (0, 0, 1), 0.08)
                py = 0.26 if ang == 0 else -0.26
                m.cyl((x + 0.3, py, 0), (1, 0, 0), 0.1, 0.32, seg=32)
        m.cyl((-1.5, 0, 0), (1, 0, 0), 0.08, 0.45, seg=32)
        m.cyl((1.42, 0, 0), (1, 0, 0), 0.2, 0.06, seg=48)


def headers(m, c, R=None, n=4):
    with m.at(R, c):
        m.box((0, 0.05, 0), (1.9, 0.5, 0.06))   # the head flange
        for i in range(n):
            x = -0.7 + i * 1.4 / (n - 1)
            path = chaikin([(x, 0.05, 0.03), (x, 0.05, 0.4), (x * 0.8, -0.3, 0.75), (x * 0.3, -0.9, 0.85),
                            (0.05 * (i - 1.5), -1.4, 0.75)], 3)
            m.tube(path, 0.1, 28, caps=False)
        m.lathe([(0.0, -1.55), (0.22, -1.55), (0.28, -1.35), (0.0, -1.35)], (0, 0, 0.75), (0, 1, 0), 48)
        m.tube([(0, -1.5, 0.75), (0, -2.1, 0.75)], 0.12, 32)
        m.cyl((0, -2.1, 0.75), (0, 1, 0), 0.22, 0.04, ri=0.1, seg=48)


@part('natune', cam(-18, 26))
def m_natune(m):
    camshaft(m, (-1.2, 1.55, -0.6), R=rot(-18))
    camshaft(m, (-1.0, 1.25, -0.1), R=rot(-18))
    with m.at(scale(1.45, 1.45, 1.45), (-1.25, -1.0, 0.7)):
        crankshaft(m, (0, 0, 0), R=rot(-30))
    headers(m, (1.35, 0.6, 0.0), R=rot(-30, 0, 0))


# ---- transmission ------------------------------------------------------------------

@part('gearbox', cam(-24, 22))
def m_gearbox(m):
    """Close-ratio gear sets on the main shaft and the countershaft."""
    m.cyl((0, 0.35, 0), (1, 0, 0), 0.09, 4.2, seg=32)
    m.cyl((0, -0.38, 0), (1, 0, 0), 0.09, 3.7, seg=32)
    xs = [-1.6, -1.05, -0.55, -0.05, 0.5, 1.05, 1.55]
    top = [0.32, 0.38, 0.45, 0.5, 0.56, 0.42, 0.36]
    for i, x in enumerate(xs):
        rt, rb = top[i], 0.82 - top[i]
        m.gear((x, 0.35, 0), (1, 0, 0), rt, 0.2, int(rt * 60), depth=0.035)
        m.gear((x, -0.38, 0), (1, 0, 0), rb, 0.2, int(rb * 60), depth=0.035)
        if i % 2:   # synchro hubs and their sleeves
            m.cyl((x + 0.27, 0.35, 0), (1, 0, 0), 0.22, 0.14, seg=48)
            m.gear((x + 0.27, 0.35, 0), (1, 0, 0), 0.25, 0.06, 40, depth=0.02)
    m.cyl((2.3, 0.35, 0), (1, 0, 0), 0.07, 0.5, seg=32)   # input spline
    for k in range(8):
        m.cyl((2.12 + k * 0.05, 0.35, 0), (1, 0, 0), 0.075, 0.012, seg=32, mat='hole')
    m.cyl((-2.2, 0.35, 0), (1, 0, 0), 0.16, 0.12, seg=48)
    m.cyl((-2.0, -0.38, 0), (1, 0, 0), 0.15, 0.1, seg=48)


@part('clutch', cam(-28, 14))
def m_clutch(m):
    """The pressure plate cover and the clutch disc in front of it."""
    with m.at(t=(-0.75, 0.25, -0.8)):
        m.lathe([(1.05, -0.05), (1.12, -0.05), (1.12, 0.03), (0.98, 0.03), (0.96, 0.28), (0.85, 0.34), (0.5, 0.36)],
                (0, 0, 0), (0, 0, 1), 128)
        for i in range(18):   # diaphragm fingers
            a = i * 2 * math.pi / 18
            u = np.array([math.cos(a), math.sin(a), 0], F32)
            v = np.array([-math.sin(a), math.cos(a), 0], F32)
            p0, p1 = 0.5, 0.2
            pts = [tuple(u[:2] * p0 + v[:2] * 0.075), tuple(u[:2] * p1 + v[:2] * 0.035),
                   tuple(u[:2] * p1 - v[:2] * 0.035), tuple(u[:2] * p0 - v[:2] * 0.075)]
            m.extrude(pts, (0, 0, 0.38 - 0.0), (0, 0, 1), 0.025, up=(0, 1, 0))
        for i in range(6):
            a = i * math.pi / 3 + 0.3
            m.cyl((math.cos(a) * 1.08, math.sin(a) * 1.08, 0.04), (0, 0, 1), 0.04, 0.02, seg=20, mat='hole')
            m.box((math.cos(a + 0.4) * 0.92, math.sin(a + 0.4) * 0.92, 0.18), (0.16, 0.08, 0.3), rot(0, 0, math.degrees(a + 0.4) + 90))
    with m.at(t=(0.85, -0.25, 0.6)):
        m.cyl((0, 0, 0), (0, 0, 1), 0.95, 0.06, ri=0.62, seg=128, mat='alu')
        for k in (0, 1):
            holes_on_face(m, (0, 0, 0.03), (0, 0, 1), ring_pts(16, 0.7 + k * 0.16, k * 0.2), 0.028, seg=14)
        m.cyl((0, 0, 0), (0, 0, 1), 0.63, 0.04, ri=0.25, seg=96)
        for i in range(6):   # damper springs in their windows
            a = i * math.pi / 3
            c = (math.cos(a) * 0.42, math.sin(a) * 0.42, 0.04)
            m.box(c, (0.12, 0.26, 0.02), rot(0, 0, math.degrees(a)), mat='hole')
            m.cyl(c, (-math.sin(a), math.cos(a), 0), 0.05, 0.22, seg=20)
        m.cyl((0, 0, 0.02), (0, 0, 1), 0.25, 0.14, ri=0.1, seg=64)
        m.gear((0, 0, 0.02), (0, 0, 1), 0.11, 0.142, 20, depth=0.02)


@part('flywheel', cam(-22, 10))
def m_flywheel(m):
    m.gear((0, 0, -0.06), (0, 0, 1), 1.0, 0.08, 110, depth=0.03)
    m.lathe([(0.12, -0.1), (0.94, -0.1), (0.94, 0.02), (0.9, 0.06), (0.58, 0.06), (0.55, 0.02), (0.36, 0.02),
             (0.36, 0.1), (0.12, 0.1)], (0, 0, 0), (0, 0, 1), 128)
    holes_on_face(m, (0, 0, 0.1), (0, 0, 1), ring_pts(6, 0.24, 0.26), 0.035)
    holes_on_face(m, (0, 0, 0.06), (0, 0, 1), ring_pts(6, 0.74, 0.0), 0.045)
    holes_on_face(m, (0, 0, 0.06), (0, 0, 1), ring_pts(3, 0.86, 0.5), 0.025)
    holes_on_face(m, (0, 0, 0.02), (0, 0, 1), ring_pts(8, 0.46, 0.2), 0.05)
    for p in ring_pts(2, 0.86, 1.3):
        m.cyl((p[0], p[1], 0.1), (0, 0, 1), 0.025, 0.08, seg=16)
    m.cyl((0, 0, 0.1), (0, 0, 1), 0.12, 0.03, ri=0.06, seg=48, mat='hole')


@part('shaft', cam(-10, 14))
def m_shaft(m):
    a = np.array([-2.1, -1.05, 0], F32)
    b = np.array([2.1, 1.05, 0], F32)
    d = norm(b - a)
    m.tube([a + d * 0.3, b - d * 0.3], 0.13, 40)
    for e, s in ((a, 1), (b, -1)):
        c = e + d * s * 0.22
        m.cyl(c, d, 0.115, 0.12, seg=40)
        m.cyl(c + d * s * 0.08, d, 0.13, 0.04, seg=40)
        m.cyl(e + d * s * 0.05, d, 0.09, 0.14, seg=32)
        u, v, _ = basis(d)
        m.cyl(e + d * s * 0.04, u, 0.04, 0.26, seg=16)
        m.cyl(e - d * s * 0.04, d, 0.06, 0.08, seg=24)


# ---- turbo -------------------------------------------------------------------------

@part('intercooler', cam(-22, 16))
def m_intercooler(m):
    m.box((0, 0, 0), (2.6, 0.9, 0.26), mat='alu')
    m.box((0, 0.48, 0), (2.62, 0.06, 0.28))
    m.box((0, -0.48, 0), (2.62, 0.06, 0.28))
    for i in range(24):
        y = -0.42 + i * 0.84 / 23
        m.box((0, y, 0.134), (2.58, 0.006, 0.006), mat='hole')
    for s in (1, -1):
        tank = [(0, -0.5), (0, 0.5), (0.42, 0.22), (0.42, -0.22)]
        tank = [(s * (1.3 + x), y) for x, y in tank]
        if s < 0:
            tank = tank[::-1]
        m.extrude(tank, (0, 0, 0), (0, 0, 1), 0.3)
        m.tube(chaikin([(s * 1.68, 0.0, 0), (s * 1.95, 0.05, 0), (s * 2.1, 0.3, -0.2)], 2), 0.13, 32)
        m.cyl((s * 2.12, 0.34, -0.22), (0, 1, -0.6), 0.155, 0.05, seg=40)


V_TURBO = cam(-28, 18)


@part('turbo', V_TURBO)
def m_turbo(m):
    """A turbine kit: the turbo with its compressor wheel showing, an external
    wastegate beside it."""
    with m.at(t=place(V_TURBO, -1.0, 0.1, 0)):
        path, rr = [], []
        for t in np.linspace(0, 1, 90):
            a = math.radians(90) + t * 2 * math.pi * 0.95
            R = 0.62 + 0.18 * t
            path.append((math.cos(a) * R, math.sin(a) * R, -0.05))
            rr.append(0.12 + 0.2 * t)
        m.tube(path, rr, 40, caps=False)
        # the outlet, straight on from the scroll's end
        e = np.array(path[-1], F32)
        tg = norm(np.array(path[-1], F32) - np.array(path[-2], F32))
        m.tube([e, e + tg * 0.7], 0.32, 40)
        m.cyl(e + tg * 0.72, tg, 0.4, 0.06, ri=0.26, seg=48)
        m.cyl((0, 0, -0.05), (0, 0, 1), 0.66, 0.44, seg=96, mat='alu')
        m.cyl((0, 0, 0.2), (0, 0, 1), 0.46, 0.08, ri=0.34, seg=96)   # the inlet bell
        m.lathe([(0.3, 0.16), (0.08, 0.27), (0.05, 0.33), (0.0, 0.33)], (0, 0, 0), (0, 0, 1), 64)
        for i in range(10):   # compressor blades
            a = i * 2 * math.pi / 10
            pts = []
            for t in np.linspace(0, 1, 6):
                aa = a + 0.55 * t
                rrr = 0.07 + 0.25 * t
                pts.append((math.cos(aa) * rrr, math.sin(aa) * rrr))
            blade = pts + [(x * 0.97 + 0.012 * math.cos(a + 1.6), y * 0.97 + 0.012 * math.sin(a + 1.6)) for x, y in pts[::-1]]
            m.extrude(blade, (0, 0, 0.22), (0, 0, 1), 0.06, up=(0, 1, 0))
        m.cyl((0, 0, -0.42), (0, 0, 1), 0.36, 0.3, seg=64)   # the centre housing
        m.cyl((0, 0, -0.62), (0, 0, 1), 0.5, 0.12, seg=64, mat='alu')
        for p in ring_pts(6, 0.58, 0.2):
            m.cyl((p[0], p[1], 0.18), (0, 0, 1), 0.035, 0.04, seg=16)
    with m.at(t=place(V_TURBO, 1.25, -0.05, 0.5)):
        prof = [(0.0, -0.55), (0.3, -0.55), (0.3, -0.4)]
        for k in range(8):
            z = -0.4 + k * 0.085
            prof += [(0.46, z + 0.01), (0.46, z + 0.04), (0.34, z + 0.05), (0.34, z + 0.085)]
        prof += [(0.3, 0.32), (0.2, 0.42), (0.0, 0.44)]
        m.lathe(prof, (0, 0, 0), (0, 1, 0), 72)
        m.cyl((0, 0.58, 0), (0, 1, 0), 0.03, 0.3, seg=16)
        m.cyl((0, 0.75, 0), (0, 1, 0), 0.05, 0.05, seg=6)
        m.tube(chaikin([(0, -0.55, 0), (0, -0.85, 0), (0.05, -1.0, 0.2), (0.1, -1.05, 0.5)], 2), 0.2, 40)
        m.cyl((0.1, -1.05, 0.58), (0, 0, 1), 0.28, 0.05, ri=0.16, seg=48)
        m.cyl((0, -0.6, 0), (0, 1, 0), 0.34, 0.06, seg=48)


# ---- suspension --------------------------------------------------------------------

def coilover(m, R, c):
    with m.at(R, c):
        m.cyl((0, -0.6, 0), (0, 1, 0), 0.15, 1.3, seg=48)    # the damper body
        for k in range(14):
            m.cyl((0, -0.2 + k * 0.04, 0), (0, 1, 0), 0.153, 0.01, seg=48, mat='hole')   # thread
        m.cyl((0, -0.1, 0), (0, 1, 0), 0.3, 0.07, seg=64)    # lock ring and spring seat
        m.cyl((0, -0.02, 0), (0, 1, 0), 0.34, 0.05, seg=64)
        m.cyl((0, 0.55, 0), (0, 1, 0), 0.05, 1.1, seg=24)    # the rod
        m.helix((0, 0.5, 0), (0, 1, 0), 0.28, 0.05, 6.5, 1.0, seg=20)
        m.cyl((0, 1.03, 0), (0, 1, 0), 0.34, 0.05, seg=64)
        m.cyl((0, 1.12, 0), (0, 1, 0), 0.26, 0.13, seg=64, mat='alu')   # the top mount
        m.cyl((0, 1.18, 0), (0, 1, 0), 0.4, 0.03, seg=6)
        m.cyl((0, 1.32, 0), (0, 1, 0), 0.04, 0.28, seg=16)
        m.cyl((0, 1.38, 0), (0, 1, 0), 0.08, 0.06, seg=6)
        # the lower clevis: two plates with their bolt holes
        for z in (0.13, -0.13):
            m.box((0, -1.4, z), (0.32, 0.4, 0.04))
            m.cyl((0, -1.45, z + 0.022 * (1 if z > 0 else -1)), (0, 0, 1), 0.06, 0.006, seg=24, mat='hole')
        m.box((0, -1.22, 0), (0.32, 0.06, 0.3))


V_SUSP = cam(-14, 12)


@part('suspension', V_SUSP)
def m_suspension(m):
    coilover(m, rot(0, 0, -38), place(V_SUSP, -1.25, 0.0, 0.5))
    coilover(m, rot(0, 0, -38), place(V_SUSP, 1.15, 0.1, -0.5))


@part('stabilizer', cam(0, 20))
def m_stabilizer(m):
    path = chaikin([(-1.85, -0.35, 0.55), (-1.8, 0.0, 0.25), (-1.75, 0.05, 0.0), (-1.05, 0.05, 0.0), (-0.85, -0.45, 0.0),
                    (0.85, -0.45, 0.0), (1.05, 0.05, 0.0), (1.75, 0.05, 0.0), (1.8, 0.0, 0.25), (1.85, -0.35, 0.55)], 4)
    m.tube(path, 0.045, 24)
    for s in (1, -1):
        m.cyl((s * 1.85, -0.38, 0.57), (1, 0, 0), 0.1, 0.06, ri=0.045, seg=32)
        m.cyl((s * 1.35, 0.05, 0), (1, 0, 0), 0.1, 0.18, seg=40, mat='dark')
        m.box((s * 1.35, 0.12, 0), (0.24, 0.02, 0.36))


# ---- tyres -------------------------------------------------------------------------

def tyre(m, tread=True):
    W = 0.36
    prof = [(0.66, -W * 0.92), (0.8, -W * 1.0), (0.92, -W * 0.96), (0.98, -W * 0.82), (1.0, -W * 0.5), (1.0, W * 0.5),
            (0.98, W * 0.82), (0.92, W * 0.96), (0.8, W * 1.0), (0.66, W * 0.92)]
    m.lathe(prof, (0, 0, 0), (1, 0, 0), 160, mat='dark', smooth=True)
    m.cyl((0, 0, 0), (1, 0, 0), 0.665, W * 1.8, seg=128, mat='dark')
    if not tread:
        for x in (-W * 0.66, W * 0.66):   # slick shoulders
            m.cyl((x, 0, 0), (1, 0, 0), 1.0, 0.006, ri=0.97, seg=160, mat='hole')
        return
    u, v, w = basis((1, 0, 0))
    n = 30
    def on_tread(x, aa):
        q = abs(x) / W
        r = 1.004 if q < 0.5 else 1.004 - 0.02 * ((q - 0.5) / 0.4) ** 2 - 0.06 * max(0.0, q - 0.8) / 0.2
        return w * x + (math.cos(aa) * u + math.sin(aa) * v) * r
    for i in range(n):   # a semi-racing pattern: a net of diagonal grooves
        a = 2 * math.pi * i / n
        da = 2 * math.pi / n
        for s in (1, -1):
            pts = [on_tread(x, a + s * 1.3 * da * (x / W)) for x in np.linspace(-W * 0.9, W * 0.9, 14)]
            m.tube(pts, 0.007, 6, mat='hole')
    for x in (-0.05, 0.05):
        m.cyl((x, 0, 0), (1, 0, 0), 1.004, 0.006, ri=0.99, seg=160, mat='hole')


@part('tyre', cam(-38, 8))
def m_tyre(m):
    tyre(m, True)


@part('slick', cam(-38, 8))
def m_slick(m):
    tyre(m, False)


# ------------------------------------------------------------------ flat pictures

from PIL import ImageDraw, ImageFont  # noqa: E402

GREY = (200, 202, 207, 255)
DARK = (18, 20, 26, 255)


class Flat:
    """A 1000-unit square drawn 4x over and resampled: the shop hub's flat grey
    pictograms with dark detail lines, as the game's own are."""
    SS = 4

    def __init__(self, out=512):
        self.out = out
        self.N = out * self.SS
        self.k = self.N / 1000.0
        self.im = Image.new('RGBA', (self.N, self.N), (0, 0, 0, 0))
        self.d = ImageDraw.Draw(self.im)

    def P(self, pts):
        return [(x * self.k, y * self.k) for x, y in pts]

    def poly(self, pts, fill=GREY, outline=DARK, w=14):
        pts = list(pts)
        if outline and w:
            self.stroke(pts + [pts[0]], w * 2, outline)
        self.d.polygon(self.P(pts), fill=fill)

    def circle(self, cx, cy, r, fill=GREY, outline=DARK, w=14):
        k = self.k
        if outline and w:
            self.d.ellipse([(cx - r - w) * k, (cy - r - w) * k, (cx + r + w) * k, (cy + r + w) * k], fill=outline)
        if fill:
            self.d.ellipse([(cx - r) * k, (cy - r) * k, (cx + r) * k, (cy + r) * k], fill=fill)

    def ring(self, cx, cy, r, w=14, col=DARK):
        k = self.k
        self.d.ellipse([(cx - r) * k, (cy - r) * k, (cx + r) * k, (cy + r) * k], outline=col, width=max(1, int(w * k)))

    def stroke(self, pts, w, col=DARK):
        pts = self.P(pts)
        self.d.line(pts, fill=col, width=max(1, int(w * self.k)), joint='curve')
        r = w * self.k / 2
        for x, y in (pts[0], pts[-1]):
            self.d.ellipse([x - r, y - r, x + r, y + r], fill=col)

    def pipe(self, pts, w, edge=12):
        """A grey tube with a dark outline."""
        self.stroke(pts, w + 2 * edge, DARK)
        self.stroke(pts, w, GREY)

    def text_arc(self, s, cx, cy, r, a0, a1, size):
        f = ImageFont.truetype('C:/Windows/Fonts/arialbd.ttf', int(size * self.k))
        n = len(s)
        for i, ch in enumerate(s):
            a = a0 + (a1 - a0) * (i + 0.5) / n
            x, y = cx + math.cos(a) * r, cy + math.sin(a) * r
            g = Image.new('RGBA', (int(size * self.k * 1.6),) * 2, (0, 0, 0, 0))
            ImageDraw.Draw(g).text((g.size[0] / 2, g.size[1] / 2), ch, font=f, fill=DARK, anchor='mm')
            # letters stand on the arc: tops outward going clockwise, inward going anticlockwise
            ang = -math.degrees(a) - 90 if a1 > a0 else -math.degrees(a) + 90
            g = g.rotate(ang, Image.BICUBIC)
            self.im.alpha_composite(g, (int(x * self.k - g.size[0] / 2), int(y * self.k - g.size[1] / 2)))

    def image(self):
        return self.im.resize((self.out, self.out), Image.LANCZOS)


def bez(p0, p1, p2, p3, n=40):
    t = np.linspace(0, 1, n)[:, None]
    p0, p1, p2, p3 = (np.array(p, F32) for p in (p0, p1, p2, p3))
    q = (1 - t) ** 3 * p0 + 3 * (1 - t) ** 2 * t * p1 + 3 * (1 - t) * t ** 2 * p2 + t ** 3 * p3
    return [tuple(float(v) for v in x) for x in q]


TILES = {}


def tile(name):
    def deco(f):
        TILES[name] = f
        return f
    return deco


@tile('muffler')
def t_muffler(c):
    # four primaries from their flanges at the top, down and round into the collector
    for i in (3, 2, 1, 0):
        x0 = 205 + i * 92
        c.pipe(bez((x0, 120), (x0 - 150, 470), (230 + i * 25, 860 - i * 30), (640, 720 - i * 22)), 58)
    for i in range(4):
        x0 = 205 + i * 92
        c.poly([(x0 - 48, 80), (x0 + 48, 80), (x0 + 44, 118), (x0 - 44, 118)], w=10)
    c.poly([(600, 600), (700, 640), (700, 740), (600, 800)], w=12)
    c.pipe([(700, 690), (800, 600)], 56)
    c.poly([(780, 545), (835, 600), (790, 650), (735, 595)], w=10)   # the flange
    c.pipe([(805, 560), (880, 490)], 40)
    c.circle(880, 490, 30)
    c.poly([(860, 440), (905, 410), (925, 440), (880, 470)], w=8)   # the O2 sensor


@tile('brake')
def t_brake(c):
    cx, cy = 420, 520
    c.circle(cx, cy, 340, w=16)
    for i in range(10):   # the slots
        a = i * 2 * math.pi / 10 + 0.2
        pts = [(cx + math.cos(a + 0.45 * t) * (205 + 120 * t), cy + math.sin(a + 0.45 * t) * (205 + 120 * t))
               for t in np.linspace(0, 1, 12)]
        c.stroke(pts, 12)
    c.circle(cx, cy, 170, w=16)
    c.ring(cx, cy, 120, 10)
    for i in range(5):
        a = -math.pi / 2 + i * 2 * math.pi / 5
        c.circle(cx + math.cos(a) * 95, cy + math.sin(a) * 95, 20, fill=DARK, w=0)
    c.circle(cx, cy, 52, fill=DARK, w=0)
    # the caliper over the right edge, its pads showing as an E
    band = [(cx + math.cos(a) * 425, cy + math.sin(a) * 425) for a in np.linspace(-1.05, 1.05, 30)]
    band += [(cx + math.cos(a) * 265, cy + math.sin(a) * 265) for a in np.linspace(1.05, -1.05, 30)]
    c.poly(band, w=16)
    for a in (-0.62, 0.0, 0.62):
        pts = [(cx + math.cos(b) * r, cy + math.sin(b) * r) for b, r in
               ((a - 0.2, 300), (a + 0.2, 300), (a + 0.2, 365), (a - 0.2, 365))]
        c.poly(pts, fill=DARK, outline=None, w=0)


@tile('engine')
def t_engine(c):
    # a V engine from the front: two banks, the heads, the inlet, the crank
    for s in (-1, 1):
        x = 500 + s * 205
        a = math.radians(32) * s

        def R(px, py, x=x, a=a):
            dx, dy = px - x, py - 400
            return (x + dx * math.cos(a) - dy * math.sin(a), 400 + dx * math.sin(a) + dy * math.cos(a))
        c.poly([R(x - 140, 230), R(x + 140, 230), R(x + 125, 620), R(x - 125, 620)], w=16)
        c.poly([R(x - 175, 150), R(x + 175, 150), R(x + 175, 250), R(x - 175, 250)], w=14)   # head
        for hx in (-110, 110):
            px, py = R(x + hx, 200)
            c.circle(px, py, 26, fill=DARK, w=0)
        c.poly([R(x - 62, 340), R(x + 62, 340), R(x + 62, 520), R(x - 62, 520)], fill=DARK, outline=None, w=0)
    c.poly([(420, 90), (580, 90), (560, 380), (440, 380)], w=14)   # the inlet
    c.poly([(380, 60), (620, 60), (620, 110), (380, 110)], w=12)
    c.poly([(250, 620), (750, 620), (800, 760), (700, 900), (300, 900), (200, 760)], w=16)   # the crankcase
    c.circle(500, 720, 70, fill=DARK, w=0)
    for x, y in ((300, 860), (700, 860), (500, 900)):
        c.stroke([(500, 720), (x, y)], 10)
        c.circle(x, y, 20, fill=DARK, w=0)
    for x in (250, 750):
        c.circle(x, 700, 26, fill=DARK, w=0)


@tile('transmission')
def t_transmission(c):
    c.poly([(60, 430), (140, 430), (140, 570), (60, 570)], w=12)   # input shaft
    c.poly([(860, 280), (950, 280), (950, 380), (860, 380)], w=12)
    c.poly([(860, 620), (950, 620), (950, 720), (860, 720)], w=12)
    c.poly([(130, 300), (270, 300), (270, 150), (870, 150), (870, 850), (270, 850), (270, 700), (130, 700)], w=16)
    c.stroke([(270, 500), (870, 500)], 12)
    # helical gear teeth in groups
    groups = [(300, 380), (410, 500), (530, 600), (630, 720), (750, 840)]
    for gi, (x0, x1) in enumerate(groups):
        for (y0, y1) in ((190 + 30 * (gi % 2), 470), (530, 810 - 30 * (gi % 2))):
            for x in np.arange(x0, x1, 22):
                c.stroke([(x, y0), (x + 14, y1)], 8)
    c.poly([(160, 320), (250, 320), (250, 680), (160, 680)], fill=DARK, outline=None, w=0)
    for y in (360, 450, 550, 640):
        c.stroke([(170, y), (240, y)], 18, GREY)


@tile('turbo')
def t_turbo(c):
    cx, cy = 430, 570
    # the outlet up to its flange
    c.poly([(560, 230), (760, 130), (860, 320), (700, 420)], w=16)
    c.poly([(690, 70), (910, 100), (880, 320), (660, 290)], w=14)
    c.poly([(725, 120), (870, 140), (850, 280), (705, 260)], fill=DARK, outline=None, w=0)
    for x, y in ((700, 90), (890, 115), (870, 300), (680, 275)):
        c.circle(x, y, 16, fill=DARK, w=0)
    c.circle(cx, cy, 360, w=16)
    pts = [(cx + math.cos(a) * (205 + 120 * t), cy + math.sin(a) * (205 + 120 * t))
           for t, a in zip(np.linspace(0, 1, 80), np.linspace(-0.6, -0.6 + 2 * math.pi * 0.95, 80))]
    c.stroke(pts, 12)
    c.circle(cx, cy, 210, w=16)
    c.ring(cx, cy, 150, 14)
    for i in range(9):   # the compressor wheel
        a = i * 2 * math.pi / 9
        c.stroke([(cx + math.cos(a) * 30, cy + math.sin(a) * 30),
                  (cx + math.cos(a + 0.6) * 140, cy + math.sin(a + 0.6) * 140)], 12)
    c.circle(cx, cy, 32, fill=DARK, w=0)
    for i in range(7):
        a = 1.6 + i * 0.55
        c.circle(cx + math.cos(a) * 300, cy + math.sin(a) * 300, 18, fill=DARK, w=0)


@tile('suspension')
def t_suspension(c):
    # the wishbones and the upright behind the coilover
    c.pipe([(300, 300), (820, 230)], 50)
    c.circle(820, 230, 55)
    c.circle(820, 230, 22, fill=DARK, w=0)
    c.pipe([(300, 820), (800, 880)], 50)
    c.circle(800, 880, 55)
    c.circle(800, 880, 22, fill=DARK, w=0)
    up = bez((640, 250), (840, 380), (760, 700), (600, 860), 30)
    up = up + [(p[0] - 110 + 60 * (i / 29), p[1]) for i, p in enumerate(up)][::-1]
    c.poly(up, w=16)
    c.circle(650, 560, 40, fill=DARK, w=0)
    # the coilover
    c.pipe([(300, 180), (300, 920)], 40)
    c.circle(300, 170, 48)
    c.circle(300, 170, 20, fill=DARK, w=0)
    c.circle(300, 930, 48)
    c.circle(300, 930, 20, fill=DARK, w=0)
    for i in range(8):
        y = 320 + i * 62
        c.pipe([(170, y), (430, y + 18)], 34, 11)
    c.poly([(150, 285), (450, 285), (450, 315), (150, 315)], w=10)
    c.poly([(150, 820), (450, 820), (450, 850), (150, 850)], w=10)


@tile('tire')
def t_tire(c):
    cx, cy = 500, 500
    c.circle(cx, cy, 455, w=16)
    c.ring(cx, cy, 335, 14)
    c.text_arc('GRAN TURISMO', cx, cy, 395, math.radians(145), math.radians(215), 62)
    c.text_arc('225/40R17', cx, cy, 395, math.radians(-110), math.radians(-35), 62)
    c.circle(cx, cy, 320, fill=GREY, w=0)
    for i in range(5):   # windows between the five spokes
        a = -math.pi / 2 + (i + 0.5) * 2 * math.pi / 5
        da = 2 * math.pi / 5 * 0.5
        pts = [(cx + math.cos(a) * 90, cy + math.sin(a) * 90)]
        pts += [(cx + math.cos(b) * 290, cy + math.sin(b) * 290) for b in np.linspace(a - da * 0.62, a + da * 0.62, 12)]
        c.poly(pts, fill=DARK, outline=None, w=0)
    c.circle(cx, cy, 95, w=14)
    for i in range(5):
        a = -math.pi / 2 + i * 2 * math.pi / 5
        c.circle(cx + math.cos(a) * 55, cy + math.sin(a) * 55, 13, fill=DARK, w=0)
    c.circle(cx, cy, 24, fill=DARK, w=0)


@tile('others')
def t_others(c):
    # two lightened brackets and their bars (the weight-saving parts)
    for (cx, cy, s) in ((330, 330, 1), (660, 690, -1)):
        tab = [(cx + s * 100, cy - 175), (cx + s * 300, cy - 175), (cx + s * 300, cy - 70), (cx + s * 120, cy + 60)]
        c.poly(tab if s > 0 else tab[::-1], w=16)
        c.circle(cx, cy, 200, w=16)
        c.circle(cx, cy, 128, fill=DARK, w=0)
    c.poly([(600, 225), (930, 225), (930, 300), (600, 300)], w=14)
    c.poly([(70, 720), (400, 720), (400, 795), (70, 795)], w=14)


# ---- weight reduction: an exploded body shell --------------------------------------
# A saloon's body-in-white, the near doors pulled off sideways, the bonnet and boot
# lid lifted clear, a roll cage showing through the empty glass openings. Car
# space: x forward (nose +x), y up, z to the car's left (toward the viewer).

def grid(m, G, mat='steel', pid=None):
    """A sheet through a rows x cols x 3 grid of points."""
    G = np.asarray(G, F32)
    r, c = G.shape[:2]
    N = norm(np.cross(np.gradient(G, axis=1), np.gradient(G, axis=0))).reshape(-1, 3)
    T = []
    for i in range(r - 1):
        for j in range(c - 1):
            a, b = i * c + j, i * c + j + 1
            T += [(a, b + c, b), (a, a + c, b + c)]
    return m.add(G.reshape(-1, 3), N, T, mat, pid)


def ruled(m, A, B, rows=4, mat='steel', pid=None):
    A, B = np.asarray(A, F32), np.asarray(B, F32)
    s = np.linspace(0, 1, rows, dtype=F32)[:, None, None]
    return grid(m, A[None] + (B - A)[None] * s, mat, pid)


def resample(pts, n, closed=False):
    """n points evenly along a 2D/3D polyline (closed: the loop, first point repeated last)."""
    p = np.asarray(pts, F32)
    if closed:
        p = np.vstack([p, p[:1]])
    d = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))])
    t = np.linspace(0, d[-1], n)
    return np.stack([np.interp(t, d, p[:, k]) for k in range(p.shape[1])], 1).astype(F32)


def offset_loop(pts, d):
    """A closed 2D loop (last point == first) moved d inward, mitred, the
    miter capped so sharp corners stay tidy."""
    p = np.asarray(pts, F32)[:-1]
    area = 0.5 * np.sum(p[:, 0] * np.roll(p[:, 1], -1) - np.roll(p[:, 0], -1) * p[:, 1])
    sg = 1.0 if area > 0 else -1.0   # counter-clockwise: inward is the left of travel
    e0 = norm(p - np.roll(p, 1, 0))
    e1 = norm(np.roll(p, -1, 0) - p)
    n0 = np.stack([-e0[:, 1], e0[:, 0]], 1) * sg
    n1 = np.stack([-e1[:, 1], e1[:, 0]], 1) * sg
    bis = norm(n0 + n1)
    k = 1.0 / np.maximum((bis * n1).sum(1), 0.5)
    q = p + bis * (d * k)[:, None]
    return np.vstack([q, q[:1]])


def _W(x):
    """Plan half width: the body's widest line, drawn in at nose and tail."""
    x = np.asarray(x, F32)
    return (0.86 - 0.11 * np.clip((x - 1.65) / 0.55, 0, 1) ** 2
            - 0.07 * np.clip((-1.75 - x) / 0.48, 0, 1) ** 2)


def _belt(x):
    return 0.94 + 0.05 * np.clip((0.8 - np.asarray(x, F32)) / 2.5, 0, 1)


def _zs(x, y):
    """The body side's half width at (x, y): a slight barrel below the belt,
    the glasshouse leaning in above it."""
    x, y = np.asarray(x, F32), np.asarray(y, F32)
    b = _belt(x)
    lo = _W(x) - 0.04 * ((np.minimum(y, b) - 0.66) / 0.3) ** 2
    return lo - 0.42 * np.maximum(y - b, 0)


def _hood(x):
    """The bonnet / wing top line ahead of the screen."""
    return 0.955 - 0.13 * np.clip((np.asarray(x, F32) - 0.9) / 1.25, 0, 1) ** 1.5


def _roof(x):
    return 1.39 + 0.025 * np.sin(np.pi * np.clip((np.asarray(x, F32) + 1.18) / 1.2, 0, 1))


def side(pts, s=1, inset=0.0):
    """Side-view (x, y) points onto the body side (s = 1 left, -1 right)."""
    p = np.asarray(pts, F32)
    return np.stack([p[:, 0], p[:, 1], s * (_zs(p[:, 0], p[:, 1]) - inset)], 1)


def across(xy, n=24, crown=0.0, inset=0.0, xbulge=0.0):
    """A rows-of-one cross strip: the body side's width at each (x, y), t
    from left to right, crowned up and bulged forward toward the middle."""
    t = np.linspace(1, -1, n, dtype=F32)
    x, y = float(xy[0]), float(xy[1])
    z = (float(_zs(x, y)) - inset) * t
    return np.stack([np.full(n, x) + xbulge * (1 - t ** 2), np.full(n, y) + crown * (1 - t ** 2), z], 1)


def _arch(xc, r=0.42, y0=0.40):
    """Bottom edge y over x for a panel cut round a wheel at xc."""
    def f(x):
        x = np.asarray(x, F32)
        h = np.sqrt(np.maximum(r * r - (x - xc) ** 2, 0))
        return np.where(np.abs(x - xc) < r, np.maximum(0.33 + h, y0), y0)
    return f


FRONT_X, REAR_X = 1.36, -1.30
_fa, _ra = _arch(FRONT_X, y0=0.42), _arch(REAR_X)
A_LINE = [(0.87, 0.95), (0.03, 1.39)]     # screen pillar, belt to roof
C_LINE = [(-1.66, 0.99), (-1.18, 1.39)]   # rear screen, deck to roof


def body_side(m, s, pid):
    """The fixed side frame: sill, A / B / C pillars, roof rail, rear quarter, wing."""
    n = 40
    xs = np.linspace(0.95, -0.92, n)
    ruled(m, side(np.stack([xs, np.full(n, 0.28)], 1), s), side(np.stack([xs, np.full(n, 0.40)], 1), s), 3, pid=pid)
    # A pillar
    a0 = resample(A_LINE, 24)
    ruled(m, side(a0, s), side(a0 - [0.08, 0.0], s), 3, pid=pid)
    # B pillar
    yb = np.linspace(0.40, 1.37, 24)
    ruled(m, side(np.stack([np.linspace(-0.36, -0.34, 24), yb], 1), s),
          side(np.stack([np.linspace(-0.45, -0.43, 24), yb], 1), s), 3, pid=pid)
    # C pillar: from the rear door's frame back to the rear screen
    c0 = resample([(-1.02, float(_belt(-1.02))), (-0.95, 1.345)], 20)
    c1 = resample(C_LINE, 20)
    ruled(m, side(c0, s), side(c1, s), 5, pid=pid)
    # rear quarter below the belt, cut round the rear wheel, to the tail
    xq = np.linspace(-1.02, -2.20, 48)
    ruled(m, side(np.stack([xq, _ra(xq)], 1), s), side(np.stack([xq, _belt(xq)], 1), s), 6, pid=pid)
    # front wing, a panel of its own
    xf = np.linspace(0.96, 2.12, 48)
    ruled(m, side(np.stack([xf, _fa(xf)], 1), s), side(np.stack([xf, _hood(xf)], 1), s), 6)


def door(m, outline, window, x0, x1, bottom, s=1):
    """A door: the skin below the belt, a frame round the glass, a shut face
    all round for its thickness. outline is the closed side-view shape."""
    pid = m.ids + 1
    m.ids += 1
    lo = resample(outline, 160, closed=True)
    ruled(m, side(lo, s), side(lo, s, inset=0.10), 2, pid=pid)
    w = resample(window, 140, closed=True)
    ruled(m, side(w, s), side(offset_loop(w, 0.055), s), 2, pid=pid)
    ruled(m, side(w, s), side(w, s, inset=0.10), 2, pid=pid)
    # the skin: bottom edge up to the belt, x across
    xs = np.linspace(x1, x0, 40)
    bot = bottom(xs)
    ruled(m, side(np.stack([xs, bot], 1), s), side(np.stack([xs, _belt(xs)], 1), s), 6, pid=pid)
    # an inner skin, so the open shut faces read as a box
    ruled(m, side(np.stack([xs, bot], 1), s, 0.10), side(np.stack([xs, _belt(xs)], 1), s, 0.10), 4, pid=pid)


def _fd():
    b = float(_belt(0.92))
    out = [(0.92, 0.40), (-0.36, 0.40), (-0.36, float(_belt(-0.36))), (-0.34, 1.355), (0.05, 1.355),
           (0.86, 0.955), (0.92, b)]
    win = [(-0.30, float(_belt(-0.30)) + 0.005), (-0.29, 1.355), (0.05, 1.355), (0.86, 0.955), (0.86, b + 0.005)]
    return out, win


def _rd():
    arc = [(REAR_X + math.cos(a) * 0.42, 0.33 + math.sin(a) * 0.42)
           for a in np.linspace(math.asin(0.07 / 0.42), math.radians(48), 10)]
    out = [(-0.44, 0.40)] + arc + [(-1.02, float(_ra(-1.02))), (-1.02, float(_belt(-1.02))), (-0.95, 1.355),
                                   (-0.43, 1.355), (-0.44, float(_belt(-0.44)))]
    win = [(-0.49, float(_belt(-0.49)) + 0.005), (-0.48, 1.355), (-0.95, 1.355), (-1.02, float(_belt(-1.02)) + 0.005)]
    return out, win


def cross_sheet(m, xy_rows, n=24, crown=0.0, xb=0.0, pid=None):
    """A sheet across the car through side-view stations [(x, y), ...]."""
    return grid(m, np.stack([across(p, n, crown, xbulge=xb) for p in xy_rows]), pid=pid)


V_WEIGHT = cam(-24, 15)


@part('weight', V_WEIGHT)
def m_weight(m):
    for s in (1, -1):
        m.ids += 1
        body_side(m, s, m.ids)
    # roof, screen header and cowl, rear header and deck rail
    xr = np.linspace(0.04, -1.19, 30)
    n = 40
    t = np.linspace(1, -1, n, dtype=F32)
    rows = []
    for x in xr:   # crowned, its edges turning down to the door tops
        y = float(_roof(x)) + 0.05 * (1 - t ** 2) - (float(_roof(x)) - 1.335) * t ** 10
        rows.append(np.stack([np.full(n, x), y, t * _zs(np.full(n, x), y)], 1))
    G = np.stack(rows)
    grid(m, G)
    hdr = m.ids + 1
    cross_sheet(m, [A_LINE[1], (0.10, 1.355)], crown=0.05, pid=hdr)
    cross_sheet(m, [(-1.18, 1.39), (-1.24, 1.355)], crown=0.05, pid=hdr)
    cowl = m.ids + 1
    m.ids += 1
    cross_sheet(m, [(0.95, 0.93), A_LINE[0]], crown=0.01, pid=cowl)
    cross_sheet(m, [(-1.60, 1.035), C_LINE[0], (-1.70, 0.99)], crown=0.02, pid=cowl)
    # floor
    xf = np.linspace(1.95, -1.95, 24)
    grid(m, np.stack([np.stack([np.full(n, x), np.full(n, 0.30), t * 0.72], 1) for x in xf]), mat='dark')
    # nose: wrapped bumper and front panel, lamps and grille set on it
    def nose(u, v):   # u -1..1 across (left .. right), v 0..1 up
        y = 0.30 + v * (float(_hood(2.12)) - 0.30)
        x = 2.10 + 0.14 * (1 - u ** 6) - 0.05 * (1 - v) ** 3
        return np.stack([x, y, -u * float(_W(2.12)) * (1 - 0.06 * (1 - v))], -1)

    def nose_patch(u0, u1, v0, v1, d=0.0, pid=None, nu=20, nv=6):
        U, V = np.meshgrid(np.linspace(u0, u1, nu), np.linspace(v0, v1, nv))
        G = nose(U, V)
        G[..., 0] += d
        return grid(m, G, pid=pid)
    nose_patch(-1, 1, 0, 1, nu=40, nv=10)
    for a, b in ((-0.93, -0.55), (0.55, 0.93)):
        nose_patch(a, b, 0.66, 0.93, 0.012, nu=10, nv=5)
    nose_patch(-0.42, 0.42, 0.50, 0.86, 0.012, nu=14, nv=5)
    nose_patch(-0.62, 0.62, 0.10, 0.32, 0.012, nu=16, nv=4)
    # tail panel with its lamps
    def tail(u, v):
        y = 0.32 + v * (0.99 - 0.32)
        x = -2.20 - 0.07 * (1 - u ** 6) + 0.04 * (1 - v) ** 3
        return np.stack([x, y, -u * float(_W(-2.2)) * (1 - 0.05 * (1 - v))], -1)

    def tail_patch(u0, u1, v0, v1, d=0.0, nu=20, nv=6):
        U, V = np.meshgrid(np.linspace(u0, u1, nu), np.linspace(v0, v1, nv))
        G = tail(U, V)
        G[..., 0] -= d
        return grid(m, G)
    tail_patch(-1, 1, 0, 1, nu=40, nv=10)
    for a, b in ((-0.95, -0.45), (0.45, 0.95)):
        tail_patch(a, b, 0.62, 0.90, 0.012, nu=10, nv=5)
    tail_patch(-0.30, 0.30, 0.66, 0.86, 0.012, nu=8, nv=4)
    # the far doors stay on; the near ones come off and stand out to the side
    fo, fw = _fd()
    ro, rw = _rd()
    fb = lambda x: np.full(len(x), 0.40, F32)
    for s, off in ((-1, (0, 0)), (1, (0.10, -0.12))):
        with m.at(t=(off[0], -0.02 * s, 1.15 * (s > 0))):
            door(m, fo, fw, -0.36, 0.92, fb, s)
        with m.at(t=(off[1], -0.02 * s, 1.15 * (s > 0))):
            door(m, ro, rw, -1.02, -0.44, _ra, s)
    # bonnet, swung up off its hinges at the screen and lifted clear
    xh0, xh1 = 0.95, 2.13
    nu, nv = 30, 26
    U, T = np.meshgrid(np.linspace(0, 1, nu), np.linspace(1, -1, nv), indexing='ij')
    X = xh0 + U * (xh1 - 0.07 * T ** 4 - xh0)
    Y = _hood(X) + 0.045 * (1 - T ** 2) + 0.012
    Z = T * (_zs(X, _hood(X)) - 0.015)
    pv = np.array([xh0, float(_hood(xh0)), 0], F32)
    R = rot(roll=6)
    with m.at(R, pv + np.array([0.20, 0.42, 0], F32) - R @ pv):
        grid(m, np.stack([X, Y, Z], -1))
        ruled(m, np.stack([X[-1], Y[-1], Z[-1]], 1), np.stack([X[-1] - 0.015, Y[-1] - 0.06, Z[-1]], 1), 2)
    # boot lid, the same, its back edge turning down
    xb0, xb1 = -1.70, -2.20
    U, T = np.meshgrid(np.linspace(0, 1, 20), np.linspace(1, -1, nv), indexing='ij')
    X = xb0 + U * (xb1 + 0.05 * T ** 4 - xb0)
    Y = 1.00 + 0.025 * (1 - T ** 2) + 0.03 * U - 0.06 * U ** 4
    Z = T * (_W(X) - 0.03)
    pv = np.array([xb0, 1.0, 0], F32)
    R = rot(roll=-9)
    with m.at(R, pv + np.array([-0.08, 0.26, 0], F32) - R @ pv):
        grid(m, np.stack([X, Y, Z], -1))
        ruled(m, np.stack([X[-1], Y[-1], Z[-1]], 1), np.stack([X[-1] + 0.01, Y[-1] - 0.14, Z[-1]], 1), 3)
    # roll cage: main hoop at the B pillars, A-pillar bars, roof bars, door bars, back stays
    r = 0.026
    for s in (1, -1):
        zi = 0.66
        m.tube(chaikin([(0.80, 0.32, s * 0.72), (0.74, 0.93, s * 0.70), (0.06, 1.31, s * 0.56),
                        (-0.47, 1.32, s * 0.56)], 2), r, 16)
        m.tube([(0.78, 0.36, s * 0.73), (-0.46, 0.80, s * 0.72)], r, 16)
        m.tube([(0.78, 0.80, s * 0.73), (-0.46, 0.38, s * 0.72)], r, 16)
        m.tube([(-0.47, 1.30, s * 0.55), (-1.75, 0.34, s * 0.62)], r, 16)
    m.tube(chaikin([(-0.47, 0.32, 0.73), (-0.47, 1.30, 0.58), (-0.47, 1.33, 0.0), (-0.47, 1.30, -0.58),
                    (-0.47, 0.32, -0.73)], 3), r * 1.15, 16)
    m.tube([(-0.47, 1.28, 0.55), (-0.47, 0.36, -0.70)], r, 16)
    m.tube([(0.74, 0.93, 0.70), (0.74, 0.93, -0.70)], r, 16)


def sheet(images, cols, path, bg=(14, 16, 22)):
    w, h = images[0].size
    rows = (len(images) + cols - 1) // cols
    o = Image.new('RGB', (w * cols, h * rows), bg)
    for i, im in enumerate(images):
        o.paste(im, ((i % cols) * w, (i // cols) * h), im)
    o.save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--only', default='')
    ap.add_argument('--sheet', default='')
    ap.add_argument('--size', type=int, default=1600)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    only = [s for s in a.only.split(',') if s]
    shots = []
    for name, (f, view, tile) in MODELS.items():
        if only and name not in only:
            continue
        t0 = time.time()
        m = Model()
        f(m)
        im = render_lines(m, view, a.size)
        im.save(os.path.join(a.out, 'ui_partpic_%s.png' % name))
        shots.append(im)
        print('%-12s %6d tris  %.1fs' % (name, sum(len(t) for t in m.T), time.time() - t0))
    tiles = []
    for name, f in TILES.items():
        if only and 'tile_' + name not in only and 'tiles' not in only:
            continue
        c = Flat(512)
        f(c)
        im = c.image()
        im.save(os.path.join(a.out, 'ui_parttile_%s.png' % name))
        tiles.append(im)
    if a.sheet and tiles:
        sheet(tiles, 4, a.sheet.replace('.png', '_tiles.png'))
    if a.sheet and shots:
        sheet([s.resize((704, 320), Image.LANCZOS) for s in shots], 3, a.sheet)


if __name__ == '__main__':
    main()
