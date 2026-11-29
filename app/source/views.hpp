#pragma once
#include <functional>
#include <memory>
#include "app.hpp"

// Generic page: renders any ytm::Page (shelves as carousels, grids or track
// lists). Home, search, library, albums, playlists and artists all use it.
class PageView : public View {
public:
    // Runs on the worker thread. `chip` is the selected chip index.
    using Loader = std::function<ytm::Page(App &, int chip)>;

    PageView(std::string title, Loader loader, std::vector<std::string> fixedChips = {}, bool showHeader = false);

    std::string title() override;
    std::string subtitle() override;
    std::string statusText() override;
    void onShow(App &app) override;
    bool handleInput(App &app, const Input &in) override;
    void draw(App &app, int top) override;
    void refresh(App &app) override;
    std::vector<std::string> chips() override;
    int  chipIndex() override { return m_chip; }
    void selectChip(App &app, int idx) override;
    std::vector<std::pair<std::string, std::string>> hints() override;
    bool scrollBy(App &app, int x, int y, int dx, int dy) override;

    bool tilesFirstShelf = false;      // home: first shelf as a 3-column "quick picks" grid
    bool radioOnPlay = false;          // search results: play song radio instead of the list
    bool autoRefresh = false;          // offline view: refresh while downloads run
    bool localLoader = false;          // loader only reads the SD card (own worker thread)
    std::string emptyText;
    std::function<void(App &)> onSearch;
    std::function<void(App &)> onEdit;     // shows a pencil button in the header (local playlists)   // search view: called on ZR / A on empty page

protected:
    struct Row {
        enum Kind { Header, Title, Cards, Track, Message, Tiles } kind;
        int shelf = -1, first = 0, count = 0;
        int h = 0;
        int sel = 0;
        float scrollX = 0;
        bool  freeX = false;          // scrolled by touch: don't snap to the selection
        bool focusable() const { return kind == Header || kind == Cards || kind == Track || kind == Tiles; }
    };

    void load(App &app);
    void loadMore(App &app);
    void buildRows();
    const ytm::Item *focusedItem(int *shelfOut = nullptr, int *idxOut = nullptr);
    void activate(App &app, bool menu);
    bool moveFocus(int dir);
    std::vector<ytm::Item> shelfItems(int shelf);
    std::vector<ytm::Item> allPlayable();
    bool isCurrent(App &app, const ytm::Item &it);
    std::vector<std::string> headerButtons();

    void drawHeaderRow(App &app, const Row &r, int x, int y, bool focused);
    void drawCards(App &app, Row &r, int x, int y, bool focused);
    void drawTrack(App &app, const Row &r, int x, int y, bool focused);
    void drawTiles(App &app, Row &r, int x, int y, bool focused);

    std::string m_title;
    Loader m_loader;
    std::vector<std::string> m_fixedChips;
    bool m_showHeader;
    int  m_chip = 0;
    bool m_loading = false, m_loadingMore = false, m_loaded = false;
    uint64_t m_loadStart = 0;
    bool slow() const { return m_loading && nowMs() - m_loadStart > kSlowMs; }
    static constexpr uint64_t kSlowMs = 15000;   // "taking too long" after this
    void drawError(App &app, int cx, int cy, const std::string &reason);
    unsigned m_gen = 0;
    ytm::Page m_page;
    std::vector<Row> m_rows;
    int   m_focus = -1;
    float m_scroll = 0, m_scrollTarget = 0;
    bool  m_touchScroll = false;      // scrolled by touch: don't snap to the focus
    int   m_totalH = 0, m_viewH = 0, m_lastTop = 0;
    u64   m_lastAuto = 0;
};

ViewPtr makeHomeView();
ViewPtr makeSearchView();
ViewPtr makeLibraryView();
ViewPtr makeOfflineView();
ViewPtr makeSpotifyView();
ViewPtr makeSpotifyPlaylistView(const std::string &title, const std::string &id);
ViewPtr makeLocalPlaylistView(const std::string &title, const std::string &id);
ViewPtr makePlaylistEditView(const std::string &id);
ViewPtr makeSetupView(bool accountsOnly);
ViewPtr makeSpotifyPhoneView();
ViewPtr makeLocalCategoryView(const std::string &title, const std::string &kind);
ViewPtr makeLocalGroupView(const std::string &title, const std::string &kind, const std::string &key);
ViewPtr makeBrowseView(const std::string &title, const std::string &browseId, const std::string &params = "");
ViewPtr makeNowPlayingView();
ViewPtr makeSettingsView();
ViewPtr makeEqView();
namespace updater { struct Release; }
ViewPtr makeBugReportView(App &app);
ViewPtr makeShareView(const ytm::Item &item);
ViewPtr makeUpdateView(std::shared_ptr<updater::Release> rel, std::function<void()> install);
