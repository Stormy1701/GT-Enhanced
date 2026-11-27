#!/usr/bin/env python3
"""Unpack Gran Turismo's self-extracting PS-X EXEs.

Every executable on the disc (SCUS_941.94, GTOS/GTMENU/GTMAIN/GTEND.EXE) is a
small stub plus an in-place, backwards LZ stream. At the entry point
`lui/ori a0` points to a "PSLZ" header:

  +0  'PSLZ'
  +4  last byte of the decompressed image
  +8  decompressed size
  +12 last byte of the compressed stream
  +16 address the stub copies its decoder to
  +20 decoder size
  +24 real entry point (start of the decompressed image)

Decoding (as in the stub at header+0x98): read a flag byte, then 8 items, low
bit first. 0 = literal byte; 1 = length byte (n+3) then a 7- or 15-bit offset
(high bit of the first byte selects 15). All pointers walk downwards; stop
when the source pointer reaches the destination pointer.

Usage: pslz.py <in.exe> <out.exe>   writes a normal PS-X EXE (header kept,
entry point = the real entry, text = the decompressed image).
"""
import struct
import sys


def unpack(d):
    assert d[:8] == b"PS-X EXE"
    pc, gp, taddr, tsize = struct.unpack_from("<4I", d, 0x10)
    ram = bytearray(0x200000)
    ram[taddr & 0x1FFFFF:(taddr & 0x1FFFFF) + tsize] = d[0x800:0x800 + tsize]

    def w(a):
        return struct.unpack_from("<I", ram, a & 0x1FFFFF)[0]
    hdr = ((w(pc) & 0xFFFF) << 16) | (w(pc + 4) & 0xFFFF)
    assert ram[hdr & 0x1FFFFF:(hdr & 0x1FFFFF) + 4] == b"PSLZ", "no PSLZ header"
    dst_end, size, src_end, _reloc, _rsz, entry = struct.unpack_from("<6I", ram, (hdr & 0x1FFFFF) + 4)
    s = src_end & 0x1FFFFF
    o = dst_end & 0x1FFFFF
    while True:
        flags = ram[s]; s -= 1
        for _ in range(8):
            if not s < o:
                break
            v1 = ram[s]; s -= 1
            if flags & 1 == 0:
                ram[o] = v1; o -= 1
            else:
                v0 = ram[s]; s -= 1
                n = v1 + 3
                if v0 & 0x80:
                    v0 = ((v0 & 0x7F) << 8) | ram[s]; s -= 1
                p = o + v0 + 1
                for _ in range(n):
                    ram[o] = ram[p]; o -= 1; p -= 1
            flags >>= 1
        if not s < o:
            break
    base = entry & 0x1FFFFF
    img = bytes(ram[base:base + size])
    return img, entry, gp, hdr


def main():
    d = open(sys.argv[1], "rb").read()
    img, entry, gp, _ = unpack(d)
    hdr = bytearray(d[:0x800])
    struct.pack_into("<4I", hdr, 0x10, entry, gp, entry, len(img))
    open(sys.argv[2], "wb").write(bytes(hdr) + img)
    print(f"{sys.argv[1]}: entry {entry:08x} size {len(img):x}")


if __name__ == "__main__":
    main()
