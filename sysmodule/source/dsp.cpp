#include "dsp.hpp"
#include <cmath>
#include <algorithm>

static const float kBandFreqs[YTM_EQ_BANDS] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

void Resampler::reset(int inRate, int inChannels) {
    m_inRate = inRate > 0 ? inRate : 48000;
    m_inCh = inChannels > 0 ? inChannels : 2;
    m_step = (double)m_inRate / 48000.0;
    m_pos = 0.0;
    m_lastL = m_lastR = 0;
}

void Resampler::process(const int16_t *in, int frames, std::vector<float> &out) {
    auto sample = [&](int i, float &l, float &r) {
        if (i < 0) { l = m_lastL; r = m_lastR; return; }
        const int16_t *s = in + i * m_inCh;
        l = s[0] / 32768.0f;
        r = (m_inCh >= 2 ? s[1] : s[0]) / 32768.0f;
    };
    if (m_inRate == 48000) {
        out.reserve(out.size() + frames * 2);
        for (int i = 0; i < frames; i++) {
            float l, r;
            sample(i, l, r);
            out.push_back(l);
            out.push_back(r);
        }
        if (frames > 0) sample(frames - 1, m_lastL, m_lastR);
        return;
    }
    // Linear interpolation; m_pos is relative to the previous block's last frame (-1).
    while (m_pos < frames - 1) {
        int i0 = (int)std::floor(m_pos);
        float t = (float)(m_pos - i0);
        float l0, r0, l1, r1;
        sample(i0, l0, r0);
        sample(i0 + 1, l1, r1);
        out.push_back(l0 + (l1 - l0) * t);
        out.push_back(r0 + (r1 - r0) * t);
        m_pos += m_step;
    }
    m_pos -= frames;
    if (frames > 0) sample(frames - 1, m_lastL, m_lastR);
}

void Equalizer::configure(const YtmEqConfig &cfg, int sampleRate) {
    m_enabled = cfg.enabled != 0;
    m_preamp = std::pow(10.0f, cfg.preamp_db / 20.0f);
    const float Q = 1.41f;
    for (int i = 0; i < YTM_EQ_BANDS; i++) {
        Biquad &b = m_bands[i];
        float gain = std::clamp(cfg.gains_db[i], -12.0f, 12.0f);
        b.active = std::fabs(gain) > 0.05f && kBandFreqs[i] < sampleRate / 2;
        if (!b.active) continue;
        float A = std::pow(10.0f, gain / 40.0f);
        float w0 = 2.0f * (float)M_PI * kBandFreqs[i] / sampleRate;
        float alpha = std::sin(w0) / (2.0f * Q);
        float c = std::cos(w0);
        float a0 = 1.0f + alpha / A;
        b.b0 = (1.0f + alpha * A) / a0;
        b.b1 = (-2.0f * c) / a0;
        b.b2 = (1.0f - alpha * A) / a0;
        b.a1 = (-2.0f * c) / a0;
        b.a2 = (1.0f - alpha / A) / a0;
    }
}

void Equalizer::reset() {
    for (auto &b : m_bands) { b.z1[0] = b.z1[1] = b.z2[0] = b.z2[1] = 0; }
}

void Equalizer::process(float *s, int frames) {
    if (!m_enabled) return;
    for (int f = 0; f < frames; f++) {
        for (int ch = 0; ch < 2; ch++) {
            float x = s[f * 2 + ch] * m_preamp;
            for (auto &b : m_bands) {
                if (!b.active) continue;
                // Transposed direct form II
                float y = b.b0 * x + b.z1[ch];
                b.z1[ch] = b.b1 * x - b.a1 * y + b.z2[ch];
                b.z2[ch] = b.b2 * x - b.a2 * y;
                x = y;
            }
            s[f * 2 + ch] = x;
        }
    }
}

void finalizeOutput(const float *in, int16_t *out, int frames, float volume) {
    for (int i = 0; i < frames * 2; i++) {
        float x = in[i] * volume;
        // Soft knee above 0.9 to avoid harsh clipping when EQ boosts.
        if (x > 0.9f) x = 0.9f + 0.1f * std::tanh((x - 0.9f) / 0.1f);
        else if (x < -0.9f) x = -0.9f + 0.1f * std::tanh((x + 0.9f) / 0.1f);
        out[i] = (int16_t)std::clamp(x * 32767.0f, -32768.0f, 32767.0f);
    }
}

// ------------------------------------------------------------- time stretch

TimeStretch::TimeStretch() {
    m_win.resize(N);
    for (int i = 0; i < N; i++) m_win[i] = 0.5f - 0.5f * std::cos(2.0f * (float)M_PI * i / N);   // periodic Hann: sums to 1 at 50% overlap
    reset();
}

void TimeStretch::reset() {
    m_in.clear();
    m_ola.assign(N * 2, 0.0f);
    m_ipos = 0;
    m_prev = -1;
}

void TimeStretch::process(const float *in, int frames, std::vector<float> &out) {
    if (std::fabs(m_speed - 1.0f) < 0.01f) {
        // Normal speed: pass through (flush what was left from a stretch first).
        if (!m_in.empty() || m_prev >= 0) {
            // Continue from where the stretched output got to (a tiny jump at most).
            int from = m_prev >= 0 ? m_prev + Hs : (int)m_ipos;
            from = std::max(0, std::min(from, (int)m_in.size() / 2));
            out.insert(out.end(), m_in.begin() + from * 2, m_in.end());
            reset();
        }
        out.insert(out.end(), in, in + frames * 2);
        return;
    }
    m_in.insert(m_in.end(), in, in + frames * 2);
    int have = (int)m_in.size() / 2;
    for (;;) {
        int base = (int)m_ipos;
        if (base + T + N > have) break;
        if (m_prev >= 0 && m_prev + Hs + L > have) break;
        int pos = base;
        if (m_prev >= 0) {
            // Pick the segment near `base` that best continues the previous one.
            const float *nat = &m_in[(m_prev + Hs) * 2];
            float best = -1e30f;
            for (int d = -T; d <= T; d += 2) {
                int c = base + d;
                if (c < 0) continue;
                const float *cand = &m_in[c * 2];
                float acc = 0;
                for (int i = 0; i < L * 2; i += 4) acc += (nat[i] + nat[i + 1]) * (cand[i] + cand[i + 1]);
                if (acc > best) { best = acc; pos = c; }
            }
        }
        const float *seg = &m_in[pos * 2];
        for (int i = 0; i < N; i++) {
            m_ola[i * 2] += seg[i * 2] * m_win[i];
            m_ola[i * 2 + 1] += seg[i * 2 + 1] * m_win[i];
        }
        out.insert(out.end(), m_ola.begin(), m_ola.begin() + Hs * 2);
        std::copy(m_ola.begin() + Hs * 2, m_ola.end(), m_ola.begin());
        std::fill(m_ola.end() - Hs * 2, m_ola.end(), 0.0f);
        m_prev = pos;
        m_ipos += Hs * m_speed;
    }
    // Drop input nobody needs any more.
    int drop = std::min((int)m_ipos - T, m_prev);
    if (drop > 0) {
        m_in.erase(m_in.begin(), m_in.begin() + drop * 2);
        m_ipos -= drop;
        m_prev -= drop;
    }
}
