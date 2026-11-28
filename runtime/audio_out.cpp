// Host audio: waveOut playback (windowed builds) and optional WAV recording.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>
#include "rt.h"

std::string g_record_wav;

namespace {
FILE* wav;
uint32_t wav_bytes;

void wav_write_header() {
    uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0};
    uint32_t rate = 44100, bps = 44100 * 4, riff = 36 + wav_bytes;
    memcpy(h + 4, &riff, 4);
    memcpy(h + 24, &rate, 4);
    memcpy(h + 28, &bps, 4);
    h[32] = 4; h[34] = 16;
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &wav_bytes, 4);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, 44, wav);
    fseek(wav, 0, SEEK_END);
}

void wav_close() {
    if (!wav) return;
    wav_write_header();
    fclose(wav);
    wav = nullptr;
}

#ifndef GT_HEADLESS_ONLY
constexpr int NBUF = 12;
HWAVEOUT wo;
WAVEHDR hdr[NBUF];
std::vector<int16_t> bufs[NBUF];
bool wo_ok;

void wo_open() {
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 2;
    f.nSamplesPerSec = 44100;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 4;
    f.nAvgBytesPerSec = 44100 * 4;
    wo_ok = waveOutOpen(&wo, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR;
    for (auto& h : hdr) h.dwFlags = WHDR_DONE;
}
#endif
// Trophy chime: two bell notes (E6 then B6) with a soft octave partial,
// synthesised once at 44.1 kHz and mixed over the game's output.
std::vector<int16_t> chime;
std::atomic<int> chime_pos{-1};

void chime_build() {
    if (!chime.empty()) return;
    const double rate = 44100.0, two_pi = 6.283185307179586;
    const int n = (int)(rate * 1.1);
    chime.assign((size_t)n, 0);
    struct Note { double t0, f; };
    const Note notes[] = {{0.0, 1318.5}, {0.11, 1975.5}};
    for (int i = 0; i < n; i++) {
        double t = i / rate, v = 0;
        for (const Note& nt : notes) {
            double u = t - nt.t0;
            if (u < 0) continue;
            double env = std::min(1.0, u / 0.004) * std::exp(-u * 4.5);
            v += env * (std::sin(two_pi * nt.f * u) + 0.35 * std::sin(two_pi * nt.f * 2.0 * u) * std::exp(-u * 6.0));
        }
        chime[(size_t)i] = (int16_t)std::lround(std::clamp(v * 0.22, -1.0, 1.0) * 32767.0);
    }
}

void chime_mix(int16_t* stereo, int frames) {
    int p = chime_pos.load();
    if (p < 0) return;
    int n = (int)chime.size();
    for (int i = 0; i < frames && p < n; i++, p++)
        for (int c = 0; c < 2; c++)
            stereo[i * 2 + c] = (int16_t)std::clamp(stereo[i * 2 + c] + chime[(size_t)p], -32768, 32767);
    chime_pos.store(p >= n ? -1 : p);
}
}  // namespace

void host_audio_chime() {
    chime_build();
    chime_pos.store(0);
}

void host_audio_push(const int16_t* in, int frames) {
    if (frames <= 0) return;
    static std::vector<int16_t> mixed;
    mixed.assign(in, in + frames * 2);
    chime_mix(mixed.data(), frames);
    const int16_t* stereo = mixed.data();
    if (!g_record_wav.empty()) {
        if (!wav) {
            wav = fopen(g_record_wav.c_str(), "wb");
            if (wav) { wav_bytes = 0; wav_write_header(); atexit(wav_close); }
        }
        if (wav) { fwrite(stereo, 4, (size_t)frames, wav); wav_bytes += (uint32_t)frames * 4; }
    }
#ifndef GT_HEADLESS_ONLY
    if (g_cfg.headless) return;
    static bool opened;
    if (!opened) { opened = true; wo_open(); }
    if (!wo_ok) return;
    // Find a finished buffer; if all are queued (running ahead), drop this block.
    int queued = 0, slot = -1;
    for (int i = 0; i < NBUF; i++) {
        if (hdr[i].dwFlags & WHDR_DONE) { if (slot < 0) slot = i; }
        else queued++;
    }
    if (slot < 0 || queued > 6) return;
    WAVEHDR& h = hdr[slot];
    if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &h, sizeof h);
    bufs[slot].assign(stereo, stereo + frames * 2);
    // Prime with silence on (re)start so playback does not underrun instantly.
    if (queued == 0) bufs[slot].insert(bufs[slot].begin(), (size_t)frames * 2 * 2, 0);
    h = WAVEHDR{};
    h.lpData = (LPSTR)bufs[slot].data();
    h.dwBufferLength = (DWORD)(bufs[slot].size() * 2);
    waveOutPrepareHeader(wo, &h, sizeof h);
    waveOutWrite(wo, &h, sizeof h);
#endif
}
