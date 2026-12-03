#pragma once
#include "ytm/playlists.hpp"
#include <switch.h>
#include <functional>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <thread>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>
#include "gfx.hpp"
#include "theme.hpp"
#include "i18n.hpp"
#include "downloads.hpp"
#include "spotify.hpp"
#include "background.hpp"
#include "lyrics.hpp"
#include "ytm/config.hpp"
#include "ytm/innertube.hpp"
#include "ytm/client.h"

// Layout: rounded panels on a dark backdrop (sidebar + main), player bar and
// Switch-style button hints along the bottom.
// Layout. The screen is 1280x720 pixels; with UI scaling the shell is laid
// out on a larger/smaller logical canvas (see setLayout), so the values that
// depend on the canvas size are variables.
constexpr int kGap = 8;
constexpr int kSidebarW = 300;                        // sidebar panel incl. outer gap
constexpr int kMainX = 308, kMainY = 8;
constexpr int kTopBarH = 60;
constexpr int kContentX = 332;
constexpr int kPlayerH = 64;
inline int kScreenW = 1280, kScreenH = 720;
inline int kMainW = 964;
inline int kPanelBottom = 624;
inline int kContentW = 916;
inline int kContentBottom = 618;
inline int kPlayerY = 630;
inline int kFooterY = 694;
inline void setLayout(int w, int h) {
    kScreenW = w; kScreenH = h;
    kMainW = w - kMainX - kGap;
    kContentW = kMainW - 48;
    kPanelBottom = h - 96;
    kContentBottom = kPanelBottom - 6;
    kPlayerY = h - 90;
    kFooterY = h - 26;
}

// Glyphs from the system "NintendoExt" font.
#define GLYPH_A     "\xEE\x83\xA0"   // U+E0E0
#define GLYPH_B     "\xEE\x83\xA1"   // U+E0E1
#define GLYPH_X     "\xEE\x83\xA2"   // U+E0E2
#define GLYPH_Y     "\xEE\x83\xA3"   // U+E0E3
#define GLYPH_L     "\xEE\x83\xA4"   // U+E0E4
#define GLYPH_R     "\xEE\x83\xA5"   // U+E0E5
#define GLYPH_ZL    "\xEE\x83\xA6"   // U+E0E6
#define GLYPH_ZR    "\xEE\x83\xA7"   // U+E0E7
#define GLYPH_PLUS  "\xEE\x83\xAF"   // U+E0EF
#define GLYPH_MINUS "\xEE\x83\xB0"   // U+E0F0
#define GLYPH_DPAD  "\xEE\x83\xAA"   // U+E0EA

struct Input {
    u64  down = 0;       // newly pressed
    u64  held = 0;
    u64  rep = 0;        // down + auto-repeat for directions
    u64  rstick = 0;     // right-stick flicks (area switching)
    bool tap = false;
    int  tx = 0, ty = 0;
    // Touch drag (scrolling): movement since the last frame, already locked to
    // one axis; sx/sy = where the finger went down. Also set while flinging.
    bool drag = false;
    int  dx = 0, dy = 0, sx = 0, sy = 0;
    bool pressed(u64 b) const { return down & b; }
    bool repeat(u64 b) const { return rep & b; }
};

class App;

class View : public std::enable_shared_from_this<View> {
public:
    virtual ~View() = default;
    virtual std::string title() = 0;
    virtual std::string subtitle() { return ""; }
    virtual std::string statusText() { return ""; }
    virtual void onShow(App &) {}
    // Return true if the input was consumed. Unconsumed Left moves focus to
    // the sidebar, unconsumed Up to the top bar, unconsumed B pops the view.
    virtual bool handleInput(App &app, const Input &in) = 0;
    virtual void draw(App &app, int top) = 0;
    virtual void refresh(App &) {}
    virtual std::vector<std::string> chips() { return {}; }
    virtual int  chipIndex() { return 0; }
    virtual void selectChip(App &, int) {}
    virtual std::vector<std::pair<std::string, std::string>> hints() { return {}; }   // extra footer hints
    virtual bool fullscreen() { return false; }
    virtual bool coversBackground() { return false; }   // draws its own opaque backdrop: skip the wallpaper    // hides sidebar + top bar (player bar stays)
    virtual bool modal() { return false; }         // hides everything (setup wizard)
    virtual bool showHeader() { return true; }
    // Touch drag / fling over the view: (x, y) where it started. True if it scrolled something.
    virtual bool scrollBy(App &, int x, int y, int dx, int dy) { (void)x; (void)y; (void)dx; (void)dy; return false; }
};

using ViewPtr = std::shared_ptr<View>;

struct MenuOption { std::string label; std::function<void()> action; };

enum Section { SecHome, SecSearch, SecLibrary, SecSpotify, SecOffline, SecNowPlaying, SecSettings, SecCount };

class App {
public:
    bool init();
    void run();
    void shutdown();

    // ---- shared state
    Gfx   gfx;
    Theme th;
    ytm::Config cfg;
    ytm::InnerTube yt;            // only touched from the worker thread
    DownloadManager dl;
    std::string account, accountPhoto;
    bool  loggedIn = false;
    spotify::Client  sp;          // only touched from the worker thread
    spotify::Matcher matcher;
    bool  spotifyLoggedIn = false;
    std::string spotifyUser;
    YtmStatus status{};
    bool  service = false;
    bool  online = false;
    float pulse = 0;              // 0..1 focus animation
    int   tapX = 0, tapY = 0;     // position of the tap being dispatched
    Lyrics lyrics;                // lyrics of the current track
    bool  lyricsLoading = false;

    // ---- navigation
    void push(ViewPtr v);
    void pop();
    void switchSection(int idx);
    void openNowPlaying(int mode = -1);
    void localPlaylistsChanged();
    void importM3uMenu();                     // pick an .m3u under sdmc:/music, make a local playlist
    void shareItem(const ytm::Item &item);    // QR code with the song link
    void newLocalPlaylist(const ytm::Item *first);
    void addToPlaylistMenu(const ytm::Item &item);   // -1 keep, 0 lyrics, 1 queue
    int npMode = -1;
    void openSetup(bool accountsOnly);
    ViewPtr top() { return m_stack.empty() ? nullptr : m_stack.back(); }
    int  section() const { return m_section; }
    ViewPtr root(int sec) { return sec >= 0 && sec < (int)m_roots.size() ? m_roots[sec] : nullptr; }

    // ---- utilities
    void async(std::function<void()> work, std::function<void()> done = nullptr);
    // SD-card-only work (no network, no yt/spotify objects): runs on its own
    // thread so it never waits behind slow network jobs.
    void asyncLocal(std::function<void()> work, std::function<void()> done = nullptr);
    void toast(const std::string &msg, u64 ms = 2800);
    void menu(const std::string &title, std::vector<MenuOption> options);
    std::string keyboard(const std::string &guide, const std::string &initial, bool url = false);
    void hit(int x, int y, int w, int h, std::function<void()> fn);
    void saveConfig();
    void applyAppearance();
    void setVolume(float v);
    void applyBackground();
    Background bg;
    SDL_Renderer *renderer() const { return m_renderer; }
    void reloadSession();
    void exportOverlayLibrary();         // cookies / Google token + account
    void reloadSpotify();
    void signOutYouTube();
    void spotifyMenu();
    void spotifyLoginConsole();
    void spotifyLoginPhone();
    void spotifyExchange(const std::string &code, const std::string &verifier, const std::string &redirect);
    void refreshSpotifyViews();
    void refreshHome();
    void openOffline(int chip);               // 0 downloads, 1 SD card music
    bool focusInContent() const { return m_area == Area::Content; }
    bool m_wasOnline = true;
    bool m_appletMode = false;      // running as an applet (Album/hbmenu): limited memory
    bool m_appletWarned = false;    // startup warning shown once
    AppletHookCookie m_appletHook{};
    void onAppletHook(int type);
    void reloadLibrary();
    std::string playlistCover(const std::string &id);   // cover / 2x2 collage of a local playlist

    // ---- playback
    void playItems(const std::vector<ytm::Item> &items, int start, bool shuffle = false);
    // Spotify tracks: match the first one, start it, then match/append the rest.
    void playSpotify(const std::vector<ytm::Item> &items, int start, bool shuffle);
    void playRadio(const ytm::Item &seed);
    void openItem(const ytm::Item &item, const std::vector<ytm::Item> *context = nullptr, int index = -1, bool radio = false);
    void itemMenu(const ytm::Item &item, const std::vector<ytm::Item> *context = nullptr, int index = -1);
    void enqueue(const std::vector<ytm::Item> &items);
    void playCollection(const ytm::Item &item, bool shuffle);
    void downloadCollection(const ytm::Item &item);
    void likeCurrent();
    void checkForUpdate(bool automatic = false);   // automatic: silent unless an update is found
    bool m_autoUpdateChecked = false;
    bool m_crashChecked = false;
    bool ensureService();

    // ---- drawing helpers shared by views
    void drawFocus(int x, int y, int w, int h, int radius = 8);
    void drawSpinner(int cx, int cy, int r);
    void drawPlayerBar();
    int  statusIconsWidth();
    void drawStatusIcons(int right, int y);

private:
    enum class Area { Content, Sidebar, TopBar, PlayerBar };
    struct BarItem { SDL_Rect r; std::function<void()> fn; bool volume; bool primary; };
    std::vector<BarItem> m_tbItems, m_pbItems;
    int  m_pbSel = 0, m_chipFocus = 0;
    bool m_volAdjust = false;
    Area m_barReturn = Area::Content;
    void drawBarFocus(std::vector<BarItem> &items, int &sel, Area area);
    void enterBar(Area area);
public:
    // additive: fn draws on transparent black and the blurred result is added (glow).
    bool drawBlurred(int level, const std::function<bool(int, int)> &fn, const SDL_Rect *dst = nullptr, bool additive = false);
private:
    std::vector<SDL_Texture *> m_blur;
    void updateBar(const Input &in);

    void pollInput(Input &in);
    void update(const Input &in);
    void focusSidebar();
    void updateSidebar(const Input &in);
    void topBarAction(int idx);
    void sidebarActivate();
    void draw();
    void updateCoverAccent();
    void retryAccountInfo();
    uint64_t m_accountTry = 0;
    bool m_accountRetrying = false;
    void drawSidebar();
    void drawTopBar();
    void drawHeader(View &v);
    void drawFooter();
    void drawMenu();
    void drawToast();
    void drawSplash();
    void pollStatus();
    void workerLoop(bool local = false);
    void queueTracks(const std::vector<ytm::Item> &items, int start, bool shuffle);
    void spotifyAppend(unsigned gen, std::shared_ptr<std::vector<ytm::Item>> rest, size_t pos);
    void makeRoots();
    std::vector<ytm::Item> libraryEntries();

    std::vector<ViewPtr> m_roots;          // one root view per section
    std::vector<ViewPtr> m_stack;
    int  m_section = 0;
    Area m_area = Area::Content;
    int  m_sideSel = 0;                    // nav rows, then the library chip row, then the list
    int  m_libChip = 0;
    std::vector<ytm::Item> m_libItems;
    std::vector<ytm::LocalPlaylist> m_localPls;
    std::unordered_map<std::string, std::string> m_plCovers;
    std::mutex m_plCoverMtx;
    int m_chipShift = 0;   // horizontal scroll of the header chip row   // playlist id -> cover / collage
    bool m_libLoading = false;
    unsigned m_libGen = 0;
    float m_libScroll = 0;
    int  m_topSel = 1;
    bool m_quit = false;
    bool m_screenOff = false;
    std::atomic<unsigned> m_spotifyGen{0};

    PadState m_pad{};
    u64  m_repeatStart = 0, m_lastRepeat = 0, m_repeatHeld = 0;
    u64  m_injDown = 0, m_injRstick = 0;   // button press from a tapped footer hint
    bool m_touchDown = false;
    int  m_touchX = 0, m_touchY = 0;
    int  m_touchLastX = 0, m_touchLastY = 0;
    int  m_dragAxis = 0;              // 0 = not dragging (yet), 1 = vertical, 2 = horizontal
    float m_flingV = 0;               // fling speed after release (px / frame, unscaled)
    int  m_flingAxis = 0, m_flingX = 0, m_flingY = 0;
    float m_dragVel = 0;

    struct Hit { SDL_Rect r; std::function<void()> fn; };
    std::vector<Hit> m_hits, m_prevHits;

    std::string m_toast;
    u64 m_toastUntil = 0;

    struct Menu { std::string title; std::vector<MenuOption> opts; int sel = 0; bool open = false; } m_menu;

    // worker
    struct Job { std::function<void()> work, done; };
    std::deque<Job> m_jobs;
    std::vector<std::function<void()>> m_done;
    std::mutex m_jobMtx;
    std::condition_variable m_jobCv;
    std::thread m_worker;
    bool m_workerRun = true;
    std::deque<Job> m_localJobs;          // guarded by m_jobMtx
    std::condition_variable m_localCv;
    std::thread m_localWorker;
    std::atomic<int> m_busy{0};

    u64 m_lastStatus = 0, m_lastServiceTry = 0;
    std::string m_lyricsKey;
    SDL_Window *m_window = nullptr;
    SDL_Renderer *m_renderer = nullptr;
    bool m_lblOk = false;
    bool m_rebuildPending = false;
    bool m_sessionLoaded = false;
    u64  m_splashUntil = 0;
    std::string m_loadedLanguage;
    bool m_volumeDirty = false;
    u64  m_volumeChanged = 0;
    float m_frameScale = 1.0f;
    bool  m_libTouchScroll = false;
    // Page transitions
    static constexpr float kTransMs = 220.0f;
    u64   m_transStart = 0;
    int   m_transDir = 0;              // 1 = forward (push), -1 = back (pop), 0 = section change
    SDL_Texture *m_transRt = nullptr;
    void  startTransition(int dir);   // sidebar list scrolled by touch: don't snap to the selection
};

u64 nowMs();
