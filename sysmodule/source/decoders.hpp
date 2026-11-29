// Audio decoders. All produce interleaved signed 16-bit PCM.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "source.hpp"

class Decoder {
public:
    virtual ~Decoder() = default;
    virtual int      sampleRate() const = 0;
    virtual int      channels() const = 0;
    // Returns frames decoded, 0 on EOF, <0 on error.
    virtual int      read(int16_t *out, int maxFrames) = 0;
    virtual bool     seekMs(uint32_t ms) = 0;
    virtual uint32_t durationMs() const = 0;
    float gain = 1.0f;   // loudness normalization, applied by the player
};

// WebM (Matroska) container with an Opus track - what YouTube serves (itag 249/250/251).
std::unique_ptr<Decoder> openWebmOpus(std::unique_ptr<ByteSource> src, std::string &err);

// Local files, picked by extension: .mp3 .flac .wav .ogg/.opus .webm/.weba
std::unique_ptr<Decoder> openLocalFile(const std::string &path, std::string &err);
