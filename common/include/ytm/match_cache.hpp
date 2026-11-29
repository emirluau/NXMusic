// Spotify track -> YouTube Music videoId matches, shared by the app and the
// service (sdmc:/config/nxmusic/spotify_matches.json). "" = no match found.
#pragma once
#include <map>
#include <string>

namespace ytm {

constexpr const char *kMatchCacheFile = "sdmc:/config/nxmusic/spotify_matches.json";
constexpr const char *kSpotifyPathPrefix = "spotify:";   // YtmTrack.path of an unmatched Spotify song

// Reads the whole cache file into `out` (adds to what is there).
void readMatchCache(std::map<std::string, std::string> &out);
// Merges `entries` into the file (entries win) and writes it back.
bool writeMatchCache(const std::map<std::string, std::string> &entries);
// Single lookup / store (reads or rewrites the file).
bool lookupMatch(const std::string &spotifyId, std::string &videoId);
void storeMatch(const std::string &spotifyId, const std::string &videoId);

} // namespace ytm
