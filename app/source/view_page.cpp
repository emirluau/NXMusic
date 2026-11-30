#include "views.hpp"
#include <algorithm>
#include <cmath>

namespace {
constexpr int kCardW = 168, kCardGap = 14, kCardH = 236;
constexpr int kTileCols = 3, kTileH = 64, kTileGap = 12, kTileMax = 9;
const std::string kEditButton = "\x01edit";
constexpr int kTrackH = 66, kTitleH = 46, kHeaderH = 220;
constexpr int kGridCols = 5;
const char *kBullet = " \xE2\x80\xA2 ";

std::string typeLabel(ytm::ItemType t) {
    switch (t) {
    case ytm::ItemType::Album: return T("type.album");
    case ytm::ItemType::Playlist: return T("type.playlist");
    case ytm::ItemType::Artist: return T("type.artist");
    case ytm::ItemType::Radio: return T("type.radio");
    case ytm::ItemType::Podcast: return T("type.podcast");
    case ytm::ItemType::Video: return T("type.video");
    default: return "";
    }
}
}

PageView::PageView(std::string title, Loader loader, std::vector<std::string> fixedChips, bool showHeader)
    : m_title(std::move(title)), m_loader(std::move(loader)), m_fixedChips(std::move(fixedChips)), m_showHeader(showHeader) {}

std::string PageView::title() {
    if (m_showHeader && !m_page.title.empty()) return m_page.title;
    return m_title;
}

std::string PageView::subtitle() { return ""; }

std::string PageView::statusText() {
    if (m_loading) return T("status.loading");
    if (!m_page.ok()) return T("status.error") + ": " + m_page.error;
    if (m_loaded) return T("status.loaded");
    return "";
}

void PageView::onShow(App &app) {
    if (!m_loaded && !m_loading) load(app);
}

void PageView::refresh(App &app) { load(app); }

std::vector<std::string> PageView::chips() {
    if (!m_fixedChips.empty()) return m_fixedChips;
    std::vector<std::string> c;
    for (auto &ch : m_page.chips) c.push_back(ch.title);
    return c;
}

void PageView::selectChip(App &app, int idx) {
    auto c = chips();
    if (c.empty()) return;
    idx = (idx + (int)c.size()) % (int)c.size();
    if (m_fixedChips.empty()) {
        // Dynamic chips (home): reload with the chip's params, toggling off when re-selected.
        m_chip = idx;
        std::string params = m_page.chips[idx].selected ? "" : m_page.chips[idx].params;
        auto chipsCopy = m_page.chips;
        m_loading = true;
        unsigned gen = ++m_gen;
        std::weak_ptr<View> weak = shared_from_this();
        auto result = std::make_shared<ytm::Page>();
        app.async([&app, params, result] { *result = app.yt.home(params); },
                  [this, weak, gen, result, &app] {
                      if (weak.expired() || gen != m_gen) return;
                      m_loading = false; m_loaded = true;
                      m_page = std::move(*result);
                      buildRows();
                      (void)app;
                  });
        return;
    }
    m_chip = idx;
    load(app);
}

// Parental mode: drop songs marked explicit, videos and podcasts.
static void filterExplicit(const App &app, ytm::Page &p) {
    if (!app.cfg.hideExplicit) return;
    auto hidden = [](const ytm::Item &i) {
        return i.explicit_ || i.type == ytm::ItemType::Video || i.type == ytm::ItemType::Podcast || i.type == ytm::ItemType::Episode;
    };
    for (auto &sh : p.shelves) sh.items.erase(std::remove_if(sh.items.begin(), sh.items.end(), hidden), sh.items.end());
    p.shelves.erase(std::remove_if(p.shelves.begin(), p.shelves.end(), [](const ytm::Shelf &s) { return s.items.empty(); }), p.shelves.end());
}

void PageView::load(App &app) {
    m_loading = true;
    m_loadStart = nowMs();
    unsigned gen = ++m_gen;
    std::weak_ptr<View> weak = shared_from_this();
    auto result = std::make_shared<ytm::Page>();
    int chip = m_chip;
    Loader loader = m_loader;
    auto run = [&app, loader, chip, result] { *result = loader(app, chip); filterExplicit(app, *result); };
    auto done = [this, weak, gen, result] {
                  if (weak.expired() || gen != m_gen) return;
                  m_loading = false;
                  m_loaded = true;
                  // Keep the focus position across refreshes where possible.
                  int oldFocus = m_focus;
                  m_page = std::move(*result);
                  buildRows();
                  if (oldFocus >= 0 && oldFocus < (int)m_rows.size() && m_rows[oldFocus].focusable()) m_focus = oldFocus;
              };
    if (localLoader) app.asyncLocal(run, done);
    else app.async(run, done);
}

void PageView::loadMore(App &app) {
    if (m_loadingMore || m_page.continuation.empty()) return;
    m_loadingMore = true;
    unsigned gen = m_gen;
    std::string token = m_page.continuation;
    std::weak_ptr<View> weak = shared_from_this();
    auto result = std::make_shared<ytm::Page>();
    app.async([&app, token, result] { *result = app.yt.continuation(token); filterExplicit(app, *result); },
              [this, weak, gen, result] {
                  if (weak.expired() || gen != m_gen) return;
                  m_loadingMore = false;
                  m_page.continuation = result->continuation;
                  if (!result->ok()) { m_page.continuation.clear(); return; }
                  // Append list items to the last list shelf, other shelves as-is.
                  for (auto &s : result->shelves) {
                      if (s.layout == ytm::ShelfLayout::List && !m_page.shelves.empty() &&
                          m_page.shelves.back().layout == ytm::ShelfLayout::List && s.title.empty()) {
                          auto &dst = m_page.shelves.back().items;
                          dst.insert(dst.end(), s.items.begin(), s.items.end());
                      } else if (s.layout == ytm::ShelfLayout::Grid && !m_page.shelves.empty() &&
                                 m_page.shelves.back().layout == ytm::ShelfLayout::Grid) {
                          auto &dst = m_page.shelves.back().items;
                          dst.insert(dst.end(), s.items.begin(), s.items.end());
                      } else {
                          m_page.shelves.push_back(std::move(s));
                      }
                  }
                  int f = m_focus;
                  buildRows();
                  if (f >= 0 && f < (int)m_rows.size()) m_focus = f;
              });
}

void PageView::buildRows() {
    m_rows.clear();
    if (m_showHeader && !m_page.title.empty()) {
        Row r{Row::Header};
        r.h = kHeaderH;
        m_rows.push_back(r);
    }
    for (int s = 0; s < (int)m_page.shelves.size(); s++) {
        const auto &sh = m_page.shelves[s];
        if (s == 0 && tilesFirstShelf && !sh.items.empty()) {
            int n = std::min(kTileMax, (int)sh.items.size());
            for (int i = 0; i < n; i += kTileCols) {
                Row r{Row::Tiles}; r.shelf = s; r.first = i; r.count = std::min(kTileCols, n - i); r.h = kTileH + kTileGap;
                m_rows.push_back(r);
            }
            Row gap{Row::Message}; gap.h = 12; gap.shelf = -2; m_rows.push_back(gap);
            continue;
        }
        if (!sh.title.empty()) { Row t{Row::Title}; t.shelf = s; t.h = kTitleH; m_rows.push_back(t); }
        if (sh.layout == ytm::ShelfLayout::Carousel) {
            Row r{Row::Cards}; r.shelf = s; r.first = 0; r.count = (int)sh.items.size(); r.h = kCardH + 16;
            m_rows.push_back(r);
        } else if (sh.layout == ytm::ShelfLayout::Grid) {
            for (int i = 0; i < (int)sh.items.size(); i += kGridCols) {
                Row r{Row::Cards}; r.shelf = s; r.first = i; r.count = std::min(kGridCols, (int)sh.items.size() - i); r.h = kCardH + 16;
                m_rows.push_back(r);
            }
        } else {
            for (int i = 0; i < (int)sh.items.size(); i++) {
                Row r{Row::Track}; r.shelf = s; r.first = i; r.count = 1; r.h = kTrackH;
                m_rows.push_back(r);
            }
        }
    }
    if (m_rows.empty() || (m_rows.size() == 1 && m_rows[0].kind == Row::Header)) {
        m_rows.erase(std::remove_if(m_rows.begin(), m_rows.end(), [](const Row &r) { return r.kind == Row::Message; }), m_rows.end());
        Row r{Row::Message}; r.h = 200; m_rows.push_back(r);
    }
    m_focus = -1;
    for (int i = 0; i < (int)m_rows.size(); i++) if (m_rows[i].focusable()) { m_focus = i; break; }
    m_scroll = m_scrollTarget = 0;
}

std::vector<ytm::Item> PageView::shelfItems(int shelf) {
    std::vector<ytm::Item> out;
    if (shelf < 0 || shelf >= (int)m_page.shelves.size()) return out;
    for (auto &it : m_page.shelves[shelf].items) out.push_back(it);
    return out;
}

std::vector<ytm::Item> PageView::allPlayable() {
    std::vector<ytm::Item> out;
    for (auto &s : m_page.shelves) for (auto &it : s.items) if (it.playable()) out.push_back(it);
    return out;
}

const ytm::Item *PageView::focusedItem(int *shelfOut, int *idxOut) {
    if (m_focus < 0 || m_focus >= (int)m_rows.size()) return nullptr;
    Row &r = m_rows[m_focus];
    if (r.kind != Row::Cards && r.kind != Row::Track && r.kind != Row::Tiles) return nullptr;
    int idx = r.kind == Row::Track ? r.first : r.first + r.sel;
    auto &items = m_page.shelves[r.shelf].items;
    if (idx < 0 || idx >= (int)items.size()) return nullptr;
    if (shelfOut) *shelfOut = r.shelf;
    if (idxOut) *idxOut = idx;
    return &items[idx];
}

bool PageView::isCurrent(App &app, const ytm::Item &it) {
    if (app.status.queue_index < 0) return false;
    if (!it.videoId.empty()) return it.videoId == app.status.track.id;
    return !it.localPath.empty() && it.localPath == app.status.track.path;
}

std::vector<std::string> PageView::headerButtons() {
    std::vector<std::string> b = {T("action.play"), T("action.shuffle")};
    bool anyStream = false;
    for (auto &s : m_page.shelves) for (auto &it : s.items) if (!it.videoId.empty() && it.localPath.empty()) anyStream = true;
    if (anyStream) b.push_back(T("action.download_all"));
    if (!m_page.playlistId.empty()) b.push_back(T("action.radio"));
    if (onEdit) b.push_back(kEditButton);
    return b;
}

void PageView::activate(App &app, bool menu) {
    if (m_focus < 0) return;
    Row &r = m_rows[m_focus];
    if (r.kind == Row::Header) {
        auto btns = headerButtons();
        if (r.sel >= (int)btns.size()) return;
        const std::string &b = btns[r.sel];
        if (b == kEditButton) { onEdit(app); return; }
        auto items = allPlayable();
        if (b == T("action.play")) app.playItems(items, 0, false);
        else if (b == T("action.shuffle")) app.playItems(items, 0, true);
        else if (b == T("action.download_all")) {
            int n = 0;
            for (auto &it : items) if (!it.videoId.empty() && !DownloadManager::isDownloaded(it.videoId)) { app.dl.enqueue(it); n++; }
            app.toast(i18n::trf("toast.downloads_queued", std::to_string(n)));
        } else if (b == T("action.radio")) {
            ytm::Item seed; seed.type = ytm::ItemType::Radio; seed.playlistId = m_page.playlistId; seed.title = m_page.title;
            app.playRadio(seed);
        }
        return;
    }
    int shelf, idx;
    const ytm::Item *it = focusedItem(&shelf, &idx);
    if (!it) return;
    ytm::Item item = *it;
    auto context = shelfItems(shelf);
    if (menu) { app.itemMenu(item, &context, idx); return; }
    if (r.kind == Row::Track || (r.kind == Row::Tiles && item.playable())) app.openItem(item, &context, idx, radioOnPlay);
    else app.openItem(item, nullptr, -1, true);
}

bool PageView::moveFocus(int dir) {
    int i = m_focus;
    while (true) {
        i += dir;
        if (i < 0 || i >= (int)m_rows.size()) return false;
        if (m_rows[i].focusable()) break;
    }
    // Keep horizontal position when moving between grid / tile rows.
    bool gridLike = m_rows[i].kind == Row::Tiles ||
                    (m_rows[i].kind == Row::Cards && m_page.shelves[m_rows[i].shelf].layout == ytm::ShelfLayout::Grid);
    if (m_focus >= 0 && gridLike && m_rows[m_focus].kind == m_rows[i].kind)
        m_rows[i].sel = std::min(m_rows[m_focus].sel, m_rows[i].count - 1);
    m_focus = i;
    return true;
}

bool PageView::scrollBy(App &, int x, int y, int dx, int dy) {
    (void)x;
    if (m_rows.empty()) return false;
    if (dy) {
        m_touchScroll = true;
        m_scrollTarget -= dy;
        m_scroll = m_scrollTarget = std::clamp(m_scrollTarget, 0.0f, (float)std::max(0, m_totalH - m_viewH + 8));
        return true;
    }
    // Horizontal: the carousel under the finger.
    int ry = m_lastTop - (int)m_scroll;
    for (auto &r : m_rows) {
        if (y >= ry && y < ry + r.h) {
            if (r.kind != Row::Cards || m_page.shelves[r.shelf].layout == ytm::ShelfLayout::Grid) return false;
            float maxX = std::max(0.0f, (float)r.count * (kCardW + kCardGap) - kContentW);
            r.scrollX = std::clamp(r.scrollX - dx, 0.0f, maxX);
            r.freeX = true;
            return true;
        }
        ry += r.h;
    }
    return false;
}

// Error / timeout panel: alert icon, the reason and a Retry button (A, X or tap).
void PageView::drawError(App &app, int cx, int cy, const std::string &reason) {
    Gfx &g = app.gfx;
    const Theme &th = app.th;
    std::string msg = reason;
    if (msg.find("resolve") != std::string::npos) msg = T(app.online ? "error.dns" : "error.no_internet");
    else if (msg.find("imeout") != std::string::npos || msg.find("timed out") != std::string::npos) msg = T("error.timeout");
    if (msg.empty()) msg = T("error.unknown");
    g.icon(Gfx::Icon::Alert, cx - 28, cy - 92, 56, rgb(0xFF6060));
    g.text(T("status.error"), cx, cy - 26, 24, th.text, 0, Align::Center);
    g.text(msg, cx, cy + 10, 17, th.textDim, kContentW - 80, Align::Center);
    std::string label = T("hint.retry");
    int bw = g.measure(label, 19) + 64, bx = cx - bw / 2, by = cy + 48;
    g.rrect(bx, by, bw, 46, 23, th.accent);
    g.icon(Gfx::Icon::Refresh, bx + 18, by + 12, 22, th.accentText);
    g.text(label, bx + 46, by + 11, 19, th.accentText);
    app.drawFocus(bx, by, bw, 46, 23);
    app.hit(bx, by, bw, 46, [this, &app] { refresh(app); });
}

bool PageView::handleInput(App &app, const Input &in) {
    if (in.down) {   // buttons: the view follows the focus again
        m_touchScroll = false;
        for (auto &r : m_rows) r.freeX = false;
    }
    if (in.pressed(HidNpadButton_X)) { refresh(app); return true; }
    if (in.pressed(HidNpadButton_L)) { selectChip(app, m_chip - 1); return true; }
    if (in.pressed(HidNpadButton_R)) { selectChip(app, m_chip + 1); return true; }
    if (onSearch && in.pressed(HidNpadButton_ZR)) { onSearch(app); return true; }

    if (autoRefresh && nowMs() - m_lastAuto > 1000 && !m_loading) {
        m_lastAuto = nowMs();
        if (app.dl.busy()) load(app);
    }

    if (m_focus < 0) {
        if (in.pressed(HidNpadButton_A) && (slow() || (!m_loading && !m_page.ok()))) { refresh(app); return true; }
        if (onSearch && in.pressed(HidNpadButton_A)) { onSearch(app); return true; }
        return false;
    }
    Row &r = m_rows[m_focus];
    if (in.repeat(HidNpadButton_AnyUp)) return moveFocus(-1);
    if (in.repeat(HidNpadButton_AnyDown)) return moveFocus(+1);
    if (in.repeat(HidNpadButton_AnyLeft)) {
        if ((r.kind == Row::Cards || r.kind == Row::Header || r.kind == Row::Tiles) && r.sel > 0) { r.sel--; return true; }
        return false;
    }
    if (in.repeat(HidNpadButton_AnyRight)) {
        int max = r.kind == Row::Cards || r.kind == Row::Tiles ? r.count : r.kind == Row::Header ? (int)headerButtons().size() : 1;
        if (r.sel + 1 < max) r.sel++;
        return true;
    }
    if (in.pressed(HidNpadButton_A)) { activate(app, false); return true; }
    if (in.pressed(HidNpadButton_Y)) { activate(app, true); return true; }
    return false;
}

std::vector<std::pair<std::string, std::string>> PageView::hints() {
    std::vector<std::pair<std::string, std::string>> h = {{GLYPH_X, T("hint.refresh")}, {GLYPH_Y, T("hint.options")}};
    if (chips().size() > 1) h.insert(h.begin(), {GLYPH_L GLYPH_R, T("hint.tabs")});
    if (onSearch) h.insert(h.begin(), {GLYPH_ZR, T("hint.search")});
    return h;
}

// ------------------------------------------------------------------ drawing

void PageView::drawHeaderRow(App &app, const Row &r, int x, int y, bool focused) {
    Gfx &g = app.gfx;
    const Theme &th = app.th;
    g.image(m_page.thumb, x, y + 10, 190, 190, th.surface);
    int tx = x + 214;
    g.text(m_page.title, tx, y + 18, 34, th.text, kContentW - 230);
    // subtitle can be long: split over two lines at bullets
    std::string sub = m_page.subtitle;
    g.text(sub, tx, y + 66, 18, th.textDim, kContentW - 230);
    g.text(i18n::trf("page.tracks", std::to_string(m_page.trackCount())), tx, y + 94, 16, th.textFaint);
    auto btns = headerButtons();
    int bx = tx, by = y + 140;
    for (int i = 0; i < (int)btns.size(); i++) {
        if (btns[i] == kEditButton) {   // round pencil button: edit the playlist
            g.circle(bx + 24, by + 24, 24, th.chip);
            g.icon(Gfx::Icon::Pencil, bx + 12, by + 12, 24, th.chipText);
            if (focused && r.sel == i) app.drawFocus(bx, by, 48, 48, 24);
            int idx = i;
            app.hit(bx, by, 48, 48, [this, &app, idx] { m_focus = 0; m_rows[0].sel = idx; activate(app, false); });
            bx += 62;
            continue;
        }
        int w = g.measure(btns[i], 20) + 44;
        bool primary = i == 0;
        g.rrect(bx, by, w, 48, 24, primary ? th.accent : th.chip);
        g.text(btns[i], bx + w / 2, by + 11, 20, primary ? th.accentText : th.chipText, 0, Align::Center);
        if (focused && r.sel == i) app.drawFocus(bx, by, w, 48, 24);
        int idx = i;
        app.hit(bx, by, w, 48, [this, &app, idx] { m_focus = 0; m_rows[0].sel = idx; activate(app, false); });
        bx += w + 14;
    }
}

void PageView::drawCards(App &app, Row &r, int x, int y, bool focused) {
    Gfx &g = app.gfx;
    const Theme &th = app.th;
    const auto &items = m_page.shelves[r.shelf].items;
    bool grid = m_page.shelves[r.shelf].layout == ytm::ShelfLayout::Grid;
    // horizontal scroll so the selected card stays visible
    if (!grid && !r.freeX) {
        float selX = (float)r.sel * (kCardW + kCardGap);
        float visible = (float)kContentW - kCardW;
        if (selX - r.scrollX > visible) r.scrollX = selX - visible;
        if (selX < r.scrollX) r.scrollX = selX;
    }
    for (int i = 0; i < r.count; i++) {
        int cx = x + i * (kCardW + kCardGap) - (int)r.scrollX;
        if (cx + kCardW < x - 20 || cx > x + kContentW + 20) continue;
        const ytm::Item &it = items[r.first + i];
        bool sel = focused && r.sel == i;
        if (sel) g.rrect(cx - 8, y - 8, kCardW + 16, kCardH + 8, 10, th.surfaceHi);
        bool round = it.type == ytm::ItemType::Artist;
        if (round) {
            // Artists: round picture.
            if (!g.imageRound(it.thumb, cx + kCardW / 2, y + kCardW / 2, kCardW / 2 - 8, th.surface) && it.thumb.empty())
                g.asset("placeholder.png", cx + 14, y + 14, kCardW - 28, kCardW - 28);
        } else {
            g.image(it.thumb, cx, y, kCardW, kCardW, th.surface);
        }
        std::string label = typeLabel(it.type);
        if (!label.empty() && !round) {
            int lw = g.measure(label, 13) + 14;
            g.rrect(cx + kCardW - lw - 6, y + 6, lw, 22, 11, rgb(0x000000, 170));
            g.text(label, cx + kCardW - lw / 2 - 6, y + 8, 13, rgb(0xFFFFFF), 0, Align::Center);
        }
        bool cur = isCurrent(app, it);
        g.text(it.title, cx, y + kCardW + 10, 17, cur ? th.accent : th.text, kCardW);
        g.text(it.subtitle, cx, y + kCardW + 34, 14, th.textDim, kCardW);
        if (sel) app.drawFocus(cx - 8, y - 8, kCardW + 16, kCardH + 8, 10);
        int row = (int)(&r - m_rows.data()), idx = i;
        app.hit(cx, y, kCardW, kCardH, [this, &app, row, idx] {
            if (m_focus == row && m_rows[row].sel == idx) activate(app, false);
            else { m_focus = row; m_rows[row].sel = idx; }
        });
    }
}

void PageView::drawTiles(App &app, Row &r, int x, int y, bool focused) {
    Gfx &g = app.gfx;
    const Theme &th = app.th;
    const auto &items = m_page.shelves[r.shelf].items;
    int w = (kContentW - (kTileCols - 1) * kTileGap) / kTileCols;
    for (int i = 0; i < r.count; i++) {
        const ytm::Item &it = items[r.first + i];
        int tx = x + i * (w + kTileGap);
        bool sel = focused && r.sel == i;
        g.rrect(tx, y, w, kTileH, 6, sel ? th.surfaceHi : th.surface);
        g.image(it.thumb, tx, y, kTileH, kTileH, th.surfaceHi);
        bool cur = isCurrent(app, it);
        g.text(it.title, tx + kTileH + 14, y + 20, 17, cur ? th.accent : th.text, w - kTileH - 24);
        if (sel) app.drawFocus(tx, y, w, kTileH, 6);
        int row = (int)(&r - m_rows.data()), idx = i;
        app.hit(tx, y, w, kTileH, [this, &app, row, idx] {
            if (m_focus == row && m_rows[row].sel == idx) activate(app, false);
            else { m_focus = row; m_rows[row].sel = idx; }
        });
    }
}

void PageView::drawTrack(App &app, const Row &r, int x, int y, bool focused) {
    Gfx &g = app.gfx;
    const Theme &th = app.th;
    const ytm::Item &it = m_page.shelves[r.shelf].items[r.first];
    int w = kContentW;
    if (focused) g.rrect(x - 8, y + 2, w + 16, kTrackH - 4, 8, th.surfaceHi);
    bool cur = isCurrent(app, it);
    if (!it.thumb.empty()) g.image(it.thumb, x, y + 7, 52, 52, th.surface);
    else {
        g.rrect(x, y + 7, 52, 52, 6, th.surface);
        g.icon(it.localPath.empty() ? Gfx::Icon::Music : Gfx::Icon::Folder, x + 12, y + 19, 28, th.textFaint);
    }
    if (cur) { g.rect(x, y + 7, 52, 52, rgb(0x000000, 140)); g.icon(Gfx::Icon::NowPlaying, x + 12, y + 19, 28, th.accent); }
    int tx = x + 68;
    int right = 0;
    if (it.durationMs) {
        right = g.text(ytm::formatDuration(it.durationMs), x + w, y + 22, 17, th.textDim, 0, Align::Right) + 16;
    }
    if (!it.videoId.empty() && DownloadManager::isDownloaded(it.videoId) && it.localPath.empty()) {
        g.icon(Gfx::Icon::Download, x + w - right - 22, y + 22, 20, th.accent);
        right += 30;
    }
    std::string title = it.title;
    std::string sub = it.subtitle;
    if (!it.playable()) { std::string tl = typeLabel(it.type); if (!tl.empty()) sub = tl + (sub.empty() ? "" : kBullet + sub); }
    g.text(title, tx, y + 9, 20, cur ? th.accent : th.text, w - 68 - right);
    g.text(sub, tx, y + 36, 16, th.textDim, w - 68 - right);
    if (focused) app.drawFocus(x - 8, y + 2, w + 16, kTrackH - 4, 8);
    int row = (int)(&r - m_rows.data());
    app.hit(x - 8, y + 2, w + 16, kTrackH - 4, [this, &app, row] {
        if (m_focus == row) activate(app, false); else m_focus = row;
    });
}

void PageView::draw(App &app, int top) {
    Gfx &g = app.gfx;
    const Theme &th = app.th;
    // Rows start a little lower and the clip a little higher, so the focus
    // ring of the first row is fully visible and never touches the chips.
    const int kRingPad = 12;
    int clipTop = top;
    top += kRingPad;
    int bottom = kContentBottom;
    int viewH = bottom - top;

    if (m_rows.empty()) {
        if (slow()) drawError(app, kContentX + kContentW / 2, top + viewH / 2, T("error.slow"));
        else if (m_loading) app.drawSpinner(kContentX + kContentW / 2, top + viewH / 2, 22);
        else if (!m_page.ok()) drawError(app, kContentX + kContentW / 2, top + viewH / 2, m_page.error);
        else if (onSearch) {
            g.icon(Gfx::Icon::Search, kContentX + kContentW / 2 - 32, top + viewH / 2 - 80, 64, th.textFaint);
            g.text(T("search.prompt"), kContentX + kContentW / 2, top + viewH / 2, 22, th.textDim, 0, Align::Center);
            app.hit(kContentX, top, kContentW, viewH, [this, &app] { onSearch(app); });
        }
        return;
    }

    // Scroll so the focused row is visible.
    int y = 0, focusY = 0, focusH = 0, total = 0;
    for (int i = 0; i < (int)m_rows.size(); i++) {
        if (i == m_focus) { focusY = y; focusH = m_rows[i].h; }
        y += m_rows[i].h;
    }
    total = y;
    m_totalH = total;
    m_viewH = viewH;
    m_lastTop = top;
    if (m_focus >= 0 && !m_touchScroll) {
        // include the shelf title above the focused row
        int titleAbove = (m_focus > 0 && m_rows[m_focus - 1].kind == Row::Title) ? kTitleH : 0;
        if (focusY - titleAbove < m_scrollTarget) m_scrollTarget = (float)(focusY - titleAbove);
        if (focusY + focusH > m_scrollTarget + viewH) m_scrollTarget = (float)(focusY + focusH - viewH + 8);
    }
    m_scrollTarget = std::clamp(m_scrollTarget, 0.0f, (float)std::max(0, total - viewH + 8));
    m_scroll += (m_scrollTarget - m_scroll) * 0.3f;
    if (std::fabs(m_scrollTarget - m_scroll) < 0.5f) m_scroll = m_scrollTarget;

    SDL_Rect clip{kContentX - 16, clipTop, kContentW + 40, bottom - clipTop};
    g.clip(&clip);
    y = top - (int)m_scroll;
    for (int i = 0; i < (int)m_rows.size(); i++) {
        Row &r = m_rows[i];
        if (y + r.h >= top - 4 && y <= bottom + 4) {
            bool f = i == m_focus;
            switch (r.kind) {
            case Row::Header: drawHeaderRow(app, r, kContentX, y, f); break;
            case Row::Title:
                g.text(m_page.shelves[r.shelf].title, kContentX, y + 10, 23, th.text, kContentW - 30);
                break;
            case Row::Tiles: drawTiles(app, r, kContentX, y, f); break;
            case Row::Cards: drawCards(app, r, kContentX, y + 6, f); break;
            case Row::Track: drawTrack(app, r, kContentX, y, f); break;
            case Row::Message:
                if (r.shelf == -2) break;      // spacer
                if (!m_page.ok() || slow()) { drawError(app, kContentX + kContentW / 2, y + 90, slow() ? T("error.slow") : m_page.error); break; }
                g.text(emptyText.empty() ? T("page.empty") : emptyText, kContentX + kContentW / 2, y + 80, 20, th.textDim, kContentW - 40, Align::Center);
                break;
            }
        }
        y += r.h;
    }
    g.clip(nullptr);

    // scrollbar
    if (total > viewH) {
        int barH = std::max(40, viewH * viewH / total);
        int barY = top + (int)((viewH - barH) * (m_scroll / std::max(1.0f, (float)(total - viewH))));
        g.rrect(kContentX + kContentW + 12, barY, 5, barH, 2, th.textFaint);
    }
    if (m_loadingMore) app.drawSpinner(kContentX + kContentW / 2, bottom - 20, 12);

    // Infinite scroll
    if (m_focus >= (int)m_rows.size() - 6 && !m_page.continuation.empty()) loadMore(app);
}
