// Output DSP: channel/sample-rate conversion to 48 kHz stereo, 10-band
// peaking equalizer, volume and a soft limiter.
#pragma once
#include <cstdint>
#include <vector>
#include "ytm/ipc.h"

class Resampler {
public:
    void reset(int inRate, int inChannels);
    // Feeds `frames` input frames, appends 48k stereo float frames to `out`.
    void process(const int16_t *in, int frames, std::vector<float> &out);
private:
    int    m_inRate = 48000, m_inCh = 2;
    double m_step = 1.0, m_pos = 0.0;
    float  m_lastL = 0, m_lastR = 0;
};

class Equalizer {
public:
    void configure(const YtmEqConfig &cfg, int sampleRate = 48000);
    void process(float *stereo, int frames);
    void reset();
private:
    struct Biquad { float b0, b1, b2, a1, a2; float z1[2], z2[2]; bool active; };
    Biquad m_bands[YTM_EQ_BANDS]{};
    float  m_preamp = 1.0f;
    bool   m_enabled = false;
};

// Tempo change without pitch change (WSOLA) on 48k stereo float.
class TimeStretch {
public:
    TimeStretch();
    void setSpeed(float s) { m_speed = s; }
    float speed() const { return m_speed; }
    void reset();
    // Feeds `frames` frames; appends the stretched output to `out`.
    void process(const float *in, int frames, std::vector<float> &out);
private:
    static constexpr int N = 1024, Hs = N / 2, T = 192, L = 256;
    float m_speed = 1.0f;
    std::vector<float> m_in, m_ola, m_win;
    double m_ipos = 0;      // next analysis position (frames into m_in)
    int    m_prev = -1;     // previous chosen segment start
};

// Applies volume, soft-clips and converts to s16.
void finalizeOutput(const float *in, int16_t *out, int frames, float volume);
