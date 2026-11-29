#include "fx.hpp"
#include <cmath>
#include <algorithm>
#include <cstring>

namespace {
constexpr float kRate = 48000.0f;
constexpr float kPi = 3.14159265f;
const char *kIds[] = {"off", "lofi", "reverb", "delay", "pitch", "chorus", "deep", "chipmunk", "robot", "autotune",
                      "8d", "vaporwave", "telephone", "underwater", "karaoke"};
float semis(float s) { return std::pow(2.0f, s / 12.0f); }
float softclip(float x) { return std::tanh(x); }
}

// ------------------------------------------------------------- blocks

void SoundFx::Biquad::lowpass(float f, float q) {
    float w = 2 * kPi * f / kRate, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a;
    b0 = (1 - c) / 2 / n; b1 = (1 - c) / n; b2 = b0; a1 = -2 * c / n; a2 = (1 - a) / n;
}

void SoundFx::Biquad::highpass(float f, float q) {
    float w = 2 * kPi * f / kRate, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a;
    b0 = (1 + c) / 2 / n; b1 = -(1 + c) / n; b2 = b0; a1 = -2 * c / n; a2 = (1 - a) / n;
}

float SoundFx::Shifter::run(float x, float ratio) {
    buf[w] = x;
    // Two heads half a window apart; each fades in and out (sin^2 windows sum to 1).
    auto tap = [&](float ph) {
        float d = ph * W + 2.0f;
        float pos = (float)w - d;
        while (pos < 0) pos += N;
        int i0 = (int)pos;
        float fr = pos - i0;
        float a = buf[i0 % N], b = buf[(i0 + 1) % N];
        float s = std::sin(kPi * ph);
        return (a + (b - a) * fr) * s * s;
    };
    float p2 = phase + 0.5f;
    if (p2 >= 1) p2 -= 1;
    float y = tap(phase) + tap(p2);
    phase += (1.0f - ratio) / W;
    while (phase >= 1) phase -= 1;
    while (phase < 0) phase += 1;
    w = (w + 1) % N;
    return y;
}

float SoundFx::Comb::run(float x, float fb, float damp) {
    float y = b[i];
    store = y * (1 - damp) + store * damp;
    b[i] = x + store * fb;
    i = (i + 1) % (int)b.size();
    return y;
}

float SoundFx::Allpass::run(float x) {
    float bo = b[i];
    float y = -x + bo;
    b[i] = x + bo * 0.5f;
    i = (i + 1) % (int)b.size();
    return y;
}

float SoundFx::Line::read(float d) const {
    int n = (int)b.size();
    float pos = (float)w - d;
    while (pos < 0) pos += n;
    int i0 = (int)pos;
    float fr = pos - i0;
    float a = b[i0 % n], c = b[(i0 + 1) % n];
    return a + (c - a) * fr;
}

// ------------------------------------------------------------- setup

void SoundFx::configure(const std::string &id, int amount, int pitchSemi) {
    if (id == m_id && amount == m_amount && pitchSemi == m_semi) return;
    bool changed = id != m_id;
    m_id = id; m_amount = amount; m_semi = pitchSemi;
    m_fx = Off;
    for (int i = 0; i < (int)(sizeof(kIds) / sizeof(kIds[0])); i++) if (id == kIds[i]) m_fx = (Fx)i;
    m_mix = std::clamp(amount, 0, 100) / 100.0f;
    m_ratio = m_fx == Pitch ? semis((float)std::clamp(pitchSemi, -12, 12))
            : m_fx == Deep ? semis(-5) : m_fx == Chipmunk ? semis(7) : m_fx == Vaporwave ? semis(-3) : 1.0f;
    if (changed) reset();
}

void SoundFx::reset() {
    static const int combs[4] = {1214, 1293, 1390, 1476};   // Freeverb lengths at 48 kHz
    static const int aps[2] = {605, 480};
    for (int ch = 0; ch < 2; ch++) {
        m_shift[ch].reset();
        for (int k = 0; k < 4; k++) { m_comb[ch][k].b.assign(combs[k] + ch * 25, 0.0f); m_comb[ch][k].i = 0; m_comb[ch][k].store = 0; }
        for (int k = 0; k < 2; k++) { m_ap[ch][k].b.assign(aps[k] + ch * 25, 0.0f); m_ap[ch][k].i = 0; }
        m_line[ch].init(m_fx == Delay ? 48000 : 4096);
        m_lp[ch] = m_lp2[ch] = m_hp[ch] = m_bass[ch] = Biquad{};
        switch (m_fx) {
        case Lofi: m_lp[ch].lowpass(3800); m_lp2[ch].lowpass(3800); m_hp[ch].highpass(120); break;
        case Telephone: m_lp[ch].lowpass(3400, 1.0f); m_lp2[ch].lowpass(3400, 1.0f); m_hp[ch].highpass(320, 1.0f); break;
        case Underwater: m_lp[ch].lowpass(650); m_lp2[ch].lowpass(650); break;
        case Vaporwave: m_lp[ch].lowpass(7000); break;
        case Deep: m_bass[ch].lowpass(180); break;
        case Karaoke: m_bass[ch].lowpass(160); break;
        default: break;
        }
    }
    m_t = 0;
    m_hold[0] = m_hold[1] = 0;
    m_holdN = 0;
    m_mono.assign(2048, 0.0f);
    m_monoN = 0;
    m_tuneRatio = m_tuneTarget = 1.0f;
}

float SoundFx::reverb(int ch, float x) {
    float in = x * 0.15f, out = 0;
    for (int k = 0; k < 4; k++) out += m_comb[ch][k].run(in, 0.84f, 0.25f);
    for (int k = 0; k < 2; k++) out = m_ap[ch][k].run(out);
    return out;
}

// Auto-tune: autocorrelation pitch of the last ~43 ms (mono, 12 kHz), then the
// ratio that moves it to the nearest semitone.
float SoundFx::detectRatio() {
    const int n = 512;                    // 2048 samples / 4
    float s[n];
    for (int i = 0; i < n; i++) s[i] = m_mono[(m_monoN + i * 4) % 2048];
    float e0 = 0;
    for (int i = 0; i < n; i++) e0 += s[i] * s[i];
    if (e0 < 1e-4f) return 1.0f;
    float corr[152] = {};
    int best = 0;
    float bestC = 0;
    for (int lag = 11; lag <= 151; lag++) {          // 12 kHz / lag = 80 .. 1000 Hz
        float c = 0, e1 = 0;
        for (int i = 0; i + lag < n; i++) { c += s[i] * s[i + lag]; e1 += s[i + lag] * s[i + lag]; }
        corr[lag] = c / (std::sqrt(e0 * e1) + 1e-9f);
    }
    // First strong peak (avoids octave errors), then refine it between samples.
    float maxC = 0;
    for (int lag = 12; lag <= 150; lag++) maxC = std::max(maxC, corr[lag]);
    for (int lag = 12; lag <= 150; lag++)
        if (corr[lag] > 0.9f * maxC && corr[lag] >= corr[lag - 1] && corr[lag] >= corr[lag + 1]) { best = lag; bestC = corr[lag]; break; }
    if (best == 0 || bestC < 0.5f) return 1.0f;      // no clear pitch: leave it
    float a = corr[best - 1], b = corr[best], c = corr[best + 1], den = a - 2 * b + c;
    float lagF = best + (std::fabs(den) > 1e-6f ? 0.5f * (a - c) / den : 0.0f);
    float f = 12000.0f / lagF;
    float note = 12.0f * std::log2(f / 440.0f);
    float target = std::round(note);
    return std::clamp(semis(target - note), 0.94f, 1.06f);
}

// ------------------------------------------------------------- process

void SoundFx::process(float *st, int frames) {
    if (!active()) return;
    const float dt = 1.0f / kRate;
    for (int f = 0; f < frames; f++) {
        float L = st[f * 2], R = st[f * 2 + 1];
        float wl = L, wr = R;
        float t = (float)m_t;
        switch (m_fx) {
        case Lofi: {
            // wow (slow pitch wobble), low-pass, 12 kHz sample-hold, 10-bit, crackle + hiss
            float d = 60 + 40 * std::sin(2 * kPi * 0.5f * t);
            m_line[0].push(L); m_line[1].push(R);
            wl = m_line[0].read(d); wr = m_line[1].read(d);
            if (m_holdN++ % 4 == 0) { m_hold[0] = wl; m_hold[1] = wr; }
            wl = m_hold[0]; wr = m_hold[1];
            const float q = 512.0f;
            wl = std::round(wl * q) / q; wr = std::round(wr * q) / q;
            wl = m_hp[0].run(m_lp2[0].run(m_lp[0].run(wl))); wr = m_hp[1].run(m_lp2[1].run(m_lp[1].run(wr)));
            m_rng = m_rng * 1664525u + 1013904223u;
            float noise = ((m_rng >> 9) / 8388608.0f - 1.0f) * 0.006f;
            if ((m_rng >> 20) == 0) noise += ((m_rng & 1) ? 0.25f : -0.25f);   // rare pop
            wl = softclip(wl * 1.2f) * 0.85f + noise; wr = softclip(wr * 1.2f) * 0.85f + noise;
            break;
        }
        case Reverb:
            wl = L * 0.7f + reverb(0, (L + R) * 0.5f) ; wr = R * 0.7f + reverb(1, (L + R) * 0.5f);
            break;
        case Delay: {
            // ping-pong echo, 375 ms
            float d = 0.375f * kRate;
            float el = m_line[0].read(d), er = m_line[1].read(d);
            m_line[0].push(L + er * 0.45f);
            m_line[1].push(R + el * 0.45f);
            wl = L + el * 0.55f; wr = R + er * 0.55f;
            break;
        }
        case Pitch: case Chipmunk:
            wl = m_shift[0].run(L, m_ratio) * 1.25f; wr = m_shift[1].run(R, m_ratio) * 1.25f;
            break;
        case Deep:
            wl = m_shift[0].run(L, m_ratio) * 1.2f; wr = m_shift[1].run(R, m_ratio) * 1.2f;
            wl += m_bass[0].run(wl) * 0.6f; wr += m_bass[1].run(wr) * 0.6f;
            break;
        case Chorus: {
            m_line[0].push(L); m_line[1].push(R);
            float base = 0.018f * kRate, depth = 0.004f * kRate;
            float d1 = base + depth * std::sin(2 * kPi * 0.8f * t), d2 = base + depth * std::sin(2 * kPi * 0.8f * t + kPi / 2);
            float d3 = base * 1.4f + depth * std::sin(2 * kPi * 0.55f * t + kPi);
            wl = L * 0.6f + (m_line[0].read(d1) + m_line[0].read(d3)) * 0.4f;
            wr = R * 0.6f + (m_line[1].read(d2) + m_line[1].read(d3)) * 0.4f;
            break;
        }
        case Robot: {
            // metallic comb (10 ms) + ring modulation
            float d = 0.010f * kRate;
            float cl = m_line[0].read(d), cr = m_line[1].read(d);
            m_line[0].push(L + cl * 0.65f); m_line[1].push(R + cr * 0.65f);
            float ring = std::sin(2 * kPi * 70.0f * t);
            wl = (L + cl) * 0.5f * (0.4f + 0.6f * ring); wr = (R + cr) * 0.5f * (0.4f + 0.6f * ring);
            wl = softclip(wl * 3.0f) * 0.8f; wr = softclip(wr * 3.0f) * 0.8f;
            break;
        }
        case AutoTune: {
            m_mono[m_monoN] = (L + R) * 0.5f;
            m_monoN = (m_monoN + 1) % 2048;
            if (m_monoN % 512 == 0) m_tuneTarget = detectRatio();
            m_tuneRatio += (m_tuneTarget - m_tuneRatio) * 0.02f;   // fast retune: the robotic snap
            wl = m_shift[0].run(L, m_tuneRatio) * 1.25f; wr = m_shift[1].run(R, m_tuneRatio) * 1.25f;
            break;
        }
        case EightD: {
            // the sound circles around your head (~8 s per turn), with a little room
            float a = 2 * kPi * 0.125f * t;
            float pan = std::sin(a), mid = (L + R) * 0.5f, side = (L - R) * 0.5f;
            float gl = std::cos((pan + 1) * kPi / 4), gr = std::sin((pan + 1) * kPi / 4);
            wl = mid * gl * 1.3f + side * 0.3f; wr = mid * gr * 1.3f - side * 0.3f;
            float depth = 0.8f + 0.2f * std::cos(a);   // a bit quieter "behind"
            wl = wl * depth + reverb(0, mid) * 0.35f; wr = wr * depth + reverb(1, mid) * 0.35f;
            break;
        }
        case Vaporwave:
            wl = m_lp[0].run(m_shift[0].run(L, m_ratio)) * 1.25f; wr = m_lp[1].run(m_shift[1].run(R, m_ratio)) * 1.25f;
            {
                float m = (wl + wr) * 0.5f;
                wl = wl * 0.8f + reverb(0, m) * 0.9f;
                wr = wr * 0.8f + reverb(1, m) * 0.9f;
            }
            break;
        case Telephone: {
            float m = (L + R) * 0.5f;
            m = m_hp[0].run(m_lp2[0].run(m_lp[0].run(m)));
            wl = wr = softclip(m * 3.0f) * 0.6f;
            break;
        }
        case Underwater: {
            m_line[0].push(L); m_line[1].push(R);
            float d = 0.012f * kRate + 0.006f * kRate * std::sin(2 * kPi * 0.3f * t);
            wl = m_lp2[0].run(m_lp[0].run(m_line[0].read(d))) * 1.4f;
            wr = m_lp2[1].run(m_lp[1].run(m_line[1].read(d + 40))) * 1.4f;
            break;
        }
        case Karaoke: {
            // vocals are usually in the middle: keep the sides, plus the bass
            float side = (L - R) * 0.5f, bass = m_bass[0].run((L + R) * 0.5f);
            wl = side + bass; wr = -side + bass;
            break;
        }
        default: break;
        }
        st[f * 2] = L + (wl - L) * m_mix;
        st[f * 2 + 1] = R + (wr - R) * m_mix;
        m_t += dt;
        if (m_t > 3600) m_t -= 3600;
    }
}
