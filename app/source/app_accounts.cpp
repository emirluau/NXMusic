// Spotify sign-in and Spotify playback (tracks matched to YouTube Music).
#include "app.hpp"
#include "views.hpp"
#include "ytm/http.hpp"
#include "json.hpp"
#include <algorithm>
#include <cstring>

using nlohmann::json;

namespace {

std::string trim(std::string s) {
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
    return s.substr(i);
}

} // namespace

// ------------------------------------------------------------------ Spotify

void App::reloadSpotify() {
    std::string id = cfg.spotifyClientId;
    auto ok = std::make_shared<bool>(false);
    auto user = std::make_shared<std::string>();
    async([this, id, ok, user] {
              sp.setClientId(id);
              *ok = !id.empty() && sp.load();
              *user = sp.user();
          },
          [this, ok, user] {
              spotifyLoggedIn = *ok;
              spotifyUser = *user;
              refreshSpotifyViews();
              // Home may have loaded YouTube before the Spotify session was ready.
              if (*ok && cfg.homeSource == "spotify") refreshHome();
              if (*ok) exportOverlayLibrary();   // Spotify playlists for the overlay
          });
}

void App::spotifyMenu() {
    std::vector<MenuOption> o;
    o.push_back({T("spotify.set_client_id"), [this] {
        std::string id = trim(keyboard(T("spotify.client_id_prompt"), cfg.spotifyClientId));
        if (id.empty() || id == cfg.spotifyClientId) return;
        cfg.spotifyClientId = id;
        saveConfig();
        reloadSpotify();
        toast(T("toast.done"));
    }});
    if (!spotifyLoggedIn) {
        o.push_back({T("spotify.login_phone"), [this] { spotifyLoginPhone(); }});
        o.push_back({T("spotify.login_console"), [this] { spotifyLoginConsole(); }});
    } else {
        o.push_back({T("spotify.logout"), [this] {
            async([this] { sp.logout(); },
                  [this] {
                      spotifyLoggedIn = false;
                      spotifyUser.clear();
                      refreshSpotifyViews();
                      toast(T("login.signed_out"));
                  });
        }});
    }
    o.push_back({T("dialog.cancel"), nullptr});
    menu("Spotify", o);
}

void App::spotifyLoginPhone() {
    if (cfg.spotifyClientId.empty()) { toast(T("spotify.need_client_id")); return; }
    push(makeSpotifyPhoneView());
}

void App::spotifyLoginConsole() {
    if (cfg.spotifyClientId.empty()) { toast(T("spotify.need_client_id")); return; }
    // The web browser applet is only available to full applications
    // (title takeover), not to the album applet.
    if (appletGetAppletType() != AppletType_Application) { toast(T("spotify.need_app_mode") + " " + T("spotify.try_phone")); return; }

    spotify::Pkce pk = spotify::makePkce();
    std::string url = spotify::authorizeUrl(cfg.spotifyClientId, spotify::kConsoleRedirect, pk);
    WebCommonConfig wc;
    WebCommonReply reply{};
    // The applet closes as soon as it navigates to the callback URL, so
    // nothing has to listen on 127.0.0.1:8888.
    Result rc = webPageCreate(&wc, url.c_str());
    if (R_SUCCEEDED(rc)) rc = webConfigSetCallbackUrl(&wc, spotify::kConsoleRedirect);
    if (R_SUCCEEDED(rc)) rc = webConfigShow(&wc, &reply);
    if (R_FAILED(rc)) {
        char buf[32];
        snprintf(buf, sizeof(buf), " (0x%x)", rc);
        toast(T("spotify.web_failed") + buf + " - " + T("spotify.try_phone"));
        return;
    }
    char last[4096] = {0};
    size_t len = 0;
    if (R_FAILED(webReplyGetLastUrl(&reply, last, sizeof(last), &len)) ||
        strncmp(last, spotify::kConsoleRedirect, strlen(spotify::kConsoleRedirect)) != 0) {
        toast(T("spotify.cancelled"));
        return;
    }
    std::string back = last;
    if (spotify::queryParam(back, "state") != pk.state) { toast(T("spotify.login_failed")); return; }
    std::string code = spotify::queryParam(back, "code");
    if (code.empty()) { toast(T("spotify.login_failed") + ": " + spotify::queryParam(back, "error")); return; }
    spotifyExchange(code, pk.verifier, spotify::kConsoleRedirect);
}

void App::spotifyExchange(const std::string &code, const std::string &verifier, const std::string &redirect) {
    auto err = std::make_shared<std::string>();
    auto user = std::make_shared<std::string>();
    toast(T("status.loading"));
    async([this, code, verifier, redirect, err, user] {
              if (sp.exchangeCode(code, verifier, redirect, *err)) *user = sp.user();
          },
          [this, err, user] {
              if (!err->empty()) { toast(T("spotify.login_failed") + ": " + *err); return; }
              spotifyLoggedIn = true;
              spotifyUser = *user;
              toast(i18n::trf("spotify.welcome", user->empty() ? std::string("Spotify") : *user));
              refreshSpotifyViews();
          });
}

// ------------------------------------------------------------------ Spotify playback

void App::playSpotify(const std::vector<ytm::Item> &items, int start, bool shuffle) {
    if (!ensureService()) { toast(T("toast.service_missing")); return; }
    std::vector<ytm::Item> order;
    int n = (int)items.size();
    if (n == 0) return;
    start = std::clamp(start, 0, n - 1);
    if (shuffle) {
        order = items;
        for (int i = n - 1; i > 0; i--) std::swap(order[i], order[randomGet64() % (u64)(i + 1)]);
    } else {
        // Selected track first, then the rest of the list, then wrap around.
        for (int i = start; i < n; i++) order.push_back(items[i]);
        for (int i = 0; i < start; i++) order.push_back(items[i]);
    }
    order.erase(std::remove_if(order.begin(), order.end(), [](const ytm::Item &i) { return !i.playable(); }), order.end());
    if (order.size() > YTM_QUEUE_MAX) order.resize(YTM_QUEUE_MAX);
    if (order.empty()) { toast(T("toast.nothing_to_play")); return; }

    unsigned gen = ++m_spotifyGen;
    auto list = std::make_shared<std::vector<ytm::Item>>(std::move(order));
    auto first = std::make_shared<size_t>(SIZE_MAX);
    toast(T("spotify.matching"));
    async([this, list, first] {
              for (size_t i = 0; i < list->size() && i < 8; i++) {
                  ytm::Item &it = (*list)[i];
                  if (it.needsMatch()) matcher.match(yt, it);
                  if (!it.needsMatch()) { *first = i; return; }
              }
          },
          [this, gen, list, first] {
              if (gen != m_spotifyGen) return;
              if (*first == SIZE_MAX) { toast(T("spotify.no_match")); return; }
              queueTracks({(*list)[*first]}, 0, false);
              spotifyAppend(gen, list, *first + 1);
          });
}

void App::spotifyAppend(unsigned gen, std::shared_ptr<std::vector<ytm::Item>> list, size_t pos) {
    if (pos >= list->size()) {
        async([this] { matcher.flush(); });
        return;
    }
    size_t end = std::min(pos + 4, list->size());
    async([this, gen, list, pos, end] {
              if (gen != m_spotifyGen) return;
              for (size_t i = pos; i < end; i++)
                  if ((*list)[i].needsMatch()) matcher.match(yt, (*list)[i]);
          },
          [this, gen, list, pos, end] {
              if (gen != m_spotifyGen) { async([this] { matcher.flush(); }); return; }
              std::vector<YtmTrack> t;
              for (size_t i = pos; i < end; i++)
                  if (!(*list)[i].needsMatch()) t.push_back((*list)[i].toTrack());
              if (!t.empty()) ytmcAppendQueue(t.data(), (u32)t.size());
              spotifyAppend(gen, list, end);
          });
}
