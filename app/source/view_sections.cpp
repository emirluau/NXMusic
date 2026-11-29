// Section root views built on PageView.
#include "views.hpp"
#include <ctime>

namespace {

ytm::Page loginRequired() {
    ytm::Page p;
    p.error = T("error.login_required");
    return p;
}

class HomeView : public PageView {
public:
    HomeView()
        : PageView(T("nav.home"), [](App &app, int chip) {
              if (app.cfg.homeSource == "spotify" && app.spotifyLoggedIn) {
                  ytm::Page p = app.sp.home(T("home.recent"), T("home.top_tracks"), T("home.your_playlists"));
                  for (auto &s : p.shelves)
                      for (auto &i : s.items)
                          if (i.browseId == std::string(spotify::kBrowsePrefix) + spotify::kLikedId) i.title = T("spotify.liked");
                  return p;
              }
              (void)chip;
              return app.yt.home();
          }) { tilesFirstShelf = true; }

    // No connection: show it instead of an error, offer downloads / SD card
    // music, and reload by itself once the console is back online.
    void draw(App &app, int top) override {
        tilesFirstShelf = app.cfg.homeSource != "spotify" || !app.spotifyLoggedIn;
        if (app.online && !m_wasOnline && m_loaded && (m_rows.empty() || !m_page.ok())) refresh(app);
        m_wasOnline = app.online;
        if (app.online) { PageView::draw(app, top); return; }
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int cx = kContentX + kContentW / 2, cy = top + (kContentBottom - top) / 2 - 70;
        g.icon(Gfx::Icon::Wifi, cx - 40, cy - 40, 80, th.textFaint);
        // strike-through
        SDL_Renderer *r = g.renderer();
        SDL_SetRenderDrawColor(r, th.accent.r, th.accent.g, th.accent.b, 255);
        for (int k = -3; k <= 3; k++) SDL_RenderDrawLine(r, cx - 44 + k, cy - 44, cx + 44 + k, cy + 44);
        g.text(T("home.no_connection"), cx, cy + 60, 28, th.text, kContentW - 40, Align::Center);
        g.text(T("home.no_connection_sub"), cx, cy + 102, 18, th.textDim, kContentW - 60, Align::Center);
        const std::string btn[2] = {T("offline.downloads"), T("offline.sdcard")};
        int bw = 260, gap = 24, bx = cx - bw - gap / 2, by = cy + 150;
        for (int i = 0; i < 2; i++) {
            int x = bx + i * (bw + gap);
            g.rrect(x, by, bw, 52, 26, i == m_offSel ? th.accent : th.chip);
            g.text(btn[i], x + bw / 2, by + 13, 20, i == m_offSel ? th.accentText : th.chipText, bw - 20, Align::Center);
            if (i == m_offSel && app.focusInContent()) app.drawFocus(x, by, bw, 52, 26);
            int idx = i;
            app.hit(x, by, bw, 52, [&app, idx] { app.openOffline(idx); });
        }
    }

    bool handleInput(App &app, const Input &in) override {
        if (app.online) return PageView::handleInput(app, in);
        if (in.repeat(HidNpadButton_AnyLeft) && m_offSel > 0) { m_offSel--; return true; }
        if (in.repeat(HidNpadButton_AnyRight) && m_offSel < 1) { m_offSel++; return true; }
        if (in.pressed(HidNpadButton_A)) { app.openOffline(m_offSel); return true; }
        return false;
    }

    std::vector<std::string> chips() override { return m_wasOnline ? PageView::chips() : std::vector<std::string>{}; }

    std::string title() override {
        time_t t = time(nullptr);
        struct tm lt;
        localtime_r(&t, &lt);
        return T(lt.tm_hour < 5 ? "home.evening" : lt.tm_hour < 12 ? "home.morning" : lt.tm_hour < 18 ? "home.afternoon" : "home.evening");
    }

private:
    bool m_wasOnline = true;
    int  m_offSel = 0;
};

class SearchView : public PageView {
public:
    SearchView() : SearchView(std::make_shared<std::string>()) {}
    explicit SearchView(std::shared_ptr<std::string> query)
        : PageView(T("nav.search"),
                   [q = query](App &app, int chip) {
                       if (q->empty()) return ytm::Page{};
                       static const char *filters[] = {"", ytm::InnerTube::kFilterSongs, ytm::InnerTube::kFilterVideos,
                                                       ytm::InnerTube::kFilterAlbums, ytm::InnerTube::kFilterArtists,
                                                       ytm::InnerTube::kFilterPlaylists, ytm::InnerTube::kFilterPodcasts,
                                                       ytm::InnerTube::kFilterEpisodes};
                       ytm::Page p = app.yt.search(*q, filters[chip < 8 ? chip : 0]);
                       // "All": Spotify matches too, when signed in.
                       if (chip == 0 && app.spotifyLoggedIn) {
                           ytm::Shelf sh = app.sp.searchTracks(*q, T("search.spotify"));
                           if (!sh.items.empty()) {
                               size_t at = p.shelves.empty() ? 0 : 1;
                               p.shelves.insert(p.shelves.begin() + at, std::move(sh));
                               p.error.clear();
                           }
                       }
                       return p;
                   },
                   {T("search.all"), T("search.songs"), T("search.videos"), T("search.albums"), T("search.artists"), T("search.playlists"),
                    T("search.podcasts"), T("search.episodes")}),
          m_query(std::move(query)) {
        radioOnPlay = true;
        emptyText = T("search.prompt");
        onSearch = [this](App &app) {
            std::string q = app.keyboard(T("search.keyboard"), *m_query);
            if (q.empty()) return;
            *m_query = q;
            refresh(app);
        };
    }
    std::string title() override { return m_query->empty() ? T("nav.search") : "\xE2\x80\x9C" + *m_query + "\xE2\x80\x9D"; }
    void onShow(App &app) override {
        if (m_query->empty() && !m_prompted) { m_prompted = true; onSearch(app); }
    }

private:
    std::shared_ptr<std::string> m_query;
    bool m_prompted = false;
};

class LibraryView : public PageView {
public:
    LibraryView()
        : PageView(T("nav.library"),
                   [](App &app, int chip) {
                       // Playlists tab: the console's own playlists come first.
                       ytm::Shelf own;
                       own.title = T("library.own_playlists");
                       own.layout = ytm::ShelfLayout::Grid;
                       if (chip == 0)
                           for (auto &pl : ytm::listLocalPlaylists()) {
                               ytm::Item it;
                               it.type = ytm::ItemType::Playlist;
                               it.title = pl.name;
                               it.subtitle = T("playlist.local");
                               it.browseId = "lp:" + pl.id;
                               it.thumb = app.playlistCover(pl.id);
                               own.items.push_back(it);
                           }
                       if (!app.loggedIn) {
                           if (own.items.empty()) return loginRequired();
                           ytm::Page p;
                           p.shelves.push_back(own);
                           return p;
                       }
                       static const char *ids[] = {"FEmusic_liked_playlists", "FEmusic_liked_videos", "FEmusic_liked_albums",
                                                   "FEmusic_library_corpus_track_artists", "FEmusic_history",
                                                   "FEmusic_library_non_music_audio_list"};
                       ytm::Page p = app.yt.browse(ids[chip < 6 ? chip : 0]);
                       if (!own.items.empty() && p.ok()) p.shelves.insert(p.shelves.begin(), own);
                       return p;
                   },
                   {T("library.playlists"), T("library.songs"), T("library.albums"), T("library.artists"), T("library.history"),
                    T("library.podcasts")}) {}
};

class OfflineView : public PageView {
public:
    OfflineView()
        : PageView(T("nav.offline"),
                   [](App &app, int chip) {
                       ytm::Page p;
                       if (chip == 0) {
                           ytm::Shelf active;
                           active.title = T("offline.in_progress");
                           for (auto &j : app.dl.jobs()) {
                               if (j.state == 2) continue;
                               ytm::Item it = j.item;
                               char pct[32];
                               snprintf(pct, sizeof(pct), "%d%%", (int)(j.progress * 100));
                               it.subtitle = j.state == 3 ? T("offline.failed") + ": " + j.error
                                           : j.state == 0 ? T("offline.queued") : std::string(pct);
                               it.durationMs = 0;
                               active.items.push_back(it);
                           }
                           if (!active.items.empty()) p.shelves.push_back(active);
                           ytm::Shelf done;
                           done.title = T("offline.downloaded");
                           done.items = DownloadManager::list();
                           if (!done.items.empty()) p.shelves.push_back(done);
                       } else {
                           ytm::Shelf files;
                           files.title = T("local.songs");
                           files.items = DownloadManager::scanMusicFolder();
                           if (!files.items.empty()) {
                               // SD card: Folders / Artists / Albums first, then every song.
                               ytm::Shelf browse;
                               browse.title = T("local.browse");
                               browse.layout = ytm::ShelfLayout::Carousel;
                               const char *kinds[] = {"folder", "artist", "album"};
                               const char *names[] = {"local.folders", "local.artists", "local.albums"};
                               for (int k = 0; k < 3; k++) {
                                   auto groups = DownloadManager::musicGroups(kinds[k]);
                                   ytm::Item it;
                                   it.type = ytm::ItemType::Playlist;
                                   it.title = T(names[k]);
                                   it.subtitle = std::to_string(groups.size());
                                   it.thumb = groups.empty() ? "" : groups[0].thumb;
                                   it.browseId = std::string("nx:localcat:") + kinds[k];
                                   browse.items.push_back(it);
                               }
                               p.shelves.push_back(browse);
                               p.shelves.push_back(files);
                           }
                       }
                       return p;
                   },
                   {T("offline.downloads"), T("offline.sdcard")}) {
        autoRefresh = true;
        localLoader = true;      // SD card only: don't wait behind network jobs
        emptyText = T("offline.empty");
    }
};

} // namespace

ViewPtr makeHomeView() { return std::make_shared<HomeView>(); }
ViewPtr makeSearchView() { return std::make_shared<SearchView>(); }
ViewPtr makeLibraryView() { return std::make_shared<LibraryView>(); }
ViewPtr makeOfflineView() { return std::make_shared<OfflineView>(); }

ViewPtr makeLocalCategoryView(const std::string &title, const std::string &kind) {
    auto v = std::make_shared<PageView>(title, [kind](App &, int) {
        ytm::Page p;
        ytm::Shelf s;
        s.layout = ytm::ShelfLayout::Grid;
        s.items = DownloadManager::musicGroups(kind);
        if (!s.items.empty()) p.shelves.push_back(s);
        return p;
    });
    v->localLoader = true;
    v->emptyText = T("offline.empty");
    return v;
}

ViewPtr makeLocalGroupView(const std::string &title, const std::string &kind, const std::string &key) {
    auto v = std::make_shared<PageView>(title, [kind, key, title](App &, int) {
        ytm::Page p;
        p.title = title;
        ytm::Shelf s;
        s.items = DownloadManager::musicGroupSongs(kind, key);
        if (!s.items.empty()) { p.thumb = s.items[0].thumb; p.shelves.push_back(s); }
        return p;
    }, std::vector<std::string>{}, true);
    v->localLoader = true;
    return v;
}

ViewPtr makeBrowseView(const std::string &title, const std::string &browseId, const std::string &params) {
    return std::make_shared<PageView>(title, [browseId, params](App &app, int) { return app.yt.browse(browseId, params); },
                                      std::vector<std::string>{}, true);
}
