// Title / artist / album tags of local audio files (ID3v2, ID3v1, FLAC and
// Ogg/Opus Vorbis comments). Pictures are skipped (see embedded_art).
#pragma once
#include <string>

struct LocalTags { std::string title, artist, album; };

bool readLocalTags(const std::string &path, LocalTags &out);
