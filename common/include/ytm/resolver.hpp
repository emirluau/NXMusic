// Turns a YouTube videoId into a playable/downloadable audio stream.
//
// InnerTube /player with clients that return plain (non signature-ciphered)
// googlevideo URLs, ported from yt-dlp's JavaScript-free extraction path
// (VISIONOS + visitorData first, then ANDROID_VR / IOS as fallbacks).
#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "config.hpp"

namespace ytm {

struct StreamInfo {
    std::string url;
    std::string userAgent;
    std::vector<std::string> headers;
    std::string mime;            // e.g. audio/webm; codecs="opus"
    int64_t     contentLength = -1;
    uint32_t    durationMs = 0;
    std::string via;             // "native"
    bool        isMusicVideo = false;
    bool        hasLoudness = false;
    float       loudnessDb = 0;      // how much louder than YouTube's reference level (dB)   // has a real video (not just a still cover)
    std::string error;
};

bool resolveStream(const std::string &videoId, const Config &cfg, StreamInfo &out);
// H.264 video-only stream (no audio) of a music video, for the player backdrop.
bool resolveVideo(const std::string &videoId, const Config &cfg, int maxHeight, StreamInfo &out);

} // namespace ytm
