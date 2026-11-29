// Lyrics for the full-screen player: time-synced lyrics from LRCLIB
// (lrclib.net, free, no account) with YouTube Music's plain lyrics as fallback.
#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "ytm/innertube.hpp"

struct LyricLine { uint32_t ms = 0; std::string text; };

struct Lyrics {
    std::string key;           // track identity the lyrics belong to
    bool synced = false;
    std::vector<LyricLine> lines;
    std::string source;
    bool instrumental = false;
};

Lyrics fetchLyrics(ytm::InnerTube &yt, const YtmTrack &track);
// Line index for a playback position (synced lyrics), or -1 before the first line.
int lyricLineAt(const Lyrics &l, uint32_t posMs);
