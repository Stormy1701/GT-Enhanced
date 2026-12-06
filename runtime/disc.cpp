// Disc image reader: BIN/CUE (Redump layout, one BIN per track), or a CHD
// (chdman createcd) through libchdr (third_party/libchdr).
#include "rt.h"
#include <libchdr/chd.h>
#include <libchdr/cdrom.h>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

Disc g_disc;

static uint32_t msf_to_frames(const std::string& s) {
    int m = 0, sec = 0, f = 0;
    sscanf(s.c_str(), "%d:%d:%d", &m, &sec, &f);
    return (uint32_t)((m * 60 + sec) * 75 + f);
}

bool disc_is_chd(const std::string& path) {
    char magic[8] = {};
    FILE* fp = _wfopen(std::filesystem::path(path).wstring().c_str(), L"rb");
    if (!fp) return false;
    size_t n = fread(magic, 1, 8, fp);
    fclose(fp);
    return n == 8 && memcmp(magic, "MComprHD", 8) == 0;
}

void Disc::close() {
    for (auto& t : tracks) if (t.fp) fclose(t.fp);
    tracks.clear();
    total_sectors = 0;
    if (chd) chd_close(chd);
    chd = nullptr;
    hunk.clear();
    hunk_num = ~0u;
    frames_per_hunk = chd_frames = 0;
}

bool Disc::open(const std::string& path) {
    close();
    return disc_is_chd(path) ? open_chd(path) : open_cue(path);
}

bool Disc::open_cue(const std::string& cue_path) {
    namespace fs = std::filesystem;
    std::ifstream in(cue_path);
    if (!in) return false;
    fs::path dir = fs::path(cue_path).parent_path();
    std::string line, cur_file;
    uint32_t file_lba = 0;
    uint32_t cur_file_sectors = 0;
    std::vector<Track> out;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string kw;
        ls >> kw;
        for (auto& ch : kw) ch = (char)toupper((unsigned char)ch);
        if (kw == "FILE") {
            size_t q1 = line.find('"'), q2 = line.rfind('"');
            if (!cur_file.empty()) file_lba += cur_file_sectors;
            cur_file = (dir / line.substr(q1 + 1, q2 - q1 - 1)).string();
            std::error_code ec;
            cur_file_sectors = (uint32_t)(fs::file_size(cur_file, ec) / 2352);
            if (ec) { rt_log(LOG_CD, "missing track file %s", cur_file.c_str()); return false; }
        } else if (kw == "TRACK") {
            std::string num, type;
            ls >> num >> type;
            Track t;
            t.file = cur_file;
            t.audio = type == "AUDIO";
            t.file_lba = file_lba;
            t.sectors = cur_file_sectors;
            t.index1 = file_lba;
            out.push_back(t);
        } else if (kw == "INDEX") {
            std::string num, msf;
            ls >> num >> msf;
            if (!out.empty() && num == "01") out.back().index1 = out.back().file_lba + msf_to_frames(msf);
        }
    }
    if (out.empty()) return false;
    for (auto& t : out) {
        t.fp = fopen(t.file.c_str(), "rb");
        if (!t.fp) { rt_log(LOG_CD, "cannot open %s", t.file.c_str()); return false; }
    }
    tracks = std::move(out);
    total_sectors = tracks.back().file_lba + tracks.back().sectors;
    rt_log(LOG_CD, "disc: %d tracks, %u sectors", (int)tracks.size(), total_sectors);
    return true;
}

// chdman's CD layout: each frame is 2352 bytes of sector and 96 of subcode,
// every track's frames padded to a multiple of four, audio stored big-endian.
// A pregap of type V... is stored (counted in FRAMES); any other is not.
bool Disc::open_chd(const std::string& chd_path) {
    chd_error err = chd_open(chd_path.c_str(), CHD_OPEN_READ, nullptr, &chd);
    if (err != CHDERR_NONE) {
        rt_log(LOG_CD, "cannot open CHD %s: %s", chd_path.c_str(), chd_error_string(err));
        chd = nullptr;
        return false;
    }
    const chd_header* h = chd_get_header(chd);
    if (!h || h->hunkbytes == 0 || h->hunkbytes % CD_FRAME_SIZE) {
        rt_log(LOG_CD, "CHD %s is not a CD image", chd_path.c_str());
        close();
        return false;
    }
    frames_per_hunk = h->hunkbytes / CD_FRAME_SIZE;
    chd_frames = h->totalhunks * frames_per_hunk;
    hunk.resize(h->hunkbytes);

    std::vector<Track> out;
    uint32_t lba = 0, frame = 0;
    for (uint32_t i = 0;; i++) {
        char meta[256] = {};
        char type[32] = {}, subtype[32] = {}, pgtype[32] = {}, pgsub[32] = {};
        int num = 0, frames = 0, pregap = 0, postgap = 0;
        if (chd_get_metadata(chd, CDROM_TRACK_METADATA2_TAG, i, meta, sizeof meta - 1, nullptr, nullptr, nullptr) == CHDERR_NONE) {
            if (sscanf(meta, CDROM_TRACK_METADATA2_FORMAT, &num, type, subtype, &frames, &pregap, pgtype, pgsub, &postgap) != 8)
                break;
        } else if (chd_get_metadata(chd, CDROM_TRACK_METADATA_TAG, i, meta, sizeof meta - 1, nullptr, nullptr, nullptr) == CHDERR_NONE) {
            if (sscanf(meta, CDROM_TRACK_METADATA_FORMAT, &num, type, subtype, &frames) != 4) break;
        } else {
            break;
        }
        bool audio = strcmp(type, "AUDIO") == 0;
        if (!audio && strcmp(type, "MODE1_RAW") && strcmp(type, "MODE2_RAW")) {
            rt_log(LOG_CD, "CHD track %d is %s: only raw 2352-byte sectors are read", num, type);
            close();
            return false;
        }
        bool pregap_stored = pgtype[0] == 'V';
        // Track 1's two-second lead-in sits before LBA 0: some tools record it
        // as an unstored pregap, but the data still starts at LBA 0.
        if (i == 0 && !pregap_stored) pregap = 0;
        Track t;
        t.audio = audio;
        t.file_lba = lba;
        t.data_lba = pregap_stored ? lba : lba + (uint32_t)pregap;
        t.index1 = lba + (uint32_t)pregap;
        t.sectors = (uint32_t)frames + (pregap_stored ? 0 : (uint32_t)pregap);
        t.chd_frame = frame;
        out.push_back(t);
        lba += t.sectors + (uint32_t)postgap;
        frame += ((uint32_t)frames + CD_TRACK_PADDING - 1) / CD_TRACK_PADDING * CD_TRACK_PADDING;
    }
    if (out.empty() || frame > chd_frames + CD_TRACK_PADDING) {
        rt_log(LOG_CD, "CHD %s has no usable track list", chd_path.c_str());
        close();
        return false;
    }
    tracks = std::move(out);
    total_sectors = lba;
    rt_log(LOG_CD, "disc: %d tracks in a CHD, %u sectors, %u frames per hunk", (int)tracks.size(), total_sectors,
           frames_per_hunk);
    return true;
}

bool Disc::read_chd_frame(uint32_t frame, bool audio, uint8_t* out) {
    if (frame >= chd_frames) return false;
    uint32_t hn = frame / frames_per_hunk;
    if (hn != hunk_num) {
        if (chd_read(chd, hn, hunk.data()) != CHDERR_NONE) { hunk_num = ~0u; return false; }
        hunk_num = hn;
    }
    const uint8_t* src = hunk.data() + (size_t)(frame % frames_per_hunk) * CD_FRAME_SIZE;
    if (audio)
        for (int i = 0; i < 2352; i += 2) { out[i] = src[i + 1]; out[i + 1] = src[i]; }
    else
        memcpy(out, src, 2352);
    return true;
}

uint32_t Disc::track_start(int t) const {
    if (t < 1 || t > (int)tracks.size()) return 0;
    return tracks[t - 1].index1;
}

bool Disc::is_audio_at(uint32_t lba) const {
    for (auto& t : tracks)
        if (lba >= t.file_lba && lba < t.file_lba + t.sectors) return t.audio;
    return false;
}

bool Disc::read_sector(uint32_t lba, uint8_t* out) {
    for (auto& t : tracks) {
        if (lba < t.file_lba || lba >= t.file_lba + t.sectors) continue;
        if (chd) {
            if (lba < t.data_lba) { memset(out, 0, 2352); return true; }   // unstored pregap: silence
            if (read_chd_frame(t.chd_frame + (lba - t.data_lba), t.audio, out)) return true;
            memset(out, 0, 2352);
            return false;
        }
        _fseeki64(t.fp, (int64_t)(lba - t.file_lba) * 2352, SEEK_SET);
        return fread(out, 1, 2352, t.fp) == 2352;
    }
    memset(out, 0, 2352);
    return false;
}
