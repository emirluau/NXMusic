#include "ytm/playlists.hpp"
#include "app.hpp"
#include "m3u.hpp"
#include "crash.hpp"
#include "updater.hpp"
#include "views.hpp"
#include "ytm/http.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>

u64 nowMs() { return armTicksToNs(armGetSystemTick()) / 1000000ULL; }

namespace {
constexpr u64 kDirMask = HidNpadButton_AnyUp | HidNpadButton_AnyDown | HidNpadButton_AnyLeft | HidNpadButton_AnyRight |
                         HidNpadButton_L | HidNpadButton_R;
const char *kLibChips[] = {"library.playlists", "library.albums", "library.artists", "nav.spotify", "nav.offline"};
constexpr int kLibChipCount = 5;
constexpr int kLibRowH = 60;
// Sidebar rows: kNav nav entries, then the library chip row, then the list.
struct NavEntry { Gfx::Icon icon; const char *key; int sec; };
const NavEntry kNav[] = {{Gfx::Icon::Home, "nav.home", SecHome}, {Gfx::Icon::Search, "nav.search", SecSearch},
                         {Gfx::Icon::Download, "nav.offline", SecOffline}, {Gfx::Icon::Settings, "nav.settings", SecSettings}};
constexpr int kNavCount = 4;
constexpr int kChipRow = kNavCount, kListStart = kNavCount + 1;
constexpr int kNavPanelH = 76 + kNavCount * 42;
constexpr int kWordW = 890, kWordH = 309;      // NXMusic.png
enum TopBtn { TopBack, TopSearch, TopPlayer, TopSettings, TopAccount, TopCount };
}

// ------------------------------------------------------------------ lifecycle

void App::makeRoots() {
    m_roots = {makeHomeView(), makeSearchView(), makeLibraryView(), makeSpotifyView(), makeOfflineView(),
               makeNowPlayingView(), makeSettingsView()};
}

bool App::init() {
    ytm::ensureDirs();
    cfg.load();
    ytm::http::globalInit();
    i18n::load(cfg.language);
    m_loadedLanguage = cfg.language;
    th = makeTheme(cfg.theme, cfg.accent);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) return false;
    m_window = SDL_CreateWindow("NXMusic", 0, 0, kScreenW, kScreenH, 0);
    m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!m_renderer) return false;
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    if (!gfx.init(m_renderer)) return false;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&m_pad);
    hidInitializeTouchScreen();
    m_lblOk = R_SUCCEEDED(lblInitialize());
    // Applet mode (Album / hbmenu applet) has less memory and no full-app
    // services; tell the user instead of failing silently.
    m_appletMode = appletGetAppletType() != AppletType_Application;
    // Screen-off mode must never outlive the app's focus (HOME, sleep, exit).
    appletHook(&m_appletHook, [](AppletHookType t, void *p) { ((App *)p)->onAppletHook(t); }, this);

    m_worker = std::thread([this] { workerLoop(); });
    m_localWorker = std::thread([this] { workerLoop(true); });
    applyBackground();
    dl.setConfig(cfg);
    dl.start();

    service = R_SUCCEEDED(ytmcInitialize());
    if (!service) service = ensureService();
    if (service) ytmcGetStatus(&status);

    m_localPls = ytm::listLocalPlaylists();
    makeRoots();
    reloadSession();
    reloadSpotify();
    switchSection(SecHome);
    m_splashUntil = nowMs() + 1400;
    if (!cfg.setupDone) openSetup(false);

    if (!service) toast(T("toast.service_missing"));
    return true;
}

void App::shutdown() {
    if (m_transRt) { SDL_DestroyTexture(m_transRt); m_transRt = nullptr; }
    {
        std::lock_guard<std::mutex> lk(m_jobMtx);
        m_workerRun = false;
    }
    m_jobCv.notify_all();
    m_localCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    if (m_localWorker.joinable()) m_localWorker.join();
    dl.stop();
    m_stack.clear();
    m_roots.clear();
    appletUnhook(&m_appletHook);
    if (m_screenOff && m_lblOk) lblSwitchBacklightOn(0);
    if (m_lblOk) lblExit();
    ytmcExit();
    gfx.shutdown();
    if (m_renderer) SDL_DestroyRenderer(m_renderer);
    if (m_window) SDL_DestroyWindow(m_window);
    SDL_Quit();
    ytm::http::globalExit();
}

void App::onAppletHook(int type) {
    AppletHookType t = (AppletHookType)type;
    if (!m_screenOff || !m_lblOk) return;
    if (t == AppletHookType_OnExitRequest ||
        (t == AppletHookType_OnFocusState && appletGetFocusState() != AppletFocusState_InFocus)) {
        lblSwitchBacklightOn(0);
        m_screenOff = false;
    }
}

void App::run() {
    while (appletMainLoop() && !m_quit) {
        Input in;
        pollInput(in);
        pollStatus();

        std::vector<std::function<void()>> done;
        {
            std::lock_guard<std::mutex> lk(m_jobMtx);
            done.swap(m_done);
        }
        for (auto &d : done) d();

        update(in);

        if (m_rebuildPending) {
            // Language/theme changed: rebuild views (their labels are cached),
            // but keep the setup wizard if it is open.
            m_rebuildPending = false;
            ViewPtr keep = top() && top()->modal() ? top() : nullptr;
            ViewPtr settings = m_roots.size() > SecSettings ? m_roots[SecSettings] : nullptr;
            makeRoots();
            // Keep the settings screen (and its selected row); it rebuilds its labels in onShow.
            if (settings) m_roots[SecSettings] = settings;
            m_stack.clear();
            m_stack.push_back(m_roots[m_section]);
            m_stack.back()->onShow(*this);
            if (m_section != SecHome) m_roots[SecHome]->onShow(*this);
            if (keep) m_stack.push_back(keep);
        }

        pulse = 0.5f + 0.5f * std::sin(nowMs() / 1000.0f * 3.5f);
        gfx.beginFrame();
        draw();
        SDL_RenderPresent(m_renderer);
    }
}

// ------------------------------------------------------------------ input

void App::pollInput(Input &in) {
    padUpdate(&m_pad);
    in.down = padGetButtonsDown(&m_pad);
    in.held = padGetButtons(&m_pad);
    // Right stick flicks switch between screen areas instead of acting as a D-pad.
    constexpr u64 kRStick = HidNpadButton_StickRUp | HidNpadButton_StickRDown | HidNpadButton_StickRLeft | HidNpadButton_StickRRight;
    in.rstick = in.down & kRStick;
    in.down &= ~kRStick;
    in.held &= ~kRStick;
    in.rep = in.down & kDirMask;
    u64 heldDir = in.held & kDirMask;
    u64 t = nowMs();
    if (heldDir) {
        if (in.down & kDirMask) { m_repeatStart = t; m_lastRepeat = t; m_repeatHeld = heldDir; }
        else if (heldDir == m_repeatHeld && t - m_repeatStart > 380 && t - m_lastRepeat > 70) { in.rep |= heldDir; m_lastRepeat = t; }
    } else {
        m_repeatHeld = 0;
    }

    // Footer hints tapped last frame act like the button.
    if (m_injDown || m_injRstick) {
        in.down |= m_injDown;
        in.rep |= m_injDown;
        in.rstick |= m_injRstick;
        m_injDown = m_injRstick = 0;
    }
    HidTouchScreenState ts{};
    auto sc = [this](int v) { return (int)(v / m_frameScale); };
    if (hidGetTouchScreenStates(&ts, 1) && ts.count > 0) {
        int x = ts.touches[0].x, y = ts.touches[0].y;
        if (!m_touchDown) {
            m_touchDown = true;
            m_touchX = m_touchLastX = x; m_touchY = m_touchLastY = y;
            m_dragAxis = 0; m_flingV = 0; m_dragVel = 0;
        } else {
            // Moved more than a few pixels: it is a drag, not a tap.
            if (!m_dragAxis && (std::abs(x - m_touchX) > 14 || std::abs(y - m_touchY) > 14))
                m_dragAxis = std::abs(y - m_touchY) >= std::abs(x - m_touchX) ? 1 : 2;
            if (m_dragAxis) {
                int d = m_dragAxis == 1 ? y - m_touchLastY : x - m_touchLastX;
                in.drag = true;
                in.sx = sc(m_touchX); in.sy = sc(m_touchY);
                (m_dragAxis == 1 ? in.dy : in.dx) = sc(d);
                m_dragVel = m_dragVel * 0.5f + d * 0.5f;
            }
            m_touchLastX = x; m_touchLastY = y;
        }
    } else if (m_touchDown) {
        m_touchDown = false;
        if (m_dragAxis) {
            // Released while moving: keep scrolling and slow down.
            if (std::fabs(m_dragVel) > 4) { m_flingV = m_dragVel; m_flingAxis = m_dragAxis; m_flingX = m_touchX; m_flingY = m_touchY; }
            m_dragAxis = 0;
            return;
        }
        in.tap = true;
        in.tx = (int)(m_touchX / m_frameScale);
        in.ty = (int)(m_touchY / m_frameScale);
    }
}

void App::update(const Input &inRaw) {
    Input in = inRaw;
    // Fling after a drag: feed decaying movement as drag input.
    if (!in.drag && m_flingV != 0 && !m_touchDown) {
        if (in.down || in.tap) m_flingV = 0;
        else {
            in.drag = true;
            in.sx = (int)(m_flingX / m_frameScale); in.sy = (int)(m_flingY / m_frameScale);
            (m_flingAxis == 1 ? in.dy : in.dx) = (int)(m_flingV / m_frameScale);
            m_flingV *= 0.93f;
            if (std::fabs(m_flingV) < 1.0f) m_flingV = 0;
        }
    }
    if (m_screenOff) {
        if (in.down || in.tap) { m_screenOff = false; if (m_lblOk) lblSwitchBacklightOn(0); }
        return;
    }
    // The applet-mode warning belongs after the splash screen, not behind it.
    if (m_appletMode && !m_appletWarned && nowMs() >= m_splashUntil) {
        m_appletWarned = true;
        toast(T("toast.applet_mode"), 9000);
    }
    ViewPtr v = top();
    bool modal = v && v->modal();
    if (in.pressed(HidNpadButton_Minus) && !modal) {
        if (m_lblOk) { lblSwitchBacklightOff(0); m_screenOff = true; }
        return;
    }

    if (m_menu.open) {
        if (in.repeat(HidNpadButton_AnyUp)) m_menu.sel = (m_menu.sel + (int)m_menu.opts.size() - 1) % (int)m_menu.opts.size();
        else if (in.repeat(HidNpadButton_AnyDown)) m_menu.sel = (m_menu.sel + 1) % (int)m_menu.opts.size();
        else if (in.pressed(HidNpadButton_B)) m_menu.open = false;
        else if (in.pressed(HidNpadButton_A)) {
            m_menu.open = false;
            auto fn = m_menu.opts[m_menu.sel].action;
            if (fn) fn();
        } else if (in.tap) {
            m_prevHits = m_hits;
            for (auto it = m_prevHits.rbegin(); it != m_prevHits.rend(); ++it) {
                SDL_Point p{in.tx, in.ty};
                if (SDL_PointInRect(&p, &it->r)) { tapX = in.tx; tapY = in.ty; it->fn(); break; }
            }
        }
        return;
    }

    if (in.drag && !modal && v) {
        bool fs = v->fullscreen();
        if (!fs && in.sx < kSidebarW && in.sy < kPanelBottom) {
            m_libScroll -= in.dy;
            m_libTouchScroll = true;
        } else if (!v->scrollBy(*this, in.sx, in.sy, in.dx, in.dy)) {
            m_flingV = 0;
        }
    }
    if (in.tap) {
        auto hits = m_hits;
        SDL_Point p{in.tx, in.ty};
        for (auto it = hits.rbegin(); it != hits.rend(); ++it)
            if (SDL_PointInRect(&p, &it->r)) {
                tapX = in.tx; tapY = in.ty;
                if (!modal) m_area = it->r.x < kSidebarW && it->r.y < kPanelBottom ? Area::Sidebar : Area::Content;
                it->fn();
                break;
            }
    }
    if (!v) return;
    if (modal) { v->handleInput(*this, in); return; }

    // Global media keys
    if (in.pressed(HidNpadButton_Plus)) {
        if (v->fullscreen() && m_stack.size() > 1) pop();
        else openNowPlaying();
        return;
    }
    if (in.pressed(HidNpadButton_ZL)) { ytmcPrev(); return; }
    bool zrSearch = !v->hints().empty() && v->hints()[0].first == GLYPH_ZR;
    if (in.pressed(HidNpadButton_ZR) && !(zrSearch && m_area == Area::Content)) { ytmcNext(); return; }
    if (in.pressed(HidNpadButton_StickR)) { ytmcTogglePause(); return; }
    if (in.rstick && !v->fullscreen()) {
        m_volAdjust = false;
        if (in.rstick & HidNpadButton_StickRUp) {
            if (m_area == Area::PlayerBar) m_area = m_barReturn;
            else if (m_area != Area::TopBar) enterBar(Area::TopBar);
        } else if (in.rstick & HidNpadButton_StickRDown) {
            if (m_area == Area::TopBar) m_area = m_barReturn;
            else if (m_area != Area::PlayerBar) enterBar(Area::PlayerBar);
        } else if (in.rstick & HidNpadButton_StickRLeft) {
            focusSidebar();
        } else if (in.rstick & HidNpadButton_StickRRight) {
            m_area = Area::Content;
        }
        return;
    }

    if (v->fullscreen()) {
        if (v->handleInput(*this, in)) return;
        if (in.pressed(HidNpadButton_B)) pop();
        return;
    }
    if (m_area == Area::TopBar || m_area == Area::PlayerBar) { updateBar(in); return; }
    if (m_area == Area::Sidebar) { updateSidebar(in); return; }

    if (v->handleInput(*this, in)) return;
    if (in.pressed(HidNpadButton_B)) {
        if (m_stack.size() > 1) pop();
        else focusSidebar();
        return;
    }
    if (in.repeat(HidNpadButton_AnyLeft)) { focusSidebar(); return; }
    if (in.repeat(HidNpadButton_AnyUp)) { enterBar(Area::TopBar); return; }
    if (in.repeat(HidNpadButton_AnyDown)) { enterBar(Area::PlayerBar); return; }
    if (in.pressed(HidNpadButton_X)) v->refresh(*this);
}

void App::focusSidebar() {
    m_area = Area::Sidebar;
    // Keep the user's place (library row or chip); only nav rows follow the open section.
    int n = kListStart + (int)libraryEntries().size();
    m_sideSel = std::clamp(m_sideSel, 0, n - 1);
    if (m_sideSel < kNavCount)
        for (int i = 0; i < kNavCount; i++) if (kNav[i].sec == m_section) m_sideSel = i;
    m_chipFocus = m_libChip;
}

void App::updateSidebar(const Input &in) {
    if (in.down) m_libTouchScroll = false;   // buttons: follow the selection again
    auto entries = libraryEntries();
    int n = kListStart + (int)entries.size();
    m_sideSel = std::clamp(m_sideSel, 0, n - 1);
    auto setChip = [&](int c) {
        m_libChip = (c + kLibChipCount) % kLibChipCount;
        m_chipFocus = m_libChip;
        reloadLibrary();
    };
    if (in.pressed(HidNpadButton_L)) { setChip(m_libChip - 1); return; }
    if (in.pressed(HidNpadButton_R)) { setChip(m_libChip + 1); return; }
    if (in.repeat(HidNpadButton_AnyUp)) {
        if (m_sideSel > 0) m_sideSel--;
        else { enterBar(Area::TopBar); return; }
        if (m_sideSel == kChipRow) m_chipFocus = m_libChip;
        return;
    }
    if (in.repeat(HidNpadButton_AnyDown)) {
        if (m_sideSel < n - 1) m_sideSel++;
        else { enterBar(Area::PlayerBar); return; }
        if (m_sideSel == kChipRow) m_chipFocus = m_libChip;
        return;
    }
    if (m_sideSel == kChipRow) {
        // Move between chips without reloading; A opens the focused one.
        if (in.repeat(HidNpadButton_AnyLeft)) { if (m_chipFocus > 0) m_chipFocus--; return; }
        if (in.repeat(HidNpadButton_AnyRight)) {
            if (m_chipFocus + 1 < kLibChipCount) m_chipFocus++;
            else m_area = Area::Content;
            return;
        }
        if (in.pressed(HidNpadButton_A)) {
            if (m_chipFocus != m_libChip) setChip(m_chipFocus);
            else if (n > kListStart) m_sideSel = kListStart;
            return;
        }
    } else if (in.repeat(HidNpadButton_AnyRight)) { m_area = Area::Content; return; }
    if (in.pressed(HidNpadButton_A)) { sidebarActivate(); return; }
    if (in.pressed(HidNpadButton_Y) && m_sideSel >= kListStart) {
        const ytm::Item &it = entries[m_sideSel - kListStart];
        if (it.browseId.rfind("nx:", 0) != 0) itemMenu(it);
        return;
    }
    if (in.pressed(HidNpadButton_X)) { reloadLibrary(); return; }
    if (in.pressed(HidNpadButton_B)) {
        menu(T("dialog.exit_title"), {{T("dialog.exit_yes"), [this] { m_quit = true; }}, {T("dialog.cancel"), nullptr}});
    }
}

void App::sidebarActivate() {
    if (m_sideSel < kNavCount) { switchSection(kNav[m_sideSel].sec); return; }
    if (m_sideSel == kChipRow) { m_area = Area::Content; return; }
    auto entries = libraryEntries();
    int i = m_sideSel - kListStart;
    if (i < 0 || i >= (int)entries.size()) return;
    const ytm::Item it = entries[i];
    if (it.browseId == "nx:signin") { openSetup(true); return; }
    if (it.browseId == "nx:spotify") { switchSection(SecSpotify); return; }
    if (it.browseId == "nx:newpl") { newLocalPlaylist(nullptr); return; }
    if (it.browseId == "nx:importm3u") { importM3uMenu(); return; }
    if (it.browseId.rfind("lp:", 0) == 0) { openItem(it); return; }
    if (it.browseId.rfind("nx:offline", 0) == 0) {
        switchSection(SecOffline);
        m_roots[SecOffline]->selectChip(*this, it.browseId.back() - '0');
        return;
    }
    m_area = Area::Content;
    openItem(it);
}

std::vector<ytm::Item> App::libraryEntries() {
    std::vector<ytm::Item> e;
    auto special = [&](const std::string &title, const std::string &sub, const std::string &id) {
        ytm::Item it;
        it.title = title;
        it.subtitle = sub;
        it.browseId = id;
        e.push_back(it);
    };
    auto localPls = [&] {
        for (auto &pl : m_localPls) {
            ytm::Item it;
            it.type = ytm::ItemType::Playlist;
            it.title = pl.name;
            it.subtitle = T("playlist.local");
            it.browseId = "lp:" + pl.id;
            it.thumb = playlistCover(pl.id);
            e.push_back(it);
        }
    };
    if (m_libChip == 0) localPls();   // own playlists sit next to the YouTube Music ones
    if (m_libChip < 3 && !loggedIn) { special(T("library.signin"), T("library.signin_sub"), "nx:signin"); return e; }
    if (m_libChip == 0) { auto yt = m_libItems; e.insert(e.end(), yt.begin(), yt.end()); return e; }
    if (m_libChip == 3 && !spotifyLoggedIn) { special(T("spotify.login"), T("library.spotify_sub"), "nx:spotify"); return e; }
    if (m_libChip == 4) {
        special(T("offline.downloads"), T("library.downloads_sub"), "nx:offline0");
        special(T("offline.sdcard"), ytm::kMusicDir, "nx:offline1");
        special(T("playlist.new"), T("playlist.new_sub"), "nx:newpl");
        special(T("m3u.import"), m3u::kDir, "nx:importm3u");
        for (auto &pl : m_localPls) {
            ytm::Item it;
            it.type = ytm::ItemType::Playlist;
            it.title = pl.name;
            it.subtitle = T("playlist.local");
            it.browseId = "lp:" + pl.id;
            it.thumb = playlistCover(pl.id);
            e.push_back(it);
        }
        return e;
    }
    return m_libItems;
}

void App::reloadLibrary() {
    unsigned gen = ++m_libGen;
    m_libItems.clear();
    m_libScroll = 0;
    int chip = m_libChip;
    if ((chip < 3 && !loggedIn) || (chip == 3 && !spotifyLoggedIn) || chip == 4) { m_libLoading = false; return; }
    m_libLoading = true;
    auto items = std::make_shared<std::vector<ytm::Item>>();
    auto err = std::make_shared<std::string>();
    async([this, chip, items, err] {
              ytm::Page p;
              if (chip == 3) { p = sp.library(); *err = p.error; }
              else {
                  static const char *ids[] = {"FEmusic_liked_playlists", "FEmusic_liked_albums", "FEmusic_library_corpus_track_artists"};
                  p = yt.browse(ids[chip]);
              }
              for (auto &s : p.shelves)
                  for (auto &i : s.items)
                      if (!i.browseId.empty() || !i.playlistId.empty()) items->push_back(i);
              for (auto &i : *items)
                  if (i.browseId == std::string(spotify::kBrowsePrefix) + spotify::kLikedId) i.title = T("spotify.liked");
          },
          [this, gen, items, err] {
              if (gen != m_libGen) return;
              m_libLoading = false;
              m_libItems = std::move(*items);
              if (!err->empty()) toast(*err);   // e.g. Spotify HTTP 403: playlists could not be read
          });
}

void App::topBarAction(int idx) {
    switch (idx) {
    case TopBack:
        if (m_stack.size() > 1) pop();
        else if (m_section != SecHome) switchSection(SecHome);
        break;
    case TopSearch: switchSection(SecSearch); break;
    case TopPlayer: openNowPlaying(); break;
    case TopSettings: switchSection(SecSettings); break;
    case TopAccount: openSetup(true); break;
    }
    m_area = Area::Content;
    m_volAdjust = false;
}

// ------------------------------------------------------------------ navigation

void App::startTransition(int dir) {
    if (!cfg.animations) return;
    m_transStart = nowMs();
    m_transDir = dir;
}

void App::push(ViewPtr v) {
    if (!v->modal()) startTransition(1);
    m_stack.push_back(v);
    if (!v->modal()) m_area = Area::Content;
    v->onShow(*this);
}

void App::pop() {
    if (m_stack.size() > 1) { m_stack.pop_back(); startTransition(-1); }
}

void App::switchSection(int idx) {
    if (idx != m_section || m_stack.size() > 1) startTransition(0);
    m_section = std::clamp(idx, 0, SecCount - 1);
    m_stack.clear();
    m_stack.push_back(m_roots[m_section]);
    m_area = Area::Content;
    m_stack.back()->onShow(*this);
}

void App::openNowPlaying(int mode) {
    npMode = mode;
    if (top() && top()->fullscreen()) return;
    push(m_roots[SecNowPlaying]);
}

void App::openSetup(bool accountsOnly) {
    if (top() && top()->modal()) return;
    push(makeSetupView(accountsOnly));
}

// ------------------------------------------------------------------ utilities

void App::workerLoop(bool local) {
    auto &q = local ? m_localJobs : m_jobs;
    auto &cv = local ? m_localCv : m_jobCv;
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(m_jobMtx);
            cv.wait(lk, [&] { return !m_workerRun || !q.empty(); });
            if (!m_workerRun) return;
            job = std::move(q.front());
            q.pop_front();
        }
        m_busy++;
        try {
            if (job.work) job.work();
        } catch (const std::exception &e) {
            ytm::logf("worker exception: %s", e.what());
        }
        m_busy--;
        if (job.done) {
            std::lock_guard<std::mutex> lk(m_jobMtx);
            m_done.push_back(std::move(job.done));
        }
    }
}

void App::async(std::function<void()> work, std::function<void()> done) {
    std::lock_guard<std::mutex> lk(m_jobMtx);
    m_jobs.push_back({std::move(work), std::move(done)});
    m_jobCv.notify_one();
}

void App::asyncLocal(std::function<void()> work, std::function<void()> done) {
    std::lock_guard<std::mutex> lk(m_jobMtx);
    m_localJobs.push_back({std::move(work), std::move(done)});
    m_localCv.notify_one();
}

void App::toast(const std::string &msg, u64 ms) {
    m_toast = msg;
    m_toastUntil = nowMs() + ms;
}

void App::menu(const std::string &title, std::vector<MenuOption> options) {
    if (options.empty()) return;
    m_menu.title = title;
    m_menu.opts = std::move(options);
    m_menu.sel = 0;
    m_menu.open = true;
}

std::string App::keyboard(const std::string &guide, const std::string &initial, bool url) {
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) return "";
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetGuideText(&kbd, guide.c_str());
    swkbdConfigSetInitialText(&kbd, initial.c_str());
    swkbdConfigSetStringLenMax(&kbd, url ? 256 : 120);
    if (url) swkbdConfigSetType(&kbd, SwkbdType_Normal);
    char out[512] = {0};
    Result rc = swkbdShow(&kbd, out, sizeof(out));
    swkbdClose(&kbd);
    if (R_FAILED(rc)) return "";
    return out;
}

void App::hit(int x, int y, int w, int h, std::function<void()> fn) {
    m_hits.push_back({SDL_Rect{x, y, w, h}, std::move(fn)});
}

void App::saveConfig() {
    if (service) {
        if (status.volume > 0.0f || !m_volumeDirty) cfg.volume = status.volume;
        YtmEqConfig eq{};
        if (R_SUCCEEDED(ytmcGetEq(&eq))) cfg.eq = eq;
        if (status.speed > 0) cfg.speed = status.speed;
    }
    cfg.save();
    if (service) ytmcReloadConfig();
    dl.setConfig(cfg);
}

void App::applyAppearance() {
    th = makeTheme(cfg.theme, cfg.accent);
    // Colours are read at draw time; only a language change needs the views
    // (which cache their labels) to be rebuilt.
    if (cfg.language != m_loadedLanguage) {
        m_loadedLanguage = cfg.language;
        i18n::load(cfg.language);
        m_rebuildPending = true;
    }
}

void App::setVolume(float v) {
    v = std::clamp(v, 0.0f, 1.0f);   // 100% = unity gain
    cfg.volume = v;
    status.volume = v;
    if (service) ytmcSetVolume(v);
    m_volumeDirty = true;
    m_volumeChanged = nowMs();
}

void App::reloadSession() {
    std::string hl = cfg.hl, gl = cfg.gl;
    auto name = std::make_shared<std::string>();
    auto photo = std::make_shared<std::string>();
    auto logged = std::make_shared<bool>(false);
    async([this, hl, gl, name, photo, logged] {
              yt.setLocale(hl, gl);
              yt.loadCookies(ytm::kCookieFile);
              *logged = yt.loggedIn();
              if (*logged) *name = yt.accountName(photo.get());
          },
          [this, name, photo, logged] {
              loggedIn = *logged;
              account = *name;
              accountPhoto = *photo;
              if (m_sessionLoaded) for (auto &r : m_roots) if (r) r->refresh(*this);
              m_sessionLoaded = true;
              reloadLibrary();
              exportOverlayLibrary();
          });
}

// Writes the playlist list for the Tesla overlay, one
// "kind<TAB>playlistId<TAB>title" line each: P/A YouTube Music playlists and
// albums, L local playlists, S Spotify playlists (copied to the SD card so the
// service can play them).
void App::exportOverlayLibrary() {
    std::string hl = cfg.hl, gl = cfg.gl;
    bool yt = loggedIn, spot = spotifyLoggedIn;
    std::vector<ytm::LocalPlaylist> local = m_localPls;
    async([this, hl, gl, yt, spot, local] {
        std::string out;
        auto clean = [](std::string s) {
            for (char &c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
            return s;
        };
        if (yt) {
            ytm::InnerTube t;
            t.setLocale(hl, gl);
            t.loadCookies(ytm::kCookieFile);
            const char *ids[] = {"FEmusic_liked_playlists", "FEmusic_liked_albums"};
            for (int k = 0; k < 2; k++) {
                ytm::Page p = t.browse(ids[k]);
                for (auto &s : p.shelves)
                    for (auto &i : s.items) {
                        std::string pid = i.playlistId;
                        if (pid.empty() && i.browseId.rfind("VL", 0) == 0) pid = i.browseId.substr(2);
                        if (pid.empty() || i.title.empty()) continue;
                        out += (k ? "A\t" : "P\t") + clean(pid) + "\t" + clean(i.title) + "\n";
                    }
            }
        }
        for (auto &pl : local) out += "L\t" + std::string(ytm::kLocalPlaylistPrefix) + pl.id + "\t" + clean(pl.name) + "\n";
        // Spotify playlists are copied at most every 6 hours: each one costs
        // several API calls and Spotify answers bursts with HTTP 429.
        static std::mutex spMtx;
        static std::string spLines;
        static int64_t spAt = 0;
        bool spFresh;
        { std::lock_guard<std::mutex> lk(spMtx); spFresh = !spLines.empty() && time(nullptr) - spAt < 6 * 3600; if (spFresh) out += spLines; }
        if (spot && !spFresh) {
            std::string lines;
            ytm::Page lib = sp.library();
            int n = 0;
            for (auto &s : lib.shelves)
                for (auto &i : s.items) {
                    if (!spotify::isSpotifyBrowse(i.browseId) || n >= 40) continue;
                    std::string sid = i.browseId.substr(strlen(spotify::kBrowsePrefix));
                    ytm::Page tp = sp.tracks(sid, i.title);
                    ytm::LocalPlaylist pl;
                    std::string safe;
                    for (char c : sid) if (isalnum((unsigned char)c)) safe += c;
                    pl.id = "sp_" + safe;
                    pl.name = i.title;
                    for (auto &ts : tp.shelves) for (auto &ti : ts.items) if (ti.playable()) { matcher.cached(ti); pl.items.push_back(ti); }
                    if (pl.items.empty() || !ytm::saveLocalPlaylist(pl)) continue;
                    lines += "S\t" + std::string(ytm::kLocalPlaylistPrefix) + pl.id + "\t" + clean(i.title) + "\n";
                    n++;
                }
            out += lines;
            if (lib.error.empty()) { std::lock_guard<std::mutex> lk(spMtx); spLines = lines; spAt = time(nullptr); }
        }
        std::string tmp = std::string(ytm::kOverlayLibFile) + ".tmp";
        if (FILE *f = fopen(tmp.c_str(), "wb")) {
            fwrite(out.data(), 1, out.size(), f);
            fclose(f);
            remove(ytm::kOverlayLibFile);
            rename(tmp.c_str(), ytm::kOverlayLibFile);
        }
    });
}

void App::signOutYouTube() {
    menu(T("login.signout_confirm"), {
        {T("dialog.yes"), [this] {
            remove(ytm::kCookieFile);
            async([] {},
                  [this] {
                      if (service) ytmcReloadConfig();
                      reloadSession();
                      toast(T("login.signed_out"));
                  });
        }},
        {T("dialog.no"), nullptr},
    });
}

void App::refreshHome() {
    if (m_roots.size() > SecHome && m_roots[SecHome]) m_roots[SecHome]->refresh(*this);
}

void App::openOffline(int chip) {
    switchSection(SecOffline);
    if (m_roots.size() > SecOffline && m_roots[SecOffline]) m_roots[SecOffline]->selectChip(*this, chip);
}

void App::refreshSpotifyViews() {
    if (m_roots.size() > SecSpotify && m_roots[SecSpotify]) m_roots[SecSpotify]->refresh(*this);
    if (m_libChip == 3) reloadLibrary();
}

bool App::ensureService() {
    if (service && ytmcIsActive()) return true;
    if (R_SUCCEEDED(ytmcInitialize())) { service = true; return true; }
    if (R_FAILED(ytmcLaunchSysmodule())) return false;
    for (int i = 0; i < 30; i++) {
        svcSleepThread(100'000'000ULL);
        if (R_SUCCEEDED(ytmcInitialize())) { service = true; return true; }
    }
    return false;
}

void App::pollStatus() {
    u64 t = nowMs();
    if (!service) {
        if (t - m_lastServiceTry > 3000) {
            m_lastServiceTry = t;
            service = R_SUCCEEDED(ytmcInitialize());
        }
    }
    if (t - m_lastStatus < 200) return;
    m_lastStatus = t;
    if (service && R_FAILED(ytmcGetStatus(&status))) { ytmcExit(); service = false; }
    if (!service) { status = {}; status.queue_index = -1; status.volume = cfg.volume; }
    // Persist volume changes once they settle (not on every step).
    if (m_volumeDirty && t - m_volumeChanged > 1500) { m_volumeDirty = false; cfg.save(); }
    appletSetMediaPlaybackState(service && status.state == YtmState_Playing);

    u32 strength = 0;
    NifmInternetConnectionType type;
    NifmInternetConnectionStatus st;
    online = R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &st)) && st == NifmInternetConnectionStatus_Connected;
    // Back online after being offline: sign-in and library were not loaded, retry them.
    if (online && !m_wasOnline && m_sessionLoaded && !loggedIn) reloadSession();
    // Crashed last time: offer a bug report (once).
    if (!m_crashChecked && m_sessionLoaded && cfg.setupDone) {
        m_crashChecked = true;
        std::string text;
        if (crash::pending(text)) {
            ytm::logf("previous run crashed:\n%s", text.c_str());
            menu(T("crash.title"), {{T("bug.title"), [this] { push(makeBugReportView(*this)); crash::archive(); }},
                                    {T("dialog.cancel"), [] { crash::archive(); }}});
        }
    }
    // Once per start: look for a new release in the background.
    if (!m_autoUpdateChecked && online && m_sessionLoaded && cfg.setupDone && cfg.autoUpdateCheck) {
        m_autoUpdateChecked = true;
        checkForUpdate(true);
    }
    if (online != m_wasOnline && m_sessionLoaded) toast(T(online ? "status.back_online" : "status.offline_toast"));
    m_wasOnline = online;

    // Lyrics follow the current track.
    if (status.queue_index >= 0 && status.track.title[0]) {
        std::string key = std::string(status.track.id) + "|" + status.track.title;
        if (key != m_lyricsKey && (status.duration_ms || status.track.duration_ms || status.state == YtmState_Playing)) {
            m_lyricsKey = key;
            lyrics = Lyrics{};
            lyrics.key = key;
            lyricsLoading = true;
            YtmTrack track = status.track;
            if (!track.duration_ms) track.duration_ms = status.duration_ms;
            auto res = std::make_shared<Lyrics>();
            async([this, track, res] { *res = fetchLyrics(yt, track); },
                  [this, key, res] {
                      if (key != m_lyricsKey) return;
                      lyrics = std::move(*res);
                      lyrics.key = key;
                      lyricsLoading = false;
                  });
        }
    }
}

void App::likeCurrent() {
    // Toggles the song in the Favorites playlist; the service also likes it
    // on YouTube Music when signed in.
    if (!service || status.queue_index < 0) return;
    bool on = !status.liked;
    if (R_FAILED(ytmcSetLiked(on))) { toast(T("toast.failed")); return; }
    status.liked = on;
    toast(T(on ? "toast.liked" : "toast.unliked"));
    localPlaylistsChanged();
}

// ------------------------------------------------------------------ updates

void App::checkForUpdate(bool automatic) {
    if (cfg.updateRepo.empty()) { if (!automatic) toast(T("update.no_source")); return; }
    if (!automatic) toast(T("update.checking"));
    auto rel = std::make_shared<updater::Release>();
    std::string repo = cfg.updateRepo;
    bool nightly = cfg.updateChannel == "nightly";
    async([rel, repo, nightly] { *rel = updater::checkLatest(repo, APP_VERSION_STR, nightly); },
          [this, rel, automatic] {
              if (!rel->error.empty()) { if (!automatic) toast(T("update.failed") + ": " + rel->error); return; }
              if (!rel->newer) { if (!automatic) toast(T("update.latest") + " (v" APP_VERSION_STR ")"); return; }
              auto showNotes = [this, rel] {
              // Show what's new (release notes), A installs.
              push(makeUpdateView(rel, [this, rel] {
                       toast(T("update.downloading"));
                       auto err = std::make_shared<std::string>();
                       auto ok = std::make_shared<bool>(false);
                       async([rel, err, ok] { *ok = updater::install(*rel, *err); },
                             [this, err, ok] {
                                 if (!*ok) { toast(T("update.failed") + ": " + *err); return; }
                                 // Restart the service so the new one runs now.
                                 if (service) { ytmcShutdown(); ytmcExit(); service = false; svcSleepThread(1'500'000'000ULL); }
                                 ensureService();
                                 // Close the app: the new .nro is swapped in on exit
                                 // (and at the next start, if the exit is cut short).
                                 ytm::logf("update installed: closing the app");
                                 m_quit = true;
                             });
                   }));
              };
              if (!automatic) { showNotes(); return; }
              // Found by the automatic check: ask first.
              if (m_menu.open) { toast(T("update.available") + " " + rel->tag); return; }
              menu(T("update.available") + " " + rel->tag + "  (v" APP_VERSION_STR ")",
                   {{T("update.show"), showNotes}, {T("update.later"), nullptr}});
          });
}

// ------------------------------------------------------------------ playback

void App::playItems(const std::vector<ytm::Item> &items, int start, bool shuffle) {
    for (auto &it : items)
        if (it.needsMatch()) { playSpotify(items, start, shuffle); return; }
    m_spotifyGen++;            // cancels a Spotify queue that is still being matched
    queueTracks(items, start, shuffle);
}

void App::queueTracks(const std::vector<ytm::Item> &items, int start, bool shuffle) {
    if (!ensureService()) { toast(T("toast.service_missing")); return; }
    std::vector<YtmTrack> tracks;
    int startIdx = 0;
    // Only playable items; keep at most YTM_QUEUE_MAX around the start.
    std::vector<int> idx;
    for (int i = 0; i < (int)items.size(); i++) if (items[i].playable()) idx.push_back(i);
    if (idx.empty()) { toast(T("toast.nothing_to_play")); return; }
    int first = 0;
    for (int k = 0; k < (int)idx.size(); k++) if (idx[k] == start) { startIdx = k; break; }
    if ((int)idx.size() > YTM_QUEUE_MAX) { first = std::max(0, startIdx - 50); startIdx -= first; }
    for (int k = first; k < (int)idx.size() && (int)tracks.size() < YTM_QUEUE_MAX; k++) tracks.push_back(items[idx[k]].toTrack());
    ytmcSetShuffle(shuffle);
    if (shuffle) startIdx = (int)(randomGet64() % tracks.size());
    ytmcSetQueue(tracks.data(), (u32)tracks.size(), (u32)startIdx);
    ytmcPlay();
}

void App::playRadio(const ytm::Item &seed) {
    if (seed.videoId.empty() && seed.playlistId.empty()) { if (seed.playable()) playItems({seed}, 0); return; }
    if (!seed.localPath.empty() && seed.videoId.empty()) { playItems({seed}, 0); return; }
    // Start the seed immediately, then replace the queue with the radio.
    if (!seed.videoId.empty()) playItems({seed}, 0);
    toast(T("toast.loading_radio"));
    auto items = std::make_shared<std::vector<ytm::Item>>();
    auto err = std::make_shared<std::string>();
    async([this, seed, items, err] { *items = yt.watchPlaylist(seed.videoId, seed.playlistId, seed.params, err.get()); },
          [this, seed, items, err] {
              if (items->empty()) { toast(T("toast.radio_failed") + ": " + *err); return; }
              if (!seed.videoId.empty()) {
                  // Seed is already playing: append the rest after it.
                  std::vector<YtmTrack> rest;
                  for (auto &it : *items) if (it.videoId != seed.videoId) rest.push_back(it.toTrack());
                  if (!rest.empty()) ytmcAppendQueue(rest.data(), (u32)std::min<size_t>(rest.size(), YTM_QUEUE_MAX - 1));
              } else {
                  playItems(*items, 0);
              }
          });
}

void App::enqueue(const std::vector<ytm::Item> &items) {
    if (!ensureService()) { toast(T("toast.service_missing")); return; }
    bool match = false;
    for (auto &i : items) match |= i.needsMatch();
    if (match) {
        auto list = std::make_shared<std::vector<ytm::Item>>(items.begin(), items.begin() + std::min<size_t>(items.size(), 50));
        toast(T("spotify.matching"));
        async([this, list] {
                  for (auto &i : *list) if (i.needsMatch()) matcher.match(yt, i);
                  matcher.flush();
              },
              [this, list] {
                  std::vector<ytm::Item> ok;
                  for (auto &i : *list) if (!i.needsMatch() && !i.videoId.empty()) ok.push_back(i);
                  for (auto &i : *list) if (!i.localPath.empty() && i.videoId.empty()) ok.push_back(i);
                  if (ok.empty()) { toast(T("spotify.no_match")); return; }
                  enqueue(ok);
              });
        return;
    }
    std::vector<YtmTrack> t;
    for (auto &i : items) if (i.playable()) t.push_back(i.toTrack());
    if (t.empty()) return;
    ytmcAppendQueue(t.data(), (u32)t.size());
    toast(i18n::trf("toast.added_queue", std::to_string(t.size())));
}

void App::playCollection(const ytm::Item &item, bool shuffle) {
    if (item.browseId.rfind("nx:local:", 0) == 0) {
        std::string rest = item.browseId.substr(9);
        size_t c = rest.find(':');
        auto songs = DownloadManager::musicGroupSongs(rest.substr(0, c), rest.substr(c + 1));
        if (songs.empty()) { toast(T("toast.nothing_to_play")); return; }
        playItems(songs, 0, shuffle);
        return;
    }
    if (item.browseId.rfind("lp:", 0) == 0) {
        ytm::LocalPlaylist pl;
        if (!ytm::loadLocalPlaylist(item.browseId.substr(3), pl) || pl.items.empty()) { toast(T("toast.nothing_to_play")); return; }
        playItems(pl.items, 0, shuffle);
        return;
    }
    toast(T("status.loading"));
    if (spotify::isSpotifyBrowse(item.browseId)) {
        auto page = std::make_shared<ytm::Page>();
        std::string id = item.browseId.substr(strlen(spotify::kBrowsePrefix));
        async([this, id, page] { *page = sp.tracks(id); },
              [this, page, shuffle] {
                  if (page->shelves.empty() || page->shelves[0].items.empty()) {
                      toast(page->ok() ? T("toast.nothing_to_play") : page->error);
                      return;
                  }
                  playSpotify(page->shelves[0].items, 0, shuffle);
              });
        return;
    }
    auto items = std::make_shared<std::vector<ytm::Item>>();
    async([this, item, items] {
              if (!item.browseId.empty()) {
                  ytm::Page p = yt.browse(item.browseId, item.params);
                  for (auto &s : p.shelves) for (auto &i : s.items) if (i.playable()) items->push_back(i);
              }
              if (items->empty() && !item.playlistId.empty()) *items = yt.watchPlaylist("", item.playlistId);
          },
          [this, items, shuffle] {
              if (items->empty()) { toast(T("toast.nothing_to_play")); return; }
              playItems(*items, 0, shuffle);
          });
}

void App::downloadCollection(const ytm::Item &item) {
    // Works for YouTube Music albums/playlists, Spotify playlists (songs are
    // matched to YouTube Music first) and playlists made in NXMusic.
    auto items = std::make_shared<std::vector<ytm::Item>>();
    toast(T("toast.download_preparing"));
    async([this, item, items] {
              std::vector<ytm::Item> all;
              if (item.browseId.rfind("lp:", 0) == 0) {
                  ytm::LocalPlaylist pl;
                  if (ytm::loadLocalPlaylist(item.browseId.substr(3), pl)) all = pl.items;
              } else if (spotify::isSpotifyBrowse(item.browseId)) {
                  ytm::Page p = sp.tracks(item.browseId.substr(strlen(spotify::kBrowsePrefix)), item.title);
                  for (auto &s : p.shelves) for (auto &i : s.items) all.push_back(i);
              } else {
                  ytm::Page p = yt.browse(item.browseId, item.params);
                  for (auto &s : p.shelves) for (auto &i : s.items) all.push_back(i);
              }
              bool matched = false;
              for (auto &i : all) {
                  if (!i.localPath.empty() && i.videoId.empty()) continue;   // already on the SD card
                  if (i.needsMatch()) { matcher.match(yt, i); matched = true; }
                  if (!i.videoId.empty()) items->push_back(i);
              }
              if (matched) matcher.flush();
          },
          [this, items] {
              int n = 0;
              for (auto &i : *items) if (!DownloadManager::isDownloaded(i.videoId)) { dl.enqueue(i); n++; }
              toast(i18n::trf("toast.downloads_queued", std::to_string(n)));
          });
}

void App::openItem(const ytm::Item &item, const std::vector<ytm::Item> *context, int index, bool radio) {
    using ytm::ItemType;
    if (item.type == ItemType::Radio && item.videoId.empty()) { playRadio(item); return; }
    if (item.playable()) {
        if (radio && !item.videoId.empty() && item.localPath.empty()) playRadio(item);
        else if (context) playItems(*context, index);
        else playItems({item}, 0);
        return;
    }
    if (spotify::isSpotifyBrowse(item.browseId)) {
        push(makeSpotifyPlaylistView(item.title, item.browseId.substr(strlen(spotify::kBrowsePrefix))));
        return;
    }
    if (item.browseId.rfind("lp:", 0) == 0) { push(makeLocalPlaylistView(item.title, item.browseId.substr(3))); return; }
    if (item.browseId.rfind("nx:localcat:", 0) == 0) {   // SD card: list of folders / artists / albums
        push(makeLocalCategoryView(item.title, item.browseId.substr(12)));
        return;
    }
    if (item.browseId.rfind("nx:local:", 0) == 0) {   // SD card music: a folder / artist / album
        std::string rest = item.browseId.substr(9);
        size_t c = rest.find(':');
        push(makeLocalGroupView(item.title, rest.substr(0, c), rest.substr(c + 1)));
        return;
    }
    if (!item.browseId.empty()) { push(makeBrowseView(item.title, item.browseId, item.params)); return; }
    if (!item.playlistId.empty()) { playRadio(item); return; }
    toast(T("toast.unsupported"));
}

// ------------------------------------------------------- local playlists

// Cover for a playlist on the SD card: a 2x2 collage of its first distinct
// song covers ("collage:a|b|c|d", drawn by Gfx::image). Cached per id.
std::string App::playlistCover(const std::string &id) {
    std::lock_guard<std::mutex> lk(m_plCoverMtx);   // also called from page loaders (worker threads)
    auto it = m_plCovers.find(id);
    if (it != m_plCovers.end()) return it->second;
    std::string out;
    ytm::LocalPlaylist pl;
    if (ytm::loadLocalPlaylist(id, pl) && !pl.cover.empty()) out = pl.cover;
    else if (!pl.id.empty()) {
        std::vector<std::string> th;
        for (auto &s : pl.items) {
            if (s.thumb.empty() || std::find(th.begin(), th.end(), s.thumb) != th.end()) continue;
            th.push_back(s.thumb);
            if (th.size() == 4) break;
        }
        if (th.size() >= 4) { out = "collage:"; for (size_t i = 0; i < 4; i++) out += (i ? "|" : "") + th[i]; }
        else if (!th.empty()) out = th[0];
    }
    m_plCovers[id] = out;
    return out;
}

void App::localPlaylistsChanged() {
    m_localPls = ytm::listLocalPlaylists();
    { std::lock_guard<std::mutex> lk(m_plCoverMtx); m_plCovers.clear(); }
    exportOverlayLibrary();
}

void App::importM3uMenu() {
    auto files = m3u::findFiles();
    if (files.empty()) { toast(i18n::trf("m3u.none", ytm::kMusicDir)); return; }
    std::vector<MenuOption> o;
    for (auto &f : files) {
        std::string shown = f.substr(f.rfind('/') + 1);
        o.push_back({shown, [this, f] {
            std::string name;
            std::vector<ytm::Item> items;
            if (!m3u::importFile(f, name, items)) { toast(T("m3u.failed")); return; }
            std::string id = ytm::createLocalPlaylist(name);
            ytm::LocalPlaylist pl;
            if (id.empty() || !ytm::loadLocalPlaylist(id, pl)) { toast(T("toast.failed")); return; }
            pl.items = items;
            ytm::saveLocalPlaylist(pl);
            localPlaylistsChanged();
            toast(i18n::trf("m3u.imported", name + " (" + std::to_string(items.size()) + ")"));
        }});
    }
    o.push_back({T("dialog.cancel"), nullptr});
    menu(T("m3u.import"), o);
}

void App::shareItem(const ytm::Item &item) {
    if (item.videoId.empty()) { toast(T("share.unavailable")); return; }
    push(makeShareView(item));
}

void App::newLocalPlaylist(const ytm::Item *first) {
    std::string name = keyboard(T("playlist.name"), "");
    if (name.empty()) return;
    std::string id = ytm::createLocalPlaylist(name);
    if (id.empty()) { toast(T("toast.failed")); return; }
    if (first) {
        ytm::Item it = *first;
        it.params.clear();
        ytm::addToLocalPlaylist(id, it);
        toast(i18n::trf("playlist.added", name));
    } else {
        toast(i18n::trf("playlist.created", name));
    }
    localPlaylistsChanged();
}

void App::addToPlaylistMenu(const ytm::Item &item) {
    std::vector<MenuOption> opts;
    opts.push_back({T("playlist.new"), [this, item] { newLocalPlaylist(&item); }});
    for (auto &pl : m_localPls) {
        std::string id = pl.id, name = pl.name;
        opts.push_back({name, [this, id, name, item] {
            ytm::Item it = item;
            it.params.clear();
            if (ytm::addToLocalPlaylist(id, it)) { toast(i18n::trf("playlist.added", name)); std::lock_guard<std::mutex> lk(m_plCoverMtx); m_plCovers.erase(id); }
            else toast(T("toast.failed"));
        }});
    }
    opts.push_back({T("dialog.cancel"), nullptr});
    menu(T("playlist.add_to"), opts);
}

void App::itemMenu(const ytm::Item &item, const std::vector<ytm::Item> *context, int index) {
    using ytm::ItemType;
    std::vector<MenuOption> opts;
    std::vector<ytm::Item> ctx = context ? *context : std::vector<ytm::Item>{};
    if (item.playable()) {
        opts.push_back({T("action.play"), [this, item, ctx, index] { if (!ctx.empty()) playItems(ctx, index); else playItems({item}, 0); }});
        opts.push_back({T("action.add_queue"), [this, item] { enqueue({item}); }});
        opts.push_back({T("playlist.add_to"), [this, item] { addToPlaylistMenu(item); }});
        if (item.params.rfind("lp:", 0) == 0) {
            // params = "lp:<playlist id>#<index>" for songs shown in a local playlist
            std::string ref = item.params.substr(3);
            size_t hash = ref.rfind('#');
            if (hash != std::string::npos) {
                std::string id = ref.substr(0, hash);
                int idx = atoi(ref.c_str() + hash + 1);
                opts.push_back({T("playlist.remove_from"), [this, id, idx] {
                    if (ytm::removeFromLocalPlaylist(id, idx)) { toast(T("toast.deleted")); if (auto v = top()) v->refresh(*this); localPlaylistsChanged(); }
                }});
            }
        }
        if (!item.videoId.empty()) opts.push_back({T("action.radio"), [this, item] { playRadio(item); }});
        if (!item.videoId.empty()) opts.push_back({T("share.title"), [this, item] { shareItem(item); }});
        if (!item.videoId.empty() && !DownloadManager::isDownloaded(item.videoId))
            opts.push_back({T("action.download"), [this, item] { dl.enqueue(item); toast(T("toast.download_queued")); }});
        if (!item.videoId.empty() && DownloadManager::isDownloaded(item.videoId))
            opts.push_back({T("action.delete_download"), [this, item] {
                DownloadManager::remove(item.videoId);
                toast(T("toast.deleted"));
                if (auto v = top()) v->refresh(*this);
            }});
        if (!item.videoId.empty() && loggedIn)
            opts.push_back({T("action.like"), [this, item] {
                auto ok = std::make_shared<bool>(false);
                async([this, item, ok] { *ok = yt.rate(item.videoId, true); },
                      [this, ok] { toast(*ok ? T("toast.liked") : T("toast.failed")); });
            }});
    } else {
        if (!item.browseId.empty()) opts.push_back({T("action.open"), [this, item] { openItem(item); }});
        if (item.browseId.rfind("nx:localcat:", 0) == 0) {   // Folders / Artists / Albums: only open
            opts.push_back({T("dialog.cancel"), nullptr});
            menu(item.title, opts);
            return;
        }
        bool localGroup = item.browseId.rfind("nx:local:", 0) == 0;
        if (item.type == ItemType::Album || item.type == ItemType::Playlist || item.type == ItemType::Radio || localGroup) {
            opts.push_back({T("action.play"), [this, item] { if (item.type == ItemType::Radio) playRadio(item); else playCollection(item, false); }});
            opts.push_back({T("action.shuffle"), [this, item] { playCollection(item, true); }});
        }
        if (item.browseId.rfind("lp:", 0) == 0) {
            std::string id = item.browseId.substr(3), name = item.title;
            opts.push_back({T("playlist.rename"), [this, id, name] {
                std::string n = keyboard(T("playlist.name"), name);
                if (n.empty()) return;
                ytm::LocalPlaylist pl;
                if (ytm::loadLocalPlaylist(id, pl)) { pl.name = n; ytm::saveLocalPlaylist(pl); localPlaylistsChanged(); }
            }});
            opts.push_back({T("m3u.export"), [this, id] {
                ytm::LocalPlaylist pl;
                std::string path = ytm::loadLocalPlaylist(id, pl) ? m3u::exportPlaylist(pl) : "";
                toast(path.empty() ? T("toast.failed") : i18n::trf("m3u.exported", path));
            }});
            opts.push_back({T("playlist.delete"), [this, id, name] {
                menu(name, {{T("playlist.delete"), [this, id] {
                                 ytm::deleteLocalPlaylist(id);
                                 toast(T("toast.deleted"));
                                 localPlaylistsChanged();
                             }},
                            {T("dialog.cancel"), nullptr}});
            }});
        }
        if ((item.type == ItemType::Album || item.type == ItemType::Playlist) && !item.browseId.empty() && !localGroup)
            opts.push_back({T("action.download_all"), [this, item] { downloadCollection(item); }});
        if (!item.playlistId.empty() && item.type != ItemType::Radio)
            opts.push_back({T("action.radio"), [this, item] { ytm::Item r = item; r.type = ItemType::Radio; playRadio(r); }});
    }
    opts.push_back({T("dialog.cancel"), nullptr});
    menu(item.title, opts);
}

// ------------------------------------------------------------------ drawing

void App::drawFocus(int x, int y, int w, int h, int radius) {
    Color c = th.focus.withAlpha((uint8_t)(170 + 85 * pulse));
    // Leave a small gap so the ring never paints over the focused element.
    gfx.rrectOutline(x - 6, y - 6, w + 12, h + 12, radius + 6, 4, c);
}

// Draws `fn` (which renders something cover-fitted to w x h) blurred over the
// whole screen, or into `dst`. Blur = a chain of half-size render targets down
// and back up with linear filtering (cheap enough for video wallpapers).
bool App::drawBlurred(int level, const std::function<bool(int, int)> &fn, const SDL_Rect *dst, bool additive) {
    if (level <= 0) {
        if (!dst) return fn(kScreenW, kScreenH);
        SDL_Rect vp{};
        SDL_RenderGetViewport(m_renderer, &vp);
        SDL_RenderSetViewport(m_renderer, dst);
        bool ok = fn(dst->w, dst->h);
        SDL_RenderSetViewport(m_renderer, &vp);
        return ok;
    }
    // Levels are spread over at most 4 halvings (smallest 80x45) plus extra
    // passes at that size; going smaller makes the upscale look blocky.
    int lv = std::clamp(level, 1, 6);
    int downs = std::min(lv, 3) + 1;          // m_blur[0..downs-1]: 640x360 .. 80x45
    int extra = std::max(0, lv - 3) * 2;      // extra blur passes on the smallest texture
    int ow = 1280, oh = 720;
    if ((int)m_blur.size() < downs + 1) m_blur.resize(downs + 1, nullptr);
    for (int i = 0; i <= downs; i++) {
        int k = i < downs ? i : downs - 1;    // last slot: ping-pong copy of the smallest
        int w = std::max(4, ow >> (k + 1)), h = std::max(4, oh >> (k + 1));
        int tw = 0, th2 = 0;
        if (m_blur[i]) SDL_QueryTexture(m_blur[i], nullptr, nullptr, &tw, &th2);
        if (m_blur[i] && (tw != w || th2 != h)) { SDL_DestroyTexture(m_blur[i]); m_blur[i] = nullptr; }
        if (!m_blur[i]) {
            m_blur[i] = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, w, h);
            if (!m_blur[i]) return fn(kScreenW, kScreenH);
            SDL_SetTextureScaleMode(m_blur[i], SDL_ScaleModeLinear);
        }
    }
    float sx = 1, sy = 1;
    SDL_RenderGetScale(m_renderer, &sx, &sy);
    SDL_Texture *prevTarget = SDL_GetRenderTarget(m_renderer);
    auto target = [&](SDL_Texture *t) {
        SDL_SetRenderTarget(m_renderer, t);
        SDL_RenderSetScale(m_renderer, 1, 1);
    };
    // Draw `src` into the current target as the average of four diagonal
    // sub-pixel taps (a tent filter), so every step blurs instead of just scaling.
    // Each tap adds a quarter of the source (rgb and alpha) onto a cleared target,
    // so transparent glow layers and opaque wallpapers both average exactly.
    static const SDL_BlendMode kSum = SDL_ComposeCustomBlendMode(
        SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
        SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
    auto blurCopy = [&](SDL_Texture *src, SDL_Texture *dstTex, float off) {
        int w, h;
        SDL_QueryTexture(dstTex, nullptr, nullptr, &w, &h);
        target(dstTex);
        SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 0);
        SDL_RenderClear(m_renderer);
        static const float ox[4] = {-1, 1, -1, 1}, oy[4] = {-1, -1, 1, 1};
        SDL_SetTextureBlendMode(src, kSum);
        SDL_SetTextureColorMod(src, 64, 64, 64);
        SDL_SetTextureAlphaMod(src, 64);
        for (int k = 0; k < 4; k++) {
            // Each tap is stretched by `off` on every side, so after the shift it
            // still covers the whole target (no dark, under-weighted borders).
            SDL_FRect r{ox[k] * off - off, oy[k] * off - off, w + 2 * off, h + 2 * off};
            SDL_RenderCopyF(m_renderer, src, nullptr, &r);
        }
        SDL_SetTextureColorMod(src, 255, 255, 255);
        SDL_SetTextureAlphaMod(src, 255);
        SDL_SetTextureBlendMode(src, SDL_BLENDMODE_NONE);
    };
    target(m_blur[0]);
    SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, additive ? 0 : 255);
    SDL_RenderClear(m_renderer);
    bool ok = fn(ow >> 1, oh >> 1);
    if (ok) {
        for (int i = 1; i < downs; i++) blurCopy(m_blur[i - 1], m_blur[i], 0.75f);
        SDL_Texture *a = m_blur[downs - 1], *b = m_blur[downs];
        for (int i = 0; i < extra; i++) { blurCopy(a, b, 1.0f); std::swap(a, b); }
        if (a != m_blur[downs - 1]) blurCopy(a, m_blur[downs - 1], 0.5f);
        for (int i = downs - 2; i >= 0; i--) blurCopy(m_blur[i + 1], m_blur[i], 0.75f);
    }
    SDL_SetRenderTarget(m_renderer, prevTarget);
    SDL_RenderSetScale(m_renderer, sx, sy);
    if (ok) {
        SDL_SetTextureBlendMode(m_blur[0], additive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_NONE);
        SDL_RenderCopy(m_renderer, m_blur[0], nullptr, dst);
    }
    return ok;
}

void App::drawSpinner(int cx, int cy, int r) {
    float t = nowMs() / 1000.0f * 6.0f;
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4;
        int alpha = 60 + (int)(195 * std::fmod((i - t) / 8.0f + 100.0f, 1.0f));
        gfx.circle(cx + (int)(std::cos(a) * r), cy + (int)(std::sin(a) * r), std::max(2, r / 5), th.text.withAlpha((uint8_t)alpha));
    }
}

// Signed in but the account name / picture request failed (network not up
// yet, a hiccup): ask again every 20 s until it works.
void App::retryAccountInfo() {
    if (!loggedIn || !accountPhoto.empty() || m_accountRetrying || nowMs() - m_accountTry < 20000) return;
    m_accountTry = nowMs();
    m_accountRetrying = true;
    auto name = std::make_shared<std::string>();
    auto photo = std::make_shared<std::string>();
    async([this, name, photo] { *name = yt.accountName(photo.get()); },
          [this, name, photo] {
              m_accountRetrying = false;
              if (!name->empty()) account = *name;
              if (!photo->empty()) accountPhoto = *photo;
              ytm::logf("account info retry: %s", photo->empty() ? "no picture" : "ok");
          });
}

// accent == "cover": follow the most vivid colour of the playing song's cover.
void App::updateCoverAccent() {
    if (cfg.accent != "cover") return;
    Color target = accentColor("red"), c;
    if (status.queue_index >= 0 && status.track.thumb[0]) {
        std::string src = status.track.thumb;
        if (gfx.imageVivid(src, c)) target = c;
        else if (!gfx.imageColor(src, c)) gfx.image(src, -100, -100, 1, 1, th.surface);   // make sure it is loading
    }
    auto step = [](uint8_t a, uint8_t b) { int d = (int)b - a; return (uint8_t)(a + (d > 0 ? std::max(1, d / 8) : d < 0 ? std::min(-1, d / 8) : 0)); };
    th.accent = Color{step(th.accent.r, target.r), step(th.accent.g, target.g), step(th.accent.b, target.b), 255};
    int lum = (th.accent.r * 299 + th.accent.g * 587 + th.accent.b * 114) / 1000;
    th.accentText = lum > 150 ? rgb(0x0B0B0B) : rgb(0xFFFFFF);
}

void App::draw() {
    m_hits.clear();
    // UI scale applies to the main shell; full-screen pages (setup, player)
    // are designed for the native 1280x720 canvas.
    {
        ViewPtr tv = top();
        bool native = tv && tv->modal();
        float sc = native ? 1.0f : std::clamp(cfg.uiScale, 80, 130) / 100.0f;
        m_frameScale = sc;
        gfx.setScale(sc);
        setLayout((int)std::lround(1280 / sc), (int)std::lround(720 / sc));
    }
    updateCoverAccent();
    retryAccountInfo();
    SDL_SetRenderDrawColor(m_renderer, th.bg.r, th.bg.g, th.bg.b, 255);
    SDL_RenderClear(m_renderer);
    // Custom wallpaper: panels become see-through so it shows between them.
    // A full-screen player paints its own backdrop over everything: skip the
    // wallpaper (and its blur) there, which also lets a video wallpaper pause.
    ViewPtr tv0 = top();
    bool hidden = tv0 && tv0->coversBackground() && !m_transStart;
    bool wall = !hidden && drawBlurred(cfg.backgroundBlur, [this](int w, int h) { return bg.draw(m_renderer, w, h); });
    if (wall) gfx.rect(0, 0, kScreenW, kScreenH, Color{0, 0, 0, (uint8_t)(cfg.backgroundDim * 255 / 100)});
    Color panelSolid = th.panel;
    if (wall) th.panel = th.panel.withAlpha(th.light ? 215 : 190);
    ViewPtr v = top();
    // Page transition: the new page is drawn into a texture that slides and
    // fades in (Settings > Appearance > Animations).
    float tt = m_transStart ? (float)(nowMs() - m_transStart) / kTransMs : 1.0f;
    bool anim = tt < 1.0f && v && !v->modal();
    if (!anim) m_transStart = 0;
    auto beginAnim = [&]() {
        if (!anim) return;
        SDL_Renderer *r = m_renderer;
        if (!m_transRt) {
            m_transRt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 1280, 720);
            if (m_transRt) SDL_SetTextureBlendMode(m_transRt, SDL_BLENDMODE_BLEND);
        }
        if (!m_transRt || SDL_SetRenderTarget(r, m_transRt) != 0) { anim = false; return; }
        SDL_SetRenderDrawColor(r, 0, 0, 0, 0);
        SDL_RenderClear(r);
        gfx.setScale(m_frameScale);
    };
    auto endAnim = [&](const SDL_Rect *clipPx) {
        if (!anim) return;
        SDL_Renderer *r = m_renderer;
        SDL_SetRenderTarget(r, nullptr);
        float e = 1 - (1 - tt) * (1 - tt) * (1 - tt);   // ease out
        SDL_RenderSetScale(r, 1, 1);
        if (clipPx) SDL_RenderSetClipRect(r, clipPx);
        SDL_SetTextureAlphaMod(m_transRt, (uint8_t)(255 * e));
        int off = (int)((1 - e) * 48);
        SDL_Rect dst{m_transDir > 0 ? off : m_transDir < 0 ? -off : 0, m_transDir == 0 ? off / 2 : 0, 1280, 720};
        SDL_RenderCopy(r, m_transRt, nullptr, &dst);
        SDL_RenderSetClipRect(r, nullptr);
        gfx.setScale(m_frameScale);
    };
    if (v && v->modal()) {
        v->draw(*this, 0);
    } else if (v && v->fullscreen()) {
        beginAnim();
        v->draw(*this, 0);
        endAnim(nullptr);
        drawPlayerBar();
        drawFooter();
    } else {
        drawSidebar();
        gfx.rrect(kMainX, kMainY, kMainW, kPanelBottom - kMainY, 12, th.panel);
        drawTopBar();
        if (v) {
            beginAnim();
            int contentTop = kMainY + kTopBarH + 6;
            if (v->showHeader()) {
                drawHeader(*v);
                contentTop += v->chips().empty() ? 60 : 114;   // room for the focus ring below the chips
            }
            v->draw(*this, contentTop);
            float s = m_frameScale;
            SDL_Rect clipPx{(int)(kMainX * s), (int)((kMainY + kTopBarH) * s), (int)(kMainW * s), (int)((kPanelBottom - kMainY - kTopBarH) * s)};
            endAnim(&clipPx);
        }
        drawPlayerBar();
        drawFooter();
    }
    th.panel = panelSolid;
    drawToast();
    if (m_menu.open) drawMenu();
    drawSplash();
}

void App::applyBackground() {
    if (cfg.background.empty()) bg.clear();
    else bg.load(std::string(ytm::kBackgroundDir) + "/" + cfg.background);
}

void App::drawSplash() {
    u64 t = nowMs();
    if (t >= m_splashUntil) return;
    u64 left = m_splashUntil - t;
    uint8_t a = left > 350 ? 255 : (uint8_t)(255 * left / 350);
    gfx.rect(0, 0, kScreenW, kScreenH, Color{0, 0, 0, a});
    int wh = 110, ww = kWordW * wh / kWordH;
    gfx.asset("wordmark.png", (kScreenW - ww) / 2, (kScreenH - wh) / 2, ww, wh, Color{255, 255, 255, a});
}

void App::drawSidebar() {
    bool sideFocus = m_area == Area::Sidebar;
    // Panel 1: brand + Home / Search
    gfx.rrect(kGap, kGap, kSidebarW - 2 * kGap, kNavPanelH, 12, th.panel);
    int ww = kWordW * 36 / kWordH;
    gfx.asset("wordmark.png", 26, 22, ww, 36, th.text);
    for (int i = 0; i < kNavCount; i++) {
        int y = 68 + i * 42;
        bool active = m_section == kNav[i].sec;
        bool foc = sideFocus && m_sideSel == i;
        if (foc || active) gfx.rrect(18, y, kSidebarW - 52, 38, 8, foc ? th.surfaceHi : th.surface);
        if (active) gfx.rrect(18, y + 9, 4, 20, 2, th.accent);
        Color c = active || foc ? th.text : th.textDim;
        gfx.icon(kNav[i].icon, 32, y + 6, 26, active ? th.accent : c);
        gfx.text(T(kNav[i].key), 72, y + 7, 20, c, kSidebarW - 100);
        if (foc) drawFocus(18, y, kSidebarW - 52, 38, 8);
        int sec = kNav[i].sec, idx = i;
        hit(18, y, kSidebarW - 52, 38, [this, sec, idx] { m_sideSel = idx; switchSection(sec); });
    }

    // Panel 2: library
    int py = kGap + kNavPanelH + kGap, ph = kPanelBottom - py;
    gfx.rrect(kGap, py, kSidebarW - 2 * kGap, ph, 12, th.panel);
    gfx.icon(Gfx::Icon::Library, 28, py + 16, 24, th.textDim);
    gfx.text(T("nav.library"), 64, py + 15, 20, th.textDim, 200);
    hit(18, py + 8, 240, 36, [this] { switchSection(SecLibrary); });

    // chips, wrapped over two rows
    int cx = 22, cy = py + 52;
    for (int i = 0; i < kLibChipCount; i++) {
        std::string label = T(kLibChips[i]);
        int w = gfx.measure(label, 15) + 26;
        if (cx + w > kSidebarW - 22) { cx = 22; cy += 38; }
        bool sel = i == m_libChip;
        gfx.rrect(cx, cy, w, 30, 15, sel ? th.text : th.chip);
        gfx.text(label, cx + w / 2, cy + 5, 15, sel ? th.panel : th.chipText, 0, Align::Center);
        if (sideFocus && m_sideSel == kChipRow && i == m_chipFocus) drawFocus(cx, cy, w, 30, 15);
        int idx = i;
        hit(cx, cy, w, 30, [this, idx] { m_sideSel = kChipRow; m_chipFocus = m_libChip = idx; reloadLibrary(); });
        cx += w + 8;
    }

    // list
    int listY = cy + 44, listH = kPanelBottom - 10 - listY;
    auto entries = libraryEntries();
    if (m_libLoading && entries.empty()) { drawSpinner(kSidebarW / 2, listY + 40, 14); return; }
    if (entries.empty()) {
        gfx.text(T("library.empty"), kSidebarW / 2, listY + 30, 16, th.textFaint, kSidebarW - 60, Align::Center);
        return;
    }
    int sel = m_sideSel - kListStart;
    if (sideFocus && sel >= 0 && !m_libTouchScroll) {
        float selY = (float)sel * kLibRowH;
        if (selY - m_libScroll > listH - kLibRowH) m_libScroll = selY - (listH - kLibRowH);
        if (selY < m_libScroll) m_libScroll = selY;
    }
    m_libScroll = std::clamp(m_libScroll, 0.0f, (float)std::max(0, (int)entries.size() * kLibRowH - listH));
    SDL_Rect clip{kGap, listY, kSidebarW - 2 * kGap, listH};
    gfx.clip(&clip);
    for (int i = 0; i < (int)entries.size(); i++) {
        int y = listY + i * kLibRowH - (int)m_libScroll;
        if (y + kLibRowH < listY || y > listY + listH) continue;
        const ytm::Item &it = entries[i];
        bool foc = sideFocus && sel == i;
        if (foc) gfx.rrect(16, y, kSidebarW - 48, kLibRowH - 6, 8, th.surfaceHi);
        bool special = it.browseId.rfind("nx:", 0) == 0;
        if (special) {
            gfx.rrect(22, y + 4, 46, 46, 6, th.surface);
            Gfx::Icon ic = it.browseId == "nx:signin" ? Gfx::Icon::Account
                         : it.browseId == "nx:spotify" ? Gfx::Icon::Playlist
                         : it.browseId == "nx:offline0" ? Gfx::Icon::Download
                         : it.browseId == "nx:importm3u" ? Gfx::Icon::Playlist : Gfx::Icon::Drive;
            if (it.browseId == "nx:spotify") gfx.asset("spotify.png", 31, y + 13, 28, 28, rgb(0x1ED760));
            else gfx.icon(ic, 33, y + 15, 24, th.accent);
        } else {
            bool round = it.type == ytm::ItemType::Artist;
            if (round) gfx.imageRound(it.thumb, 45, y + 27, 23, th.surface);
            else gfx.image(it.thumb, 22, y + 4, 46, 46, th.surface);
        }
        gfx.text(it.title, 80, y + 6, 17, th.text, kSidebarW - 120);
        gfx.text(it.subtitle, 80, y + 29, 14, th.textDim, kSidebarW - 120);
        if (foc) drawFocus(16, y, kSidebarW - 48, kLibRowH - 6, 8);
        int idx = i;
        hit(16, std::max(y, listY), kSidebarW - 48, kLibRowH - 6, [this, idx] {
            m_sideSel = idx + kListStart;
            sidebarActivate();
        });
    }
    gfx.clip(nullptr);
    int total = (int)entries.size() * kLibRowH;
    if (total > listH) {
        int barH = std::max(30, listH * listH / total);
        int barY = listY + (int)((listH - barH) * (m_libScroll / std::max(1.0f, (float)(total - listH))));
        gfx.rrect(kSidebarW - 22, barY, 4, barH, 2, th.textFaint);
    }
}

int App::statusIconsWidth() {
    // Keep in sync with the right-to-left layout in drawStatusIcons: clock,
    // battery percentage, battery and Wi-Fi icons, then the optional pills.
    // The clock is drawn to the left of the pills, so it has to be counted too.
    int w = gfx.measure("00:00", 20) + 12
          + gfx.measure("100%", 16) + 6 + 26 + 30;
    if (!online) w += gfx.measure(T("status.offline"), 15) + 24 + 8;
    if (m_appletMode) w += gfx.measure(T("status.applet_mode"), 15) + 24 + 8;
    return w;
}

void App::drawStatusIcons(int right, int y) {
    u32 pct = 0;
    PsmChargerType charger = PsmChargerType_Unconnected;
    psmGetBatteryChargePercentage(&pct);
    psmGetChargerType(&charger);
    int x = right;
    x -= gfx.text(std::to_string(pct) + "%", x, y + 2, 16, th.textDim, 0, Align::Right) + 6;
    x -= 26;
    gfx.icon(Gfx::Icon::Battery, x, y, 24, charger != PsmChargerType_Unconnected ? th.accent : th.textDim);
    x -= 30;
    gfx.icon(Gfx::Icon::Wifi, x, y, 22, online ? th.textDim : th.textFaint.withAlpha(110));
    if (!online) {   // offline mode: a clear pill next to the Wi-Fi icon
        std::string lbl = T("status.offline");
        int w = gfx.measure(lbl, 15) + 24;
        x -= w + 8;
        gfx.rrect(x, y - 2, w, 26, 13, th.accent);
        gfx.text(lbl, x + w / 2, y + 2, 15, th.accentText, 0, Align::Center);
    }
    if (m_appletMode) {   // limited memory: full app needs title override / a forwarder
        std::string lbl = T("status.applet_mode");
        int w = gfx.measure(lbl, 15) + 24;
        x -= w + 8;
        gfx.rrect(x, y - 2, w, 26, 13, rgb(0xF5A524));
        gfx.text(lbl, x + w / 2, y + 2, 15, rgb(0x171717), 0, Align::Center);
        hit(x, y - 2, w, 26, [this] { toast(T("toast.applet_mode"), 9000); });
    }
    time_t t = time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    char clock[16];
    snprintf(clock, sizeof(clock), "%02d:%02d", lt.tm_hour, lt.tm_min);
    gfx.text(clock, x - 12, y, 20, th.text, 0, Align::Right);
}

void App::drawTopBar() {
    int y = kMainY + 12;
    m_tbItems.clear();
    auto item = [&](int x, int yy, int w, int h, int idx) {
        hit(x, yy, w, h, [this, idx] { topBarAction(idx); });
        m_tbItems.push_back({SDL_Rect{x, yy, w, h}, [this, idx] { topBarAction(idx); }, false, false});
    };
    // back
    int bx = kContentX + 2;
    bool canBack = m_stack.size() > 1 || m_section != SecHome;
    gfx.circle(bx + 18, y + 20, 18, th.bg.withAlpha(200));
    gfx.icon(Gfx::Icon::ChevronLeft, bx + 6, y + 8, 24, canBack ? th.text : th.textFaint);
    item(bx, y + 2, 36, 36, TopBack);
    // Right side positions are needed before the search pill: the status
    // cluster grows with the offline/applet pills, so the search pill gets
    // whatever room is left instead of running underneath them.
    int ax = kMainX + kMainW - 52;
    int gx = ax - 48;
    int px = gx - 48;
    int statusLeft = px - 22 - statusIconsWidth();
    // search pill: fill the room between the back button and the status
    // cluster, so it grows when they clear and shrinks when pills appear.
    int sx = bx + 52;
    int sw = std::max(56, statusLeft - 14 - sx);
    gfx.rrect(sx, y, sw, 40, 20, th.surface);
    gfx.icon(Gfx::Icon::Search, sx + 14, y + 9, 22, th.textDim);
    if (sw > 110) gfx.text(T("search.placeholder"), sx + 46, y + 9, 17, th.textFaint, sw - 60);
    item(sx, y, sw, 40, TopSearch);
    // right side: account, settings, now playing, status
    gfx.circle(ax + 18, y + 20, 18, th.surface);
    // Until the picture has loaded (or if it fails), show the account icon.
    if (accountPhoto.empty() || !gfx.imageRound(accountPhoto, ax + 18, y + 20, 16, th.surface))
        gfx.icon(Gfx::Icon::Account, ax + 5, y + 7, 26, loggedIn ? th.text : th.textDim);
    item(ax, y + 2, 36, 36, TopAccount);
    gfx.icon(Gfx::Icon::Settings, gx + 6, y + 8, 24, m_section == SecSettings ? th.accent : th.textDim);
    item(gx, y + 2, 36, 36, TopSettings);
    gfx.icon(Gfx::Icon::Maximize, px + 7, y + 9, 22, th.textDim);
    item(px, y + 2, 36, 36, TopPlayer);
    drawStatusIcons(px - 22, y + 9);
    drawBarFocus(m_tbItems, m_topSel, Area::TopBar);
}

void App::drawHeader(View &v) {
    int y = kMainY + kTopBarH + 4;
    std::string title = v.title();
    int tw = gfx.text(title, kContentX, y, 32, th.text, kContentW - 260);
    std::string sub = v.subtitle();
    std::string st = v.statusText();
    if (!sub.empty()) gfx.text(sub, kContentX + tw + 16, y + 13, 17, th.textDim, kContentW - tw - 280);
    if (!st.empty() && st != T("status.loaded")) gfx.text(st, kContentX + kContentW, y + 13, 15, th.textFaint, 240, Align::Right);
    auto chips = v.chips();
    int x = kContentX, cy = y + 52;
    // Long labels (some languages) may not fit: scroll the row so the
    // selected chip is always visible, and clip the rest.
    {
        int sx = kContentX, selR = 0, selL = 0;
        for (int i = 0; i < (int)chips.size(); i++) {
            int w = gfx.measure(chips[i], 17) + 34;
            if (i == v.chipIndex()) { selL = sx; selR = sx + w; }
            sx += w + 10;
        }
        int right = kContentX + kContentW;
        if (sx - 10 > right) {
            int target = std::max(0, std::min(selR - right + 40, sx - 10 - right));
            if (selL - target < kContentX) target = selL - kContentX;
            m_chipShift += (target - m_chipShift) / 3;
            if (std::abs(target - m_chipShift) < 3) m_chipShift = target;
        } else {
            m_chipShift = 0;
        }
        x -= m_chipShift;
    }
    float s = gfx.scale();
    SDL_Rect chipClip{(int)((kContentX - 8) * s), (int)((cy - 8) * s), (int)((kContentW + 16) * s), (int)(52 * s)};
    gfx.clip(&chipClip);
    for (int i = 0; i < (int)chips.size(); i++) {
        int w = gfx.measure(chips[i], 17) + 34;
        bool sel = i == v.chipIndex();
        gfx.rrect(x, cy, w, 36, 18, sel ? th.text : th.chip);
        gfx.text(chips[i], x + w / 2, cy + 7, 17, sel ? th.panel : th.chipText, 0, Align::Center);
        int idx = i;
        if (x + w > kContentX && x < kContentX + kContentW)
            hit(std::max(x, kContentX), cy, std::min(w, kContentX + kContentW - x), 36, [this, idx] { if (auto t = top()) t->selectChip(*this, idx); });
        x += w + 10;
    }
    gfx.clip(nullptr);
}

void App::drawPlayerBar() {
    const YtmStatus &s = status;
    int y = kPlayerY;
    bool has = s.queue_index >= 0;
    // left: cover + title
    if (has) gfx.image(s.track.thumb, 16, y + 8, 50, 50, th.surface);
    else gfx.asset("placeholder.png", 16, y + 8, 50, 50);
    std::string title = has ? s.track.title : T("player.nothing");
    std::string sub = has ? std::string(s.track.artist) : (!service ? T("status.no_service") : std::string());
    gfx.text(title, 80, y + 11, 17, th.text, 250);
    gfx.text(sub, 80, y + 35, 14, th.textDim, 250);
    m_pbItems.clear();
    auto item = [&](int x, int yy, int w, int h, std::function<void()> fn, bool primary = false) {
        hit(x, yy, w, h, fn);
        m_pbItems.push_back({SDL_Rect{x, yy, w, h}, std::move(fn), false, primary});
    };
    hit(10, y, 330, kPlayerH, [this] { openNowPlaying(); });
    m_pbItems.push_back({SDL_Rect{16, y + 8, 312, 50}, [this] { openNowPlaying(); }, false, false});
    if (has) {
        gfx.icon(s.liked ? Gfx::Icon::HeartFill : Gfx::Icon::Heart, 344, y + 22, 22, s.liked ? th.accent : th.textDim);
        item(336, y + 14, 38, 38, [this] { likeCurrent(); });
    }

    // centre: transport + progress
    int cx = kScreenW / 2, iy = y + 6;
    struct B { int dx; Gfx::Icon icon; bool active; std::function<void()> fn; };
    B btns[] = {
        {-104, Gfx::Icon::Shuffle, s.shuffle != 0, [this] { ytmcSetShuffle(!status.shuffle); }},
        {-52, Gfx::Icon::Prev, false, [] { ytmcPrev(); }},
        {52, Gfx::Icon::Next, false, [] { ytmcNext(); }},
        {104, s.repeat == YtmRepeat_One ? Gfx::Icon::RepeatOne : Gfx::Icon::Repeat, s.repeat != YtmRepeat_Off,
         [this] { ytmcSetRepeat((status.repeat + 1) % 3); }},
    };
    for (auto &b : btns) {
        int bx = cx + b.dx;
        gfx.icon(b.icon, bx - 11, iy + 6, 22, b.active ? th.accent : th.textDim);
        if (b.active) gfx.circle(bx, iy + 33, 2, th.accent);
        hit(bx - 18, iy, 36, 34, b.fn);
        m_pbItems.push_back({SDL_Rect{bx - 16, iy + 1, 32, 32}, b.fn, false, false});
    }
    gfx.circle(cx, iy + 17, 17, th.text);
    gfx.icon(s.state == YtmState_Playing ? Gfx::Icon::Pause : Gfx::Icon::Play, cx - 9, iy + 8, 18, th.bg);
    if (s.state == YtmState_Loading) drawSpinner(cx, iy + 17, 22);
    hit(cx - 20, iy, 40, 36, [] { ytmcTogglePause(); });
    m_pbItems.push_back({SDL_Rect{cx - 17, iy, 34, 34}, [] { ytmcTogglePause(); }, false, true});

    int barW = std::clamp(kScreenW - 860, 180, 400), barX = cx - barW / 2, barY = y + 48;
    gfx.text(ytm::formatDuration(s.position_ms), barX - 10, barY - 8, 13, th.textFaint, 0, Align::Right);
    gfx.text(ytm::formatDuration(s.duration_ms), barX + barW + 10, barY - 8, 13, th.textFaint);
    gfx.rrect(barX, barY, barW, 4, 2, th.surfaceHi);
    if (s.duration_ms) {
        int fill = (int)((u64)barW * std::min(s.position_ms, s.duration_ms) / s.duration_ms);
        gfx.rrect(barX, barY, std::max(4, fill), 4, 2, th.text);
    }
    u32 dur = s.duration_ms;
    hit(barX, barY - 8, barW, 20, [this, barX, barW, dur] {
        if (dur) ytmcSeek((u32)((u64)std::clamp(tapX - barX, 0, barW) * dur / barW));
    });

    // right: lyrics, queue, volume, full screen
    int rx = kScreenW - 280;
    bool fs = top() && top()->fullscreen();
    gfx.icon(Gfx::Icon::Mic, rx, y + 20, 22, fs ? th.accent : th.textDim);
    item(rx - 8, y + 12, 38, 38, [this] { openNowPlaying(0); });
    gfx.icon(Gfx::Icon::Queue, rx + 40, y + 20, 22, th.textDim);
    item(rx + 32, y + 12, 38, 38, [this] { openNowPlaying(1); });
    gfx.icon(s.volume <= 0.001f ? Gfx::Icon::VolumeMute : Gfx::Icon::Volume, rx + 82, y + 20, 22, th.textDim);
    int vx = rx + 114, vw = 100;
    gfx.rrect(vx, y + 30, vw, 4, 2, th.surfaceHi);
    gfx.rrect(vx, y + 30, std::max(4, (int)(vw * std::min(1.0f, s.volume))), 4, 2, m_volAdjust ? th.accent : th.text);
    if (m_volAdjust) gfx.text(std::to_string((int)std::lround(s.volume * 100)) + "%", vx + vw / 2, y + 6, 13, th.accent, 0, Align::Center);
    hit(vx - 4, y + 18, vw + 8, 28, [this, vx, vw] {
        setVolume(std::clamp((float)(tapX - vx) / vw, 0.0f, 1.0f));
    });
    m_pbItems.push_back({SDL_Rect{rx + 74, y + 12, vw + 48, 38}, nullptr, true, false});
    gfx.icon(fs ? Gfx::Icon::Minimize : Gfx::Icon::Maximize, kScreenW - 44, y + 20, 22, th.textDim);
    item(kScreenW - 52, y + 12, 38, 38, [this] {
        if (top() && top()->fullscreen()) pop(); else openNowPlaying();
    });
    drawBarFocus(m_pbItems, m_pbSel, Area::PlayerBar);
}

void App::drawBarFocus(std::vector<BarItem> &items, int &sel, Area area) {
    std::stable_sort(items.begin(), items.end(), [](const BarItem &a, const BarItem &b) { return a.r.x < b.r.x; });
    if (items.empty()) return;
    sel = std::clamp(sel, 0, (int)items.size() - 1);
    if (m_area != area) return;
    if (auto v = top(); v && v->modal()) return;
    const SDL_Rect &r = items[sel].r;
    // Square-ish targets (icon buttons) get a circle, wide ones a rounded box
    // that follows the cover art's corners.
    bool round = std::abs(r.w - r.h) <= 6;
    drawFocus(r.x, r.y, r.w, r.h, round ? std::min(r.w, r.h) / 2 : 8);
}

void App::enterBar(Area area) {
    if (m_area == Area::Content || m_area == Area::Sidebar) m_barReturn = m_area;
    m_area = area;
    m_volAdjust = false;
    if (area == Area::PlayerBar) {
        for (int i = 0; i < (int)m_pbItems.size(); i++) if (m_pbItems[i].primary) m_pbSel = i;
    } else {
        m_topSel = m_barReturn == Area::Sidebar ? 0 : std::min(1, std::max(0, (int)m_tbItems.size() - 1));
    }
}

void App::updateBar(const Input &in) {
    bool topBar = m_area == Area::TopBar;
    auto &items = topBar ? m_tbItems : m_pbItems;
    int &sel = topBar ? m_topSel : m_pbSel;
    if (items.empty()) { m_area = m_barReturn; return; }
    sel = std::clamp(sel, 0, (int)items.size() - 1);
    if (m_volAdjust) {
        float v = status.volume;
        if (in.repeat(HidNpadButton_AnyLeft)) { setVolume(std::max(0.0f, std::round(v * 20 - 1) / 20)); return; }
        if (in.repeat(HidNpadButton_AnyRight)) { setVolume(std::min(1.0f, std::round(v * 20 + 1) / 20)); return; }
        if (in.pressed(HidNpadButton_A) || in.pressed(HidNpadButton_B) || in.repeat(HidNpadButton_AnyUp) ||
            in.repeat(HidNpadButton_AnyDown))
            m_volAdjust = false;
        return;
    }
    if (in.repeat(HidNpadButton_AnyLeft)) { if (sel > 0) sel--; return; }
    if (in.repeat(HidNpadButton_AnyRight)) { if (sel + 1 < (int)items.size()) sel++; return; }
    bool back = in.pressed(HidNpadButton_B) || (topBar ? in.repeat(HidNpadButton_AnyDown) : in.repeat(HidNpadButton_AnyUp));
    if (back) { m_area = m_barReturn; return; }
    if (in.pressed(HidNpadButton_A)) {
        if (items[sel].volume) { m_volAdjust = true; return; }
        auto fn = items[sel].fn;
        Area ret = m_barReturn;
        if (fn) fn();
        if (!topBar && m_area == Area::PlayerBar) return;   // stay on the transport controls
        if (m_area != Area::Content && m_area != Area::Sidebar) m_area = ret;
    }
}

void App::drawFooter() {
    int y = kFooterY;
    std::vector<std::pair<std::string, std::string>> hints;
    ViewPtr v = top();
    bool fs = v && v->fullscreen();
    bool side = m_area == Area::Sidebar && !fs;
    bool bar = (m_area == Area::TopBar || m_area == Area::PlayerBar) && !fs;
    if (bar) {
        if (m_volAdjust) hints.push_back({GLYPH_DPAD, T("settings.volume")});
    } else if (side) {
        hints.push_back({GLYPH_L GLYPH_R, T("hint.library_tabs")});
        if (m_sideSel >= kListStart) hints.push_back({GLYPH_Y, T("hint.options")});
    } else if (v) for (auto &h : v->hints()) hints.push_back(h);
    hints.push_back({GLYPH_PLUS, fs ? T("hint.close_player") : T("hint.player")});
    std::string back = bar ? T("hint.back") : side ? T("hint.exit") : (!fs && m_stack.size() <= 1 ? T("hint.menu") : T("hint.back"));
    hints.push_back({GLYPH_B, back});
    bool hasA = false;
    for (auto &h : hints) if (h.first == GLYPH_A) hasA = true;
    if (!hasA && !bar) hints.push_back({GLYPH_A, T("hint.ok")});
    // Left: media shortcuts that work from every screen.
    int lx = 18;
    auto shortcut = [&](const std::string &glyph, Gfx::Icon icon, const std::string &label) {
        int gw, x0 = lx;
        if (glyph == "RS") {
            gw = gfx.measure("RS", 12) + 12;
            gfx.rrect(lx, y + 3, gw, 20, 10, th.textDim);
            gfx.text("RS", lx + gw / 2, y + 5, 12, th.bg, 0, Align::Center);
        } else gw = gfx.text(glyph, lx, y + 2, 19, th.textDim);
        lx += gw + 5;
        gfx.icon(icon, lx, y + 4, 16, th.textDim);
        lx += 20;
        lx += gfx.text(label, lx, y + 4, 15, th.textDim) + 18;
        u64 m = glyph == "RS" ? (u64)HidNpadButton_StickR : glyph == GLYPH_ZL ? (u64)HidNpadButton_ZL
              : glyph == GLYPH_ZR ? (u64)HidNpadButton_ZR : (u64)HidNpadButton_Minus;
        hit(x0, y - 4, lx - x0 - 10, 34, [this, m] { m_injDown = m; });
    };
    // Tapping a hint presses its button (on the next frame).
    auto tapButton = [this](const std::string &glyph, int x, int w) {
        auto mask = [](const std::string &gl) -> u64 {
            if (gl == GLYPH_A) return HidNpadButton_A;
            if (gl == GLYPH_B) return HidNpadButton_B;
            if (gl == GLYPH_X) return HidNpadButton_X;
            if (gl == GLYPH_Y) return HidNpadButton_Y;
            if (gl == GLYPH_L) return HidNpadButton_L;
            if (gl == GLYPH_R) return HidNpadButton_R;
            if (gl == GLYPH_ZL) return HidNpadButton_ZL;
            if (gl == GLYPH_ZR) return HidNpadButton_ZR;
            if (gl == GLYPH_PLUS) return HidNpadButton_Plus;
            if (gl == GLYPH_MINUS) return HidNpadButton_Minus;
            if (gl == GLYPH_DPAD) return HidNpadButton_Right;
            return 0;
        };
        if (glyph == GLYPH_L GLYPH_R) {   // two buttons in one hint: left half L, right half R
            hit(x, kFooterY - 4, w / 2, 34, [this] { m_injDown = HidNpadButton_L; });
            hit(x + w / 2, kFooterY - 4, w - w / 2, 34, [this] { m_injDown = HidNpadButton_R; });
            return;
        }
        if (glyph == "RS") { hit(x, kFooterY - 4, w, 34, [this] { m_injRstick = HidNpadButton_StickRRight; }); return; }
        u64 m = mask(glyph);
        if (m) hit(x, kFooterY - 4, w, 34, [this, m] { m_injDown = m; });
    };
    bool playing = status.state == YtmState_Playing;
    shortcut(GLYPH_ZL, Gfx::Icon::Prev, T("hint.prev"));
    shortcut("RS", playing ? Gfx::Icon::Pause : Gfx::Icon::Play, playing ? T("hint.pause") : T("hint.play"));
    shortcut(GLYPH_ZR, Gfx::Icon::Next, T("hint.next"));
    shortcut(GLYPH_MINUS, Gfx::Icon::Moon, T("hint.screen_off"));
    if (!online) gfx.text(T("status.offline"), lx, y + 4, 15, th.accent);
    int x = kScreenW - 18;
    for (int i = (int)hints.size() - 1; i >= 0; i--) {
        int w = gfx.text(hints[i].second, x, y + 4, 15, th.textDim, 0, Align::Right);
        x -= w + 5;
        int gw = gfx.text(hints[i].first, x, y + 2, 19, th.textDim, 0, Align::Right);
        tapButton(hints[i].first, x - gw - 4, gw + w + 12);
        x -= gw + 20;
        if (x < lx + 40) break;
    }
}

void App::drawToast() {
    if (m_toast.empty() || nowMs() > m_toastUntil) return;
    constexpr int kSize = 18, kPadX = 24, kPadY = 11;
    int maxBoxW = std::min(900, kScreenW - 80);
    int maxTextW = maxBoxW - kPadX * 2;
    // Word-wrap so long messages (e.g. the applet-mode warning) show in full
    // instead of being cut off with an ellipsis.
    std::vector<std::string> lines;
    std::string line, word;
    auto flushWord = [&] {
        if (word.empty()) return;
        std::string cand = line.empty() ? word : line + " " + word;
        if (!line.empty() && gfx.measure(cand, kSize) > maxTextW) {
            lines.push_back(line);
            line = word;
        } else {
            line = cand;
        }
        word.clear();
    };
    for (char c : m_toast) {
        if (c == ' ') flushWord();
        else if (c == '\n') { flushWord(); lines.push_back(line); line.clear(); }
        else word += c;
    }
    flushWord();
    if (!line.empty() || lines.empty()) lines.push_back(line);
    // A single word longer than the box: hard-break it so nothing is hidden.
    for (size_t i = 0; i < lines.size();) {
        if (gfx.measure(lines[i], kSize) <= maxTextW) { i++; continue; }
        std::string rest = lines[i], head;
        while (!rest.empty() && gfx.measure(head + rest[0], kSize) <= maxTextW) head += rest[0], rest.erase(0, 1);
        if (head.empty()) head = rest.substr(0, 1), rest.erase(0, 1);
        lines[i] = head;
        lines.insert(lines.begin() + i + 1, rest);
        i++;
    }
    int boxW = 0;
    for (auto &l : lines) boxW = std::max(boxW, gfx.measure(l, kSize));
    boxW = std::min(maxBoxW, boxW + kPadX * 2);
    int lineH = gfx.lineHeight(kSize);
    int boxH = (int)lines.size() * lineH + kPadY * 2;
    int x = (kScreenW - boxW) / 2, y = kPlayerY - 20 - boxH;
    gfx.rrect(x, y, boxW, boxH, 22, rgb(0x050505, 235));
    int ty = y + kPadY;
    for (auto &l : lines) {
        gfx.text(l, kScreenW / 2, ty, kSize, rgb(0xFFFFFF), 0, Align::Center);
        ty += lineH;
    }
}

void App::drawMenu() {
    gfx.rect(0, 0, kScreenW, kScreenH, rgb(0x000000, 150));
    int w = 540, rowH = 54;
    int h = 76 + (int)m_menu.opts.size() * rowH + 16;
    int x = (kScreenW - w) / 2, y = (kScreenH - h) / 2;
    gfx.rrect(x, y, w, h, 16, th.surface);
    gfx.text(m_menu.title, x + 28, y + 22, 22, th.text, w - 56);
    gfx.rect(x + 20, y + 64, w - 40, 1, th.divider);
    for (int i = 0; i < (int)m_menu.opts.size(); i++) {
        int ry = y + 76 + i * rowH;
        bool f = i == m_menu.sel;
        if (f) gfx.rrect(x + 14, ry, w - 28, rowH - 6, 10, th.surfaceHi);
        gfx.text(m_menu.opts[i].label, x + 34, ry + 12, 20, f ? th.text : th.textDim, w - 68);
        if (f) drawFocus(x + 14, ry, w - 28, rowH - 6, 10);
        int idx = i;
        hit(x + 14, ry, w - 28, rowH - 6, [this, idx] {
            m_menu.open = false;
            auto fn = m_menu.opts[idx].action;
            if (fn) fn();
        });
    }
}
