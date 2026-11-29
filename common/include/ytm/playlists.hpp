// Playlists kept on the SD card (sdmc:/config/nxmusic/playlists/<id>.json).
// Made in NXMusic ("local" playlists) or copied from Spotify for the overlay
// (ids starting with "sp_"). Read by the app, the service and (as a list) the
// overlay.
#pragma once
#include "ytm/innertube.hpp"
#include <string>
#include <vector>

namespace ytm {

constexpr const char *kPlaylistDir = "sdmc:/config/nxmusic/playlists";
constexpr const char *kLocalPlaylistPrefix = "local:";   // ytmcPlayPlaylist id prefix
constexpr const char *kFavoritesId = "favorites";        // liked songs (heart button)

struct LocalPlaylist {
    std::string id, name;
    std::string description;   // optional, shown under the title
    std::string cover;         // chosen cover (image URL / path); empty = automatic collage
    std::vector<Item> items;
};

std::vector<LocalPlaylist> listLocalPlaylists(bool includeSpotify = false);   // names only (items empty)
bool loadLocalPlaylist(const std::string &id, LocalPlaylist &out);
bool saveLocalPlaylist(const LocalPlaylist &pl);
bool deleteLocalPlaylist(const std::string &id);
std::string createLocalPlaylist(const std::string &name);   // returns the new id ("" on error)
bool addToLocalPlaylist(const std::string &id, const Item &item);
bool removeFromLocalPlaylist(const std::string &id, int index);

} // namespace ytm
