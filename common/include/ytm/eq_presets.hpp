// Equalizer presets shared by the app and the overlay.
#pragma once
#include <cstring>
#include "ipc.h"

namespace ytm {

struct EqPreset {
    const char *id;
    float gains[YTM_EQ_BANDS];   // 31 62 125 250 500 1k 2k 4k 8k 16k
};

inline constexpr EqPreset kEqPresets[] = {
    {"flat",       { 0,  0,  0,  0,  0,  0,  0,  0,  0,  0}},
    {"bass",       { 6,  5,  4,  2,  0,  0,  0,  0,  0,  0}},
    {"treble",     { 0,  0,  0,  0,  0,  0,  2,  4,  5,  6}},
    {"vocal",      {-2, -2, -1,  1,  3,  4,  3,  1,  0, -1}},
    {"rock",       { 5,  4,  2,  0, -1, -1,  1,  3,  4,  5}},
    {"pop",        {-1,  0,  2,  4,  4,  2,  0, -1, -1, -1}},
    {"electronic", { 5,  4,  1,  0, -2,  1,  0,  1,  4,  5}},
    {"jazz",       { 3,  2,  1,  2, -1, -1,  0,  1,  2,  3}},
    {"classical",  { 4,  3,  2,  1, -1, -1,  0,  2,  3,  4}},
    {"loudness",   { 6,  4,  0,  0, -2,  0, -1,  0,  4,  2}},
};

inline constexpr int kEqPresetCount = sizeof(kEqPresets) / sizeof(kEqPresets[0]);
inline constexpr const char *kEqBandLabels[YTM_EQ_BANDS] = {"31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"};

inline void applyEqPreset(YtmEqConfig &eq, int index) {
    if (index < 0 || index >= kEqPresetCount) return;
    memcpy(eq.gains_db, kEqPresets[index].gains, sizeof(eq.gains_db));
    eq.enabled = index != 0;
    eq.preamp_db = 0;
    float maxBoost = 0;
    for (float g : eq.gains_db) if (g > maxBoost) maxBoost = g;
    eq.preamp_db = -maxBoost * 0.5f;   // headroom against clipping
}

inline int findEqPreset(const char *id) {
    for (int i = 0; i < kEqPresetCount; i++) if (strcmp(kEqPresets[i].id, id) == 0) return i;
    return -1;
}

} // namespace ytm
