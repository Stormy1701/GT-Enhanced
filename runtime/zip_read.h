// Reading files out of a .zip (texture packs in mods/, see hd_assets.h).
//
// Only what a texture pack needs: the central directory, and entries that are
// stored or deflated (method 0 / 8), no encryption, no zip64. Deflate is
// decoded here (RFC 1951), so the runtime needs no zlib.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ZipEntry {
    std::string name;        // as in the zip, '/' separated
    uint32_t local_offset = 0;
    uint32_t csize = 0, usize = 0;
    uint16_t method = 0;     // 0 stored, 8 deflated
};

// The entries of the zip at `path` (files only, no folders). False if it isn't a zip.
bool zip_list(const std::string& path, std::vector<ZipEntry>& out);
// One entry's bytes, uncompressed. False on a read or decode error.
bool zip_read(const std::string& path, const ZipEntry& e, std::vector<uint8_t>& out);
// Raw deflate (no zlib header), appended to `out`.
bool inflate_raw(const uint8_t* in, size_t n, std::vector<uint8_t>& out);
