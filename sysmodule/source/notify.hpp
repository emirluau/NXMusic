#pragma once
#include <string>

bool ultrahandInstalled();
// Queues a "Now Playing: title - artist" toast for the Ultrahand overlay menu.
// coverJpg: encoded cover image (JPEG/PNG) for the icon, may be empty.
void notifyNowPlaying(const std::string &title, const std::string &artist, const std::string &coverJpg);
