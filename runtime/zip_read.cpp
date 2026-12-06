// Reading files out of a .zip: see zip_read.h.
#include "zip_read.h"
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace {

FILE* open_read(const std::string& path) {
#ifdef _WIN32
    return _wfopen(std::filesystem::path(path).wstring().c_str(), L"rb");
#else
    return fopen(path.c_str(), "rb");
#endif
}

uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// ---- inflate (RFC 1951), after Mark Adler's puff.c
struct Huffman {
    uint16_t count[16];   // codes of each length
    uint16_t symbol[320]; // symbols in canonical order
};

struct Inflater {
    const uint8_t* in;
    size_t n, pos = 0;
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    bool bad = false;
    std::vector<uint8_t>& out;
    Inflater(const uint8_t* i, size_t len, std::vector<uint8_t>& o) : in(i), n(len), out(o) {}

    int bits(int need) {
        uint32_t val = bitbuf;
        while (bitcnt < need) {
            if (pos >= n) { bad = true; return 0; }
            val |= (uint32_t)in[pos++] << bitcnt;
            bitcnt += 8;
        }
        bitbuf = val >> need;
        bitcnt -= need;
        return (int)(val & ((1u << need) - 1));
    }

    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; len++) {
            code |= bits(1);
            if (bad) return -1;
            int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }

    // false if the lengths over-subscribe the code (incomplete codes are allowed, as in zlib)
    static bool build(Huffman& h, const uint8_t* length, int count) {
        memset(h.count, 0, sizeof h.count);
        for (int s = 0; s < count; s++) h.count[length[s]]++;
        if (h.count[0] == count) return true;   // no codes: fine unless one is used
        int left = 1;
        for (int len = 1; len < 16; len++) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) return false;
        }
        uint16_t offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; len++) offs[len + 1] = (uint16_t)(offs[len] + h.count[len]);
        for (int s = 0; s < count; s++)
            if (length[s]) h.symbol[offs[length[s]]++] = (uint16_t)s;
        return true;
    }

    bool stored() {
        bitbuf = 0;
        bitcnt = 0;   // to the next byte boundary
        if (pos + 4 > n) return false;
        unsigned len = in[pos] | in[pos + 1] << 8;
        unsigned nlen = in[pos + 2] | in[pos + 3] << 8;
        pos += 4;
        if (len != (~nlen & 0xFFFFu) || pos + len > n) return false;
        out.insert(out.end(), in + pos, in + pos + len);
        pos += len;
        return true;
    }

    bool codes(const Huffman& lencode, const Huffman& distcode) {
        static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                           35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                           1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 256) { out.push_back((uint8_t)sym); continue; }
            if (sym == 256) return true;
            sym -= 257;
            if (sym >= 29) return false;
            int len = lbase[sym] + bits(lext[sym]);
            int ds = decode(distcode);
            if (ds < 0 || ds >= 30) return false;
            size_t dist = dbase[ds] + (size_t)bits(dext[ds]);
            if (bad || dist > out.size()) return false;
            size_t from = out.size() - dist;
            for (int k = 0; k < len; k++) out.push_back(out[from + k]);   // may overlap: byte by byte
        }
    }

    bool fixed() {
        static Huffman lencode, distcode;
        static bool made = false;
        if (!made) {
            uint8_t l[288];
            int s = 0;
            for (; s < 144; s++) l[s] = 8;
            for (; s < 256; s++) l[s] = 9;
            for (; s < 280; s++) l[s] = 7;
            for (; s < 288; s++) l[s] = 8;
            build(lencode, l, 288);
            for (s = 0; s < 30; s++) l[s] = 5;
            build(distcode, l, 30);
            made = true;
        }
        return codes(lencode, distcode);
    }

    bool dynamic() {
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (bad || nlen > 286 || ndist > 30) return false;
        uint8_t lengths[320] = {};
        for (int i = 0; i < ncode; i++) lengths[order[i]] = (uint8_t)bits(3);
        Huffman lencode, distcode;
        if (bad || !build(lencode, lengths, 19)) return false;
        int index = 0;
        while (index < nlen + ndist) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 16) { lengths[index++] = (uint8_t)sym; continue; }
            int len = 0, rep;
            if (sym == 16) {
                if (index == 0) return false;
                len = lengths[index - 1];
                rep = 3 + bits(2);
            } else if (sym == 17) {
                rep = 3 + bits(3);
            } else {
                rep = 11 + bits(7);
            }
            if (bad || index + rep > nlen + ndist) return false;
            while (rep--) lengths[index++] = (uint8_t)len;
        }
        if (lengths[256] == 0) return false;   // no end-of-block code
        if (!build(lencode, lengths, nlen) || !build(distcode, lengths + nlen, ndist)) return false;
        return codes(lencode, distcode);
    }

    bool run() {
        int last;
        do {
            last = bits(1);
            int type = bits(2);
            if (bad) return false;
            bool ok = type == 0 ? stored() : type == 1 ? fixed() : type == 2 ? dynamic() : false;
            if (!ok || bad) return false;
        } while (!last);
        return true;
    }
};

}  // namespace

bool inflate_raw(const uint8_t* in, size_t n, std::vector<uint8_t>& out) {
    Inflater f(in, n, out);
    return f.run();
}

bool zip_list(const std::string& path, std::vector<ZipEntry>& out) {
    FILE* f = open_read(path);
    if (!f) return false;
    bool ok = false;
    do {
        if (_fseeki64(f, 0, SEEK_END) != 0) break;
        int64_t size = _ftelli64(f);
        if (size < 22) break;
        // the end-of-central-directory record: in the last 64 KiB + 22 bytes (after a comment)
        int64_t tail = size < 65557 ? size : 65557;
        std::vector<uint8_t> buf((size_t)tail);
        _fseeki64(f, size - tail, SEEK_SET);
        if (fread(buf.data(), 1, buf.size(), f) != buf.size()) break;
        int64_t eocd = -1;
        for (int64_t i = tail - 22; i >= 0; i--)
            if (le32(&buf[(size_t)i]) == 0x06054b50u) { eocd = i; break; }
        if (eocd < 0) break;
        const uint8_t* e = &buf[(size_t)eocd];
        uint16_t count = le16(e + 10);
        uint32_t cd_size = le32(e + 12), cd_off = le32(e + 16);
        if ((int64_t)cd_off + cd_size > size) break;
        std::vector<uint8_t> cd(cd_size);
        _fseeki64(f, cd_off, SEEK_SET);
        if (fread(cd.data(), 1, cd.size(), f) != cd.size()) break;
        size_t p = 0;
        ok = true;
        for (unsigned i = 0; i < count; i++) {
            if (p + 46 > cd.size() || le32(&cd[p]) != 0x02014b50u) { ok = false; break; }
            uint16_t flags = le16(&cd[p + 8]);
            ZipEntry z;
            z.method = le16(&cd[p + 10]);
            z.csize = le32(&cd[p + 20]);
            z.usize = le32(&cd[p + 24]);
            uint16_t nl = le16(&cd[p + 28]), xl = le16(&cd[p + 30]), cl = le16(&cd[p + 32]);
            z.local_offset = le32(&cd[p + 42]);
            if (p + 46 + nl > cd.size()) { ok = false; break; }
            z.name.assign((const char*)&cd[p + 46], nl);
            p += 46 + (size_t)nl + xl + cl;
            if (z.name.empty() || z.name.back() == '/') continue;    // a folder
            if (flags & 1) continue;                                  // encrypted
            if (z.method != 0 && z.method != 8) continue;
            if (z.csize == 0xFFFFFFFFu || z.usize == 0xFFFFFFFFu) continue;   // zip64
            out.push_back(std::move(z));
        }
    } while (false);
    fclose(f);
    return ok;
}

bool zip_read(const std::string& path, const ZipEntry& e, std::vector<uint8_t>& out) {
    FILE* f = open_read(path);
    if (!f) return false;
    bool ok = false;
    uint8_t lh[30];
    std::vector<uint8_t> raw;
    if (_fseeki64(f, e.local_offset, SEEK_SET) == 0 && fread(lh, 1, 30, f) == 30 && le32(lh) == 0x04034b50u &&
        _fseeki64(f, (int64_t)e.local_offset + 30 + le16(lh + 26) + le16(lh + 28), SEEK_SET) == 0) {
        raw.resize(e.csize);
        ok = fread(raw.data(), 1, raw.size(), f) == raw.size();
    }
    fclose(f);
    if (!ok) return false;
    out.clear();
    if (e.method == 0) {
        out.swap(raw);
    } else {
        out.reserve(e.usize);
        if (!inflate_raw(raw.data(), raw.size(), out)) return false;
    }
    return out.size() == e.usize;
}
