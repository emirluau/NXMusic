// Playlist editor (pencil button on a playlist from the SD card): name,
// description, cover and song order. Every change is saved straight away.
#include "app.hpp"
#include "views.hpp"
#include "i18n.hpp"
#include <algorithm>

namespace {

constexpr int kFieldH = 74, kCoverH = 150, kSongH = 62, kGap = 18;   // gap > focus ring (6 px) so rings never overlap

class PlaylistEditView : public View {
public:
    explicit PlaylistEditView(std::string id) : m_id(std::move(id)) {}

    std::string title() override { return T("pledit.title"); }

    void onShow(App &) override {
        if (!m_loaded) { m_loaded = ytm::loadLocalPlaylist(m_id, m_pl); }
    }

    std::vector<std::pair<std::string, std::string>> hints() override {
        if (m_moving >= 0) return {{GLYPH_DPAD, T("queue.move_hint")}, {GLYPH_A, T("queue.done")}};
        if (m_sel >= kFixed)
            return {{GLYPH_Y, T("pledit.use_cover")}, {GLYPH_X, T("pledit.remove")}, {GLYPH_A, T("pledit.move")}, {GLYPH_B, T("hint.back")}};
        if (m_sel == 2) return {{GLYPH_DPAD, T("pledit.change")}, {GLYPH_B, T("hint.back")}};
        return {{GLYPH_A, T("pledit.edit")}, {GLYPH_B, T("hint.back")}};
    }

    bool handleInput(App &app, const Input &in) override {
        int n = rowCount();
        if (m_moving >= 0) {   // carry a song with up/down, drop with A/B
            int d = in.repeat(HidNpadButton_AnyUp) ? -1 : in.repeat(HidNpadButton_AnyDown) ? 1 : 0;
            int s = m_moving;
            if (d && s + d >= 0 && s + d < (int)m_pl.items.size()) {
                std::swap(m_pl.items[s], m_pl.items[s + d]);
                m_moving += d;
                m_sel = kFixed + m_moving;
            }
            if (in.pressed(HidNpadButton_A) || in.pressed(HidNpadButton_B)) { m_moving = -1; save(app); }
            return true;
        }
        if (in.pressed(HidNpadButton_B)) {
            app.pop();
            if (auto v = app.top()) v->refresh(app);
            return true;
        }
        if (in.repeat(HidNpadButton_AnyUp) && m_sel > 0) m_sel--;
        if (in.repeat(HidNpadButton_AnyDown) && m_sel + 1 < n) m_sel++;
        if (m_sel == 2) {
            int d = in.repeat(HidNpadButton_AnyLeft) ? -1 : in.repeat(HidNpadButton_AnyRight) || in.pressed(HidNpadButton_A) ? 1 : 0;
            if (d) cycleCover(app, d);
            return true;
        }
        if (in.pressed(HidNpadButton_A)) activate(app);
        if (m_sel >= kFixed) {
            int i = m_sel - kFixed;
            if (in.pressed(HidNpadButton_X) && i < (int)m_pl.items.size()) {
                m_pl.items.erase(m_pl.items.begin() + i);
                m_sel = std::min(m_sel, rowCount() - 1);
                save(app);
                app.toast(T("toast.deleted"));
            }
            if (in.pressed(HidNpadButton_Y) && i < (int)m_pl.items.size() && !m_pl.items[i].thumb.empty()) {
                m_pl.cover = m_pl.items[i].thumb;
                save(app);
                app.toast(T("pledit.cover_set"));
            }
        }
        return true;
    }

    bool scrollBy(App &, int, int, int, int dy) override {
        m_scroll = std::max(0, m_scroll - dy);
        return true;
    }

    void draw(App &app, int top) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        if (!m_loaded) { g.text(T("toast.failed"), kContentX + 24, top + 30, 20, th.textDim); return; }
        int x = kContentX + 16, w = kContentW - 32;
        // Keep the selection on screen.
        int selY = rowY(m_sel), selH = rowH(m_sel), viewH = kContentBottom - top - 16;
        if (selY - m_scroll < 0) m_scroll = selY;
        if (selY + selH - m_scroll > viewH) m_scroll = selY + selH - viewH;
        SDL_Rect clip{(int)((x - 10) * g.scale()), (int)(top * g.scale()), (int)((w + 20) * g.scale()), (int)((kContentBottom - top) * g.scale())};
        g.clip(&clip);
        SDL_Rect focusRect{0, 0, 0, 0};
        for (int r = 0; r < rowCount(); r++) {
            int y = top + 12 + rowY(r) - m_scroll, h = rowH(r);
            if (y + h < top || y > kContentBottom) continue;
            bool f = r == m_sel;
            g.rrect(x, y, w, h, 12, f ? th.surfaceHi : th.surface);
            if (r == 0) field(app, x, y, w, T("pledit.name"), m_pl.name);
            else if (r == 1) field(app, x, y, w, T("pledit.description"), m_pl.description.empty() ? T("pledit.none") : m_pl.description);
            else if (r == 2) {
                g.image(app.playlistCover(m_id), x + 16, y + 15, 120, 120, th.chip);
                g.text(T("pledit.cover"), x + 156, y + 40, 20, th.text);
                g.text(m_pl.cover.empty() ? T("pledit.cover_auto") : T("pledit.cover_song"), x + 156, y + 72, 16, th.textDim, w - 220);
                g.text("\xE2\x97\x80  \xE2\x96\xB6", x + w - 20, y + 62, 18, f ? th.accent : th.textFaint, 0, Align::Right);
            } else {
                int i = r - kFixed;
                const auto &it = m_pl.items[i];
                bool moving = i == m_moving;
                g.text(std::to_string(i + 1), x + 34, y + 20, 17, th.textFaint, 0, Align::Center);
                g.image(it.thumb, x + 62, y + 7, 48, 48, th.chip);
                g.text(it.title, x + 126, y + 9, 18, moving ? th.accent : th.text, w - 200);
                g.text(it.artist.empty() ? it.subtitle : it.artist, x + 126, y + 34, 15, th.textDim, w - 200);
                if (moving) g.text("\xE2\x86\x95", x + w - 20, y + 18, 22, th.accent, 0, Align::Right);
            }
            if (f) focusRect = SDL_Rect{x, y, w, h};
            int rr = r;
            app.hit(x, y, w, h, [this, &app, rr] {
                if (m_sel == rr) { if (rr == 2) cycleCover(app, 1); else activate(app); }
                m_sel = rr;
            });
            if (r == kFixed - 1 && !m_pl.items.empty())
                g.text(T("pledit.songs"), x + 4, y + h + 12, 18, th.textDim);
        }
        if (focusRect.w) app.drawFocus(focusRect.x, focusRect.y, focusRect.w, focusRect.h, 12);   // on top of every row
        g.clip(nullptr);
    }

private:
    static constexpr int kFixed = 3;   // name, description, cover
    std::string m_id;
    ytm::LocalPlaylist m_pl;
    bool m_loaded = false;
    int m_sel = 0, m_moving = -1, m_scroll = 0;

    int rowCount() const { return kFixed + (int)m_pl.items.size(); }
    int rowH(int r) const { return r < 2 ? kFieldH : r == 2 ? kCoverH : kSongH; }
    int rowY(int r) const {
        int y = 0;
        for (int i = 0; i < r; i++) y += rowH(i) + (i == kFixed - 1 ? 50 : kGap);
        return y;
    }

    void field(App &app, int x, int y, int w, const std::string &label, const std::string &value) {
        app.gfx.text(label, x + 20, y + 12, 16, app.th.textDim, w - 40);
        app.gfx.text(value, x + 20, y + 36, 21, app.th.text, w - 80);
        app.gfx.icon(Gfx::Icon::Pencil, x + w - 44, y + 25, 24, app.th.textFaint);
    }

    void activate(App &app) {
        if (m_sel == 0) {
            std::string n = app.keyboard(T("pledit.name"), m_pl.name);
            if (!n.empty() && n != m_pl.name) { m_pl.name = n; save(app); }
        } else if (m_sel == 1) {
            std::string d = app.keyboard(T("pledit.description"), m_pl.description);
            if (d != m_pl.description) { m_pl.description = d; save(app); }
        } else if (m_sel >= kFixed) {
            m_moving = m_sel - kFixed;
        }
    }

    // Cover choices: automatic collage, then each song's cover.
    void cycleCover(App &app, int d) {
        std::vector<std::string> c = {""};
        for (auto &it : m_pl.items)
            if (!it.thumb.empty() && std::find(c.begin(), c.end(), it.thumb) == c.end()) c.push_back(it.thumb);
        int i = 0;
        for (int k = 0; k < (int)c.size(); k++) if (c[k] == m_pl.cover) i = k;
        i = (i + d + (int)c.size()) % (int)c.size();
        m_pl.cover = c[i];
        save(app);
    }

    void save(App &app) {
        if (!ytm::saveLocalPlaylist(m_pl)) { app.toast(T("toast.failed")); return; }
        app.localPlaylistsChanged();
    }
};

} // namespace

ViewPtr makePlaylistEditView(const std::string &id) { return std::make_shared<PlaylistEditView>(id); }
