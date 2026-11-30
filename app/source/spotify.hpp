// Spotify Web API client (Authorization Code + PKCE, no client secret) and a
// matcher that maps Spotify tracks to YouTube Music videoIds.
//
// Spotify only streams through its own SDKs, so NXMusic reads your playlists
// and liked songs from Spotify and plays the matching YouTube Music songs.
#pragma once
#include <string>
#include <map>
#include <mutex>
#include <atomic>
#include <cstdint>
#include "ytm/innertube.hpp"

namespace spotify {

constexpr const char *kTokenFile       = "sdmc:/config/nxmusic/spotify.json";
// Register BOTH of these as Redirect URIs in your Spotify app dashboard.
constexpr const char *kConsoleRedirect = "http://127.0.0.1:8888/callback";
constexpr const char *kScopes          = "playlist-read-private playlist-read-collaborative user-library-read user-read-recently-played user-top-read";
constexpr const char *kLikedId         = "liked";

struct Pkce { std::string verifier, challenge, state; };
Pkce makePkce();
std::string authorizeUrl(const std::string &clientId, const std::string &redirect, const Pkce &p);
// Value of `name` in the query string of `url` (percent-decoded).
std::string queryParam(const std::string &url, const std::string &name);

// Item.browseId prefix used for Spotify collections.
constexpr const char *kBrowsePrefix = "spotify:";
inline bool isSpotifyBrowse(const std::string &browseId) { return browseId.rfind(kBrowsePrefix, 0) == 0; }

class Client {
public:
    void setClientId(const std::string &id) { m_clientId = id; }
    const std::string &clientId() const { return m_clientId; }

    bool load();
    bool save() const;
    void logout();
    bool loggedIn() const { return !m_refresh.empty(); }
    const std::string &user() const { return m_user; }

    // Redeems an authorization code (with the PKCE verifier that produced
    // its challenge) and stores the tokens.
    bool exchangeCode(const std::string &code, const std::string &verifier, const std::string &redirect, std::string &err);

    // Library: "Liked songs" + your playlists, as cards.
    ytm::Page library();
    // Home feed: recently played, top tracks and your playlists.
    ytm::Page home(const std::string &recentTitle, const std::string &topTitle, const std::string &playlistsTitle);
    // Track search, as one shelf (empty when signed out or on error).
    ytm::Shelf searchTracks(const std::string &query, const std::string &title);
    // Tracks of a playlist id, or kLikedId. Items carry spotifyId and need
    // matching (see Matcher) before they can be played.
    ytm::Page tracks(const std::string &id, const std::string &title = "");

private:
    bool ensureToken(std::string &err);
    bool tokenRequest(const std::string &form, std::string &err);
    // GET an API path (or absolute "next" URL) and parse the JSON body.
    bool api(const std::string &pathOrUrl, std::string &body, std::string &err);
    void fetchUser();

    std::string m_clientId, m_access, m_refresh, m_user;
    int64_t     m_expires = 0;   // unix time
    std::atomic<int64_t> m_cooldown{0};   // after HTTP 429: no requests until this unix time
};

// Finds the YouTube Music song for a Spotify track (title + artist search,
// duration check) and caches the result on the SD card.
class Matcher {
public:
    // Fills videoId on success. Thread-safe; does network I/O when not cached.
    bool match(ytm::InnerTube &yt, ytm::Item &item);
    // Fills videoId from the cache only (no network). False if unknown.
    bool cached(ytm::Item &item);
    void flush();

private:
    void loadCache();
    std::mutex m_mtx;
    bool m_loaded = false, m_dirty = false;
    std::map<std::string, std::string> m_cache;   // spotifyId -> videoId ("" = no match)
};

// Scoring helper, exposed for tests. Higher is better.
int matchScore(const ytm::Item &spotifyTrack, const ytm::Item &candidate);

} // namespace spotify
