// M3U / M3U8 playlists: export NXMusic playlists and import playlist files.
// Local files are written as paths, YouTube Music songs as music.youtube.com
// links and Spotify songs as open.spotify.com links.
#pragma once
#include <string>
#include <vector>
#include "ytm/playlists.hpp"

namespace m3u {

constexpr const char *kDir = "sdmc:/music/playlists";

// Writes <kDir>/<name>.m3u8; returns the path ("" on error).
std::string exportPlaylist(const ytm::LocalPlaylist &pl);
// .m3u / .m3u8 files under sdmc:/music.
std::vector<std::string> findFiles();
// Reads a playlist file into songs; name = file name without extension.
bool importFile(const std::string &path, std::string &name, std::vector<ytm::Item> &items);

} // namespace m3u
