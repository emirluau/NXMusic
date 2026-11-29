// Sound effects (applied by the service after the equalizer). Shared ids for
// the app, the overlay and the service; names are "fx.<id>" in the lang files.
#pragma once
#include <string>

namespace ytm {

constexpr const char *kEffects[] = {
    "off", "lofi", "reverb", "delay", "pitch", "chorus", "deep", "chipmunk", "robot", "autotune",
    "8d", "vaporwave", "telephone", "underwater", "karaoke",
};
constexpr int kEffectCount = sizeof(kEffects) / sizeof(kEffects[0]);

inline int effectIndex(const std::string &id) {
    for (int i = 0; i < kEffectCount; i++) if (id == kEffects[i]) return i;
    return 0;
}

} // namespace ytm
