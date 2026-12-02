"""HD car pictures for the redrawn GT mode screens (the Collection, the dealers'
line-ups): every car of GTMENU's car list seen from the same front three-quarter
angle, taken from the game's own 3D models on the Custom Race showroom.

  py -3.12 tools/hd_cars.py list SHOTS          SHOTS/cars.txt: each car's GTMAIN id
                                                (its index in SYSTEM.DAT's code table,
                                                CAR.DAT items 2n / 2n + 1) and code
  (windowed run, GT_CARSHOTS=SHOTS, Custom Race on its car page: see custom_race.cpp)
  py -3.12 tools/hd_cars.py build SHOTS OUT     OUT/ui_car_<code>.png (trimmed, the
                                                showroom's black shadow taken out) and
                                                OUT/ui_car_covered.png (a car under a cover)

Capture route (fresh data folder, unthrottled window):
  GT_CARSHOTS=SHOTS gtrecomp.exe --data DIR --no-launcher --unthrottled --frames 14000
    --press start@5000+4,start@5200+4,down@5420+4,down@5460+4,cross@5520+4,cross@5800+4,cross@6000+4
"""
import os
import sys

import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.join(os.path.dirname(__file__), '..')

# GTMENU's car list (resource 13, 178 records of 424 bytes, +0 the code), in its order.
CODES = '''tstln tlevn ttrnn texvn tceln tcegn tm2vn tm2sn tchvn tchsn tsoon tsoan tmrln tmr2n tsorn tsonn tsprn
tspnn tsgtn tspon tlvon ttron tsplr t-ron t-hvr t-eln t-oan t-pnn t-rdn t-plr nzxvn nzx2n nzx3n nzxsn nr02n nr32n
nv12n nv22n nn32n nt32n nm32n n432n nt33n nr33n nv33n nr34n nv34n nq15n ns15n nq14n ns14n nq23n ns23n nq13n ns13n
npron nprin n180n n18nn n18sn nplon nl33r n-32n n-00n n-33n n-13n n-15r n-18n mgoon mgotn mgton mgttn mgtmn mgnon
mgntn mgagn mgaln mecln mftrn mfton mftgn mftxn mftnn mlnon mlnnn mmgrn mmgon mgtlr m-tor m-nnn hnsxn hnsrn hnsbn
hnssn hnsnn hpren hprvn hpnen hpnvn hinsn hinrn hcfnn hcvnn hcvrn hdeln hdern hdegn hdesn hcvon hcfon hcrxn hacsn
hacwn hnslr h-err h-rxn h-vrn acosn acoen altsn an16n av16n as16n aminn amivn amisn afo7n afd7n afb7n afx7n afa7n
afr7n afc7n ademn adgln adlxn afn7r a-ian a-emn a-a7r ssvxn ssv4n slgbn slgan slgnn slgwn siprn sipan sipbn sipcn
sipdn sipsn siptn sipzn sipwn sipxr s-v4n s-pbn ld7cn ld7vn l-7cn dvprn dvpgn dcphn d-pgr d-phr ccrvn ccrcn ccamn
c-30n vcrbn vgr5n vgrfn v-rbr amian arodn cc67n tceen'''.split()
ANGLE = 512   # front three-quarter, nose to the right (4096 a turn)
OUT_W, OUT_H = 560, 264   # every picture: the car fitted in, centred, its wheels on one line


def main_codes():
    """SYSTEM.DAT's car code table (GTMAIN ids): 6-byte entries, '0logn' first."""
    d = open(os.path.join(ROOT, 'build/extract/disc/SYSTEM.DAT'), 'rb').read()
    i = d.find(b'0logn\x00')
    if i < 0:
        sys.exit('SYSTEM.DAT: no car code table')
    out = []
    while d[i + 5] == 0 and all(48 <= b < 123 or b == 45 for b in d[i:i + 5]):
        out.append(d[i:i + 5].decode())
        i += 6
    return out


def cmd_list(shots):
    main = main_codes()
    os.makedirs(shots, exist_ok=True)
    with open(os.path.join(shots, 'cars.txt'), 'w') as f:
        for c in CODES:
            f.write('%d %s %d\n' % (main.index(c), c, ANGLE))
    print('%d cars -> %s' % (len(CODES), os.path.join(shots, 'cars.txt')))


def clean(path):
    """A shot without the showroom's shadow (opaque pure black: a textured or lit
    polygon never comes out exactly black), trimmed and scaled to OUT_H."""
    a = np.array(Image.open(path).convert('RGBA')).astype(np.int32)
    rgb, al = a[..., :3], a[..., 3]
    shadow = (al > 0) & (rgb.sum(-1) == 0)
    # the dark fringe the supersampling left round the shadow
    grown = np.array(Image.fromarray((shadow * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(7))) > 0
    shadow |= grown & (rgb.sum(-1) < 40)
    al = np.where(shadow, 0, al)
    a[..., 3] = al
    im = Image.fromarray(a.astype(np.uint8), 'RGBA')
    bb = im.split()[3].point(lambda v: 255 if v > 8 else 0).getbbox()
    if not bb:
        return None
    im = im.crop(bb)
    k = min((OUT_W - 16) / im.width, (OUT_H - 12) / im.height)
    im = im.resize((max(1, round(im.width * k)), max(1, round(im.height * k))), Image.LANCZOS)
    out = Image.new('RGBA', (OUT_W, OUT_H), (0, 0, 0, 0))
    out.paste(im, ((OUT_W - im.width) // 2, OUT_H - 6 - im.height))
    return out


def covered(cars, shape):
    """A generic car under a black fitted cover: one car's silhouette (a plain
    coupe), closed over the wheels and softened, shaded as satin cloth with
    folds and a hem at the bottom."""
    H, W = OUT_H, OUT_W
    al = shape.split()[3].point(lambda v: 255 if v > 100 else 0)
    # the cloth bridges the gaps (spoilers, mirrors, wheel arches): close, then smooth the outline
    al = al.filter(ImageFilter.MaxFilter(9)).filter(ImageFilter.MinFilter(9))
    al = al.filter(ImageFilter.GaussianBlur(3)).point(lambda v: 255 if v > 128 else 0)
    m = np.array(al, np.float32) / 255
    mask = np.array(al.filter(ImageFilter.GaussianBlur(1.2)), np.float32) / 255
    # height: rounded in from the edges (several blurs = a soft distance field)
    h = np.zeros_like(m)
    for r, w in ((3, 0.25), (8, 0.35), (20, 0.4)):
        h += w * np.array(al.filter(ImageFilter.GaussianBlur(r)), np.float32) / 255
    h = np.where(m > 0, h, 0)
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    # long soft folds running down the sides, a few creases near the hem
    fold = 0.012 * np.sin(xx * 0.045 + 2.2 * np.sin(yy * 0.02)) * np.clip((yy - H * 0.45) / (H * 0.5), 0, 1)
    bottom = np.array([np.max(np.nonzero(m[:, x])[0]) if m[:, x].any() else 0 for x in range(W)], np.float32)
    hem = np.exp(-((bottom[None, :] - yy - 7) / 3.0) ** 2) * 0.08
    hf = h + fold * h + hem
    gy, gx = np.gradient(hf * H * 0.25)
    nrm = np.stack([-gx, -gy, np.ones_like(hf)], -1)
    nrm /= np.linalg.norm(nrm, axis=-1, keepdims=True)
    L = np.array([-0.35, -0.75, 0.55], np.float32); L /= np.linalg.norm(L)
    Hv = L + np.array([0, 0, 1], np.float32); Hv /= np.linalg.norm(Hv)
    diff = np.clip(nrm @ L, 0, 1)
    spec = np.clip(nrm @ Hv, 0, 1) ** 24
    sheen = np.clip(1 - nrm[..., 2], 0, 1) ** 1.5
    top = np.clip(1 - yy / H, 0, 1)
    # the body's form under the cloth: the car's own lighting, softened
    lum = np.array(shape.convert('L').filter(ImageFilter.GaussianBlur(5)), np.float32) / 255
    lum = np.where(m > 0, lum / max(lum[m > 0].max(), 1e-3), 0)
    v = 8 + 14 * diff + 40 * lum ** 1.6 + 70 * spec * (0.4 + 0.6 * top) + 16 * sheen
    rgb = np.stack([v * 0.94, v * 0.97, v * 1.06], -1)
    out = np.concatenate([np.clip(rgb, 0, 255), (mask * 255)[..., None]], -1).astype(np.uint8)
    return Image.fromarray(out, 'RGBA')


def cmd_build(shots, out):
    os.makedirs(out, exist_ok=True)
    cars, missing, shape = [], [], None
    for c in CODES:
        p = os.path.join(shots, c + '.png')
        if not os.path.exists(p):
            missing.append(c)
            continue
        im = clean(p)
        if im is None:
            missing.append(c)
            continue
        im.save(os.path.join(out, 'ui_car_%s.png' % c))
        cars.append(im)
        if c == 'ld7cn':   # the cover's shape: Aston Martin DB7 coupe
            shape = im
    covered(cars, shape or cars[0]).save(os.path.join(out, 'ui_car_covered.png'))
    print('%d pictures, covered car -> %s' % (len(cars), out))
    if missing:
        print('missing:', ' '.join(missing))


if __name__ == '__main__':
    if len(sys.argv) >= 3 and sys.argv[1] == 'list':
        cmd_list(sys.argv[2])
    elif len(sys.argv) >= 4 and sys.argv[1] == 'build':
        cmd_build(sys.argv[2], sys.argv[3])
    else:
        sys.exit(__doc__)
