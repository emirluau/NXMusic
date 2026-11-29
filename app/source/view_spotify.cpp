#include "ytm/playlists.hpp"
#include "i18n.hpp"
// Spotify section: your playlists / liked songs (played via YouTube Music),
#include "views.hpp"

namespace {

class SpotifyView : public PageView {
public:
    SpotifyView()
        : PageView(T("nav.spotify"), [](App &app, int) {
              ytm::Page p;
              if (!app.sp.loggedIn()) return p;     // the sign-in panel is drawn instead
              p = app.sp.library();
              for (auto &s : p.shelves)
                  for (auto &i : s.items)
                      if (i.browseId == std::string(spotify::kBrowsePrefix) + spotify::kLikedId) i.title = T("spotify.liked");
              p.title.clear();
              return p;
          }) {
        emptyText = T("spotify.empty");
    }

    std::string subtitle() override { return spotifyUser(); }
    std::string statusText() override { return m_app && !m_app->spotifyLoggedIn ? "" : PageView::statusText(); }

    void onShow(App &app) override { m_app = &app; PageView::onShow(app); }

    bool handleInput(App &app, const Input &in) override {
        if (!app.spotifyLoggedIn) {
            if (in.pressed(HidNpadButton_A)) { app.spotifyMenu(); return true; }
            return false;
        }
        return PageView::handleInput(app, in);
    }

    std::vector<std::pair<std::string, std::string>> hints() override {
        if (m_app && !m_app->spotifyLoggedIn) return {{GLYPH_A, T("spotify.login")}};
        return PageView::hints();
    }

    void draw(App &app, int top) override {
        if (app.spotifyLoggedIn) { PageView::draw(app, top); return; }
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int cx = kContentX + kContentW / 2, y = top + 40;
        g.icon(Gfx::Icon::Playlist, cx - 36, y, 72, th.accent);
        y += 100;
        g.text(T("spotify.connect_title"), cx, y, 30, th.text, kContentW - 40, Align::Center);
        y += 50;
        bool noId = app.cfg.spotifyClientId.empty();
        g.text(T(noId ? "spotify.connect_need_id" : "spotify.connect_body"), cx, y, 18, th.textDim, kContentW - 80, Align::Center);
        y += 40;
        g.text(T("spotify.connect_note"), cx, y, 16, th.textFaint, kContentW - 80, Align::Center);
        y += 60;
        std::string label = T("spotify.login");
        int w = g.measure(label, 22) + 60;
        g.rrect(cx - w / 2, y, w, 52, 26, th.accent);
        g.text(label, cx, y + 13, 22, th.accentText, 0, Align::Center);
        app.drawFocus(cx - w / 2, y, w, 52, 26);
        app.hit(cx - w / 2, y, w, 52, [&app] { app.spotifyMenu(); });
    }

private:
    std::string spotifyUser() { return m_app ? m_app->spotifyUser : ""; }
    App *m_app = nullptr;
};

} // namespace

ViewPtr makeSpotifyView() { return std::make_shared<SpotifyView>(); }

// Playlist on the SD card. Songs carry "lp:<id>#<index>" in params so the
// item menu can remove them.
ViewPtr makeLocalPlaylistView(const std::string &title, const std::string &id) {
    auto v = std::make_shared<PageView>(title, [id, title](App &app, int) {
        ytm::Page p;
        ytm::LocalPlaylist pl;
        if (!ytm::loadLocalPlaylist(id, pl)) { p.error = T("toast.failed"); return p; }
        p.title = pl.name.empty() ? title : pl.name;
        p.subtitle = pl.description.empty() ? T("playlist.local") : pl.description;
        p.thumb = app.playlistCover(id);
        ytm::Shelf sh;
        sh.layout = ytm::ShelfLayout::List;
        for (size_t i = 0; i < pl.items.size(); i++) {
            ytm::Item it = pl.items[i];
            it.params = "lp:" + id + "#" + std::to_string(i);
            sh.items.push_back(std::move(it));
        }
        if (sh.items.empty()) p.error = T("playlist.empty");
        else p.shelves.push_back(std::move(sh));
        return p;
    }, std::vector<std::string>{}, true);
    v->localLoader = true;
    v->onEdit = [id](App &app) { app.push(makePlaylistEditView(id)); };
    return v;
}

ViewPtr makeSpotifyPlaylistView(const std::string &title, const std::string &id) {
    return std::make_shared<PageView>(title, [id, title](App &app, int) { return app.sp.tracks(id, title); },
                                      std::vector<std::string>{}, true);
}

