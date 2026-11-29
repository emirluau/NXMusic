#include "spectrum.hpp"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>

namespace {

constexpr int kN = 1024;
constexpr float kRate = 48000.0f;

void fft(std::complex<float> *a, int n) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -2.0f * (float)M_PI / len;
        std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (int i = 0; i < n; i += len) {
            std::complex<float> w(1, 0);
            for (int k = 0; k < len / 2; k++) {
                std::complex<float> u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

struct Tables {
    float window[kN];
    int lo[YTM_SPECTRUM_BANDS], hi[YTM_SPECTRUM_BANDS];
    float tilt[YTM_SPECTRUM_BANDS];
    Tables() {
        for (int i = 0; i < kN; i++) window[i] = 0.5f - 0.5f * std::cos(2.0f * (float)M_PI * i / (kN - 1));
        const float f0 = 40.0f, f1 = 16000.0f;
        for (int b = 0; b < YTM_SPECTRUM_BANDS; b++) {
            float fa = f0 * std::pow(f1 / f0, (float)b / YTM_SPECTRUM_BANDS);
            float fb = f0 * std::pow(f1 / f0, (float)(b + 1) / YTM_SPECTRUM_BANDS);
            lo[b] = std::clamp((int)(fa * kN / kRate), 1, kN / 2 - 1);
            hi[b] = std::clamp((int)(fb * kN / kRate), lo[b], kN / 2 - 1);
            // +3 dB/octave so a typical (pink-ish) mix looks level across bands.
            tilt[b] = 3.0f * std::log2(std::sqrt(fa * fb) / 1000.0f);
        }
    }
};

} // namespace

void computeSpectrum(const float *stereo, int frames, YtmSpectrum &out) {
    static Tables t;
    static std::complex<float> buf[kN];
    uint32_t seq = out.seq;
    memset(&out, 0, sizeof(out));
    out.seq = seq + 1;
    if (frames <= 0) return;
    int n = std::min(frames, kN), start = std::max(0, (frames - kN) / 2);
    double sumSq = 0;
    for (int i = 0; i < kN; i++) {
        float m = 0;
        if (i < n) {
            const float *p = stereo + (size_t)(start + i) * 2;
            m = 0.5f * (p[0] + p[1]);
            sumSq += (double)m * m;
        }
        buf[i] = std::complex<float>(m * t.window[i], 0);
    }
    fft(buf, kN);
    for (int b = 0; b < YTM_SPECTRUM_BANDS; b++) {
        float mag = 0;
        for (int k = t.lo[b]; k <= t.hi[b]; k++) mag = std::max(mag, std::abs(buf[k]));
        float db = 20.0f * std::log10(mag / (kN / 4.0f) + 1e-9f) + t.tilt[b];
        float v = (db + 60.0f) / 60.0f;          // -60 dB .. 0 dB -> 0 .. 1
        out.bands[b] = (uint8_t)std::clamp((int)(v * 255.0f), 0, 255);
    }
    float rms = (float)std::sqrt(sumSq / std::max(1, n));
    float ldb = 20.0f * std::log10(rms + 1e-9f);
    out.level = (uint8_t)std::clamp((int)((ldb + 45.0f) / 45.0f * 255.0f), 0, 255);
}
