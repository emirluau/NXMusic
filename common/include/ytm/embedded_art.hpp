// Cover art stored inside audio files (ID3v2 APIC/PIC, FLAC PICTURE).
#pragma once
#include <string>

namespace ytm {
bool isAudioPath(const std::string &path);
// Reads the embedded picture (JPEG/PNG bytes) of an audio file.
bool readEmbeddedArt(const std::string &path, std::string &out);
}
