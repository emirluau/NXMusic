// Sound effects on 48 kHz stereo float (see ytm/effects.hpp for the list).
#pragma once
#include <string>
#include <vector>
#include <cstdint>

class SoundFx {
public:
    // id: effect id, amount: 0..100 (dry/wet), pitchSemi: semitones for "pitch".
    void configure(const std::string &id, int amount, int pitchSemi);
    void process(float *stereo, int frames);
    void reset();
    bool active() const { return m_fx != Off && m_mix > 0.0f; }

    // Building blocks (public for tests).
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void lowpass(float f, float q = 0.707f);
        void highpass(float f, float q = 0.707f);
        float run(float x) { float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    };
    // Delay-line pitch shifter (two crossfaded read heads).
    struct Shifter {
        static constexpr int W = 2048, N = 8192;
        std::vector<float> buf;
        int w = 0;
        float phase = 0;
        void reset() { buf.assign(N, 0.0f); w = 0; phase = 0; }
        float run(float x, float ratio);
    };

private:
    enum Fx { Off, Lofi, Reverb, Delay, Pitch, Chorus, Deep, Chipmunk, Robot, AutoTune,
              EightD, Vaporwave, Telephone, Underwater, Karaoke };
    struct Comb { std::vector<float> b; int i = 0; float store = 0; float run(float x, float fb, float damp); };
    struct Allpass { std::vector<float> b; int i = 0; float run(float x); };
    struct Line {                                     // plain delay line with fractional read
        std::vector<float> b; int w = 0;
        void init(int n) { b.assign(n, 0.0f); w = 0; }
        void push(float x) { b[w] = x; w = (w + 1) % (int)b.size(); }
        float read(float d) const;                    // d samples ago (>= 1)
    };

    float reverb(int ch, float x);
    float detectRatio();                              // auto-tune: correction for the current note

    Fx    m_fx = Off;
    float m_mix = 1.0f;
    float m_ratio = 1.0f;                             // pitch ratio for pitch effects
    std::string m_id;
    int   m_amount = -1, m_semi = 999;

    Shifter m_shift[2];
    Comb    m_comb[2][4];
    Allpass m_ap[2][2];
    Line    m_line[2];
    Biquad  m_lp[2], m_lp2[2], m_hp[2], m_bass[2];
    double  m_t = 0;                                  // seconds since reset (LFOs)
    uint32_t m_rng = 12345;
    float   m_hold[2] = {0, 0};
    int     m_holdN = 0;
    // auto-tune
    std::vector<float> m_mono;
    int     m_monoN = 0;
    float   m_tuneRatio = 1.0f, m_tuneTarget = 1.0f;
};
