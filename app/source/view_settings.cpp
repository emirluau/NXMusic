// Settings and equalizer screens.
#include "views.hpp"
#include "ytm/eq_presets.hpp"
#include "visualizer.hpp"
#include "theme_presets.hpp"
#include "ytm/effects.hpp"
#include <algorithm>
#include <cmath>

namespace {

template <typename T>
int cycleIndex(const std::vector<T> &v, const T &cur, int dir) {
    int i = (int)(std::find(v.begin(), v.end(), cur) - v.begin());
    if (i >= (int)v.size()) i = 0;
    return (i + dir + (int)v.size()) % (int)v.size();
}

std::string eqLabel(const YtmEqConfig &eq) {
    if (!eq.enabled) return T("eq.off");
    for (int i = 0; i < ytm::kEqPresetCount; i++)
        if (memcmp(eq.gains_db, ytm::kEqPresets[i].gains, sizeof(eq.gains_db)) == 0) return T(std::string("eq.preset.") + ytm::kEqPresets[i].id);
    return T("eq.custom");
}

struct Region { const char *hl, *gl, *label; };
const Region kRegions[] = {
    {"en", "US", "English (US)"}, {"en", "GB", "English (UK)"}, {"tr", "TR", "T\xC3\xBCrk\xC3\xA7" "e (TR)"},
    {"de", "DE", "Deutsch (DE)"}, {"es", "ES", "Espa\xC3\xB1ol (ES)"}, {"fr", "FR", "Fran\xC3\xA7" "ais (FR)"},
    {"ja", "JP", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E (JP)"}, {"pt", "BR", "Portugu\xC3\xAAs (BR)"},
};

// Settings: one tab per category (L / R or tap), each row a card with a
// short description. On/off settings are switches; choices show ◀ value ▶.
class SettingsView : public View {
public:
    struct Row {
        std::string label, desc;
        std::function<std::string(App &)> value;          // shown on the right (choices / info)
        std::function<bool(App &)> on;                    // set => drawn as a switch
        std::function<void(App &, int)> change;           // left / right
        std::function<void(App &)> activate;              // A
    };
    enum Cat { CatAppearance, CatPlayback, CatLyrics, CatStorage, CatAccounts, CatSystem, CatCount };

    std::string title() override { return T("nav.settings"); }
    std::vector<std::string> chips() override {
        return {T("settings.cat.appearance"), T("settings.cat.playback"), T("settings.cat.lyrics"),
                T("settings.cat.storage"), T("settings.cat.accounts"), T("settings.cat.system")};
    }
    int  chipIndex() override { return m_cat; }
    void selectChip(App &, int idx) override {
        m_cat = (idx + CatCount) % CatCount;
        m_sel = 0;
        m_scroll = 0;
        m_rebuild = true;
    }

    void onShow(App &app) override { m_vizMode = app.cfg.vizMode; m_bgShown = !app.cfg.background.empty(); m_effect = app.cfg.effect; build(); }

    void build() {
        m_rows.clear();
        auto choice = [&](const std::string &l, const std::string &d, std::function<std::string(App &)> v,
                          std::function<void(App &, int)> c, std::function<void(App &)> a = nullptr) {
            Row r; r.label = l; r.desc = d; r.value = v; r.change = c; r.activate = a;
            if (!r.activate && c) r.activate = [c](App &app) { c(app, +1); };
            m_rows.push_back(r);
        };
        auto toggle = [&](const std::string &l, const std::string &d, std::function<bool(App &)> get,
                          std::function<void(App &)> flip) {
            Row r; r.label = l; r.desc = d; r.on = get;
            r.change = [flip](App &app, int) { flip(app); };
            r.activate = flip;
            m_rows.push_back(r);
        };
        auto action = [&](const std::string &l, const std::string &d, std::function<std::string(App &)> v,
                          std::function<void(App &)> a) {
            Row r; r.label = l; r.desc = d; r.value = v; r.activate = a;
            m_rows.push_back(r);
        };
        auto D = [](const char *key) { return T(std::string("settings.desc.") + key); };
        auto none = [](App &) { return std::string(); };

        switch (m_cat) {
        case CatAppearance:
            choice(T("settings.language"), D("language"),
                [](App &app) {
                    for (auto &l : i18n::available()) if (l.code == app.cfg.language) return l.code == "auto" ? T("settings.auto") : l.name;
                    return app.cfg.language;
                },
                [](App &app, int d) {
                    std::vector<std::string> codes;
                    for (auto &l : i18n::available()) codes.push_back(l.code);
                    app.cfg.language = codes[cycleIndex(codes, app.cfg.language, d)];
                    app.saveConfig();
                    app.applyAppearance();
                });
            // Theme presets: ← → applies the next saved look; broken ones are skipped.
            choice(T("settings.preset"), D("preset"),
                [](App &app) {
                    for (auto &p : presets::load()) {
                        auto c = presets::fromConfig(p.name, app.cfg);
                        if (p.name == app.cfg.themePreset && c.theme == p.theme && c.accent == p.accent && c.background == p.background &&
                            c.dim == p.dim && c.blur == p.blur)
                            return p.name;
                    }
                    return presets::load().empty() ? T("preset.none") : T("preset.custom");
                },
                [](App &app, int d) {
                    auto list = presets::load();
                    if (list.empty()) { app.toast(T("preset.none_saved")); return; }
                    int n = (int)list.size(), idx = -1;
                    for (int i = 0; i < n; i++) if (list[i].name == app.cfg.themePreset) idx = i;
                    if (idx < 0 && d < 0) idx = 0;
                    std::string skipped;
                    for (int k = 1; k <= n; k++) {
                        const auto &p = list[((idx + d * k) % n + n) % n];
                        std::string why = presets::problem(p);
                        if (!why.empty()) {
                            if (skipped.empty()) skipped = i18n::trf("preset.skipped", p.name) + " " + why;
                            if (n == 1) { app.toast(skipped); return; }
                            continue;
                        }
                        presets::apply(p, app.cfg);
                        app.saveConfig();
                        app.applyAppearance();
                        app.toast(skipped.empty() ? i18n::trf("preset.applied", p.name) : skipped);
                        return;
                    }
                    app.toast(skipped);
                },
                [](App &app) {   // A: save the current look or delete a preset
                    std::vector<MenuOption> o;
                    o.push_back({T("preset.save"), [&app] {
                        std::string name = app.keyboard(T("preset.name"), app.cfg.themePreset);
                        if (name.empty()) return;
                        auto list = presets::load();
                        auto p = presets::fromConfig(name, app.cfg);
                        bool replaced = false;
                        for (auto &x : list) if (x.name == name) { x = p; replaced = true; }
                        if (!replaced) list.push_back(p);
                        app.cfg.themePreset = name;
                        app.saveConfig();
                        app.toast(presets::save(list) ? i18n::trf("preset.saved", name) : T("toast.failed"));
                    }});
                    for (auto &p : presets::load()) {
                        std::string name = p.name;
                        o.push_back({i18n::trf("preset.delete", name), [&app, name] {
                            auto list = presets::load();
                            list.erase(std::remove_if(list.begin(), list.end(), [&](const presets::Preset &x) { return x.name == name; }), list.end());
                            if (app.cfg.themePreset == name) { app.cfg.themePreset.clear(); app.saveConfig(); }
                            app.toast(presets::save(list) ? i18n::trf("preset.deleted", name) : T("toast.failed"));
                        }});
                    }
                    o.push_back({T("dialog.cancel"), nullptr});
                    app.menu(T("settings.preset"), o);
                });
            choice(T("settings.theme"), D("theme"), [](App &app) { return T("theme." + app.cfg.theme); },
                [](App &app, int d) { app.cfg.theme = themeIds()[cycleIndex(themeIds(), app.cfg.theme, d)]; app.saveConfig(); app.applyAppearance(); });
            choice(T("settings.accent"), D("accent"), [](App &app) { return T("accent." + app.cfg.accent); },
                [](App &app, int d) { app.cfg.accent = accentIds()[cycleIndex(accentIds(), app.cfg.accent, d)]; app.saveConfig(); app.applyAppearance(); });
            choice(T("settings.ui_scale"), D("ui_scale"), [](App &app) { return std::to_string(app.cfg.uiScale) + "%"; },
                [](App &app, int d) {
                    static const int steps[] = {80, 90, 100, 110, 120, 130};
                    int i = 0;
                    for (int k = 0; k < 6; k++) if (steps[k] <= app.cfg.uiScale) i = k;
                    app.cfg.uiScale = steps[std::clamp(i + d, 0, 5)];
                    app.saveConfig();
                }, [](App &) {});
            choice(T("settings.home_source"), D("home_source"),
                [](App &app) { return app.cfg.homeSource == "spotify" ? std::string("Spotify") : std::string("YouTube Music"); },
                [](App &app, int) {
                    app.cfg.homeSource = app.cfg.homeSource == "spotify" ? "youtube" : "spotify";
                    app.saveConfig();
                    if (app.cfg.homeSource == "spotify" && !app.spotifyLoggedIn) app.toast(T("home.spotify_login"));
                    app.refreshHome();
                });
            toggle(T("settings.animations"), D("animations"), [](App &app) { return app.cfg.animations; },
                [](App &app) { app.cfg.animations = !app.cfg.animations; app.saveConfig(); });
            choice(T("settings.background"), D("background"),
                [](App &app) {
                    if (app.cfg.background.empty()) return T("settings.none");
                    std::string e = app.bg.error();
                    return e.empty() ? app.cfg.background : app.cfg.background + " (" + T("status.error") + ")";
                },
                [](App &app, int d) {
                    auto files = Background::list();
                    if (files.empty()) { app.toast(T("settings.background_empty")); return; }
                    files.insert(files.begin(), "");
                    app.cfg.background = files[cycleIndex(files, app.cfg.background, d)];
                    app.saveConfig();
                    app.applyBackground();
                });
            if (!m_bgShown) break;
            choice(T("settings.background_dim"), D("background_dim"), [](App &app) { return std::to_string(app.cfg.backgroundDim) + "%"; },
                [](App &app, int d) { app.cfg.backgroundDim = std::clamp(app.cfg.backgroundDim + d * 10, 0, 90); app.saveConfig(); }, [](App &) {});
            choice(T("settings.background_blur"), D("background_blur"),
                [](App &app) { return app.cfg.backgroundBlur ? std::to_string(app.cfg.backgroundBlur) + " / 5" : T("settings.off"); },
                [](App &app, int d) { app.cfg.backgroundBlur = std::clamp(app.cfg.backgroundBlur + d, 0, 5); app.saveConfig(); }, [](App &) {});
            break;

        case CatPlayback:
            choice(T("settings.volume"), D("volume"), [](App &app) { return std::to_string((int)std::lround(app.status.volume * 100)) + "%"; },
                [](App &app, int d) { app.setVolume(std::round((app.status.volume + d * 0.05f) * 20.0f) / 20.0f); }, [](App &) {});
            action(T("settings.equalizer"), D("equalizer"), [](App &app) { return eqLabel(app.cfg.eq); },
                [](App &app) { app.push(makeEqView()); });
            choice(T("settings.effect"), D("effect"), [](App &app) { return T(std::string("fx.") + app.cfg.effect); },
                [this](App &app, int d) {
                    int i = (ytm::effectIndex(app.cfg.effect) + d + ytm::kEffectCount) % ytm::kEffectCount;
                    app.cfg.effect = ytm::kEffects[i];
                    app.saveConfig();
                    m_rebuild = true;
                });
            if (m_effect != "off") {
                choice(T("settings.effect_amount"), D("effect_amount"), [](App &app) { return std::to_string(app.cfg.effectAmount) + "%"; },
                    [](App &app, int d) { app.cfg.effectAmount = std::clamp(app.cfg.effectAmount + d * 10, 10, 100); app.saveConfig(); }, [](App &) {});
            }
            if (m_effect == "pitch") {
                choice(T("settings.pitch"), D("pitch"),
                    [](App &app) { char b[16]; snprintf(b, sizeof(b), "%+d", app.cfg.pitchSemitones); return std::string(b); },
                    [](App &app, int d) { app.cfg.pitchSemitones = std::clamp(app.cfg.pitchSemitones + d, -12, 12); app.saveConfig(); },
                    [](App &app) { app.cfg.pitchSemitones = 0; app.saveConfig(); });
            }
            toggle(T("settings.normalize"), D("normalize"), [](App &app) { return app.cfg.normalize; },
                [](App &app) { app.cfg.normalize = !app.cfg.normalize; app.saveConfig(); });
            toggle(T("settings.smart_shuffle"), D("smart_shuffle"), [](App &app) { return app.cfg.smartShuffle; },
                [](App &app) { app.cfg.smartShuffle = !app.cfg.smartShuffle; app.saveConfig(); });
            // Parental mode: hides explicit songs; an optional PIN guards turning it off.
            toggle(T("settings.parental"), D("parental"), [](App &app) { return app.cfg.hideExplicit; },
                [](App &app) {
                    if (app.cfg.hideExplicit && !app.cfg.parentPin.empty() &&
                        app.keyboard(T("settings.parental_pin_enter"), "") != app.cfg.parentPin) {
                        app.toast(T("settings.parental_pin_wrong"));
                        return;
                    }
                    app.cfg.hideExplicit = !app.cfg.hideExplicit;
                    app.saveConfig();
                    app.reloadLibrary();
                });
            action(T("settings.parental_pin"), D("parental_pin"),
                [](App &app) { return app.cfg.parentPin.empty() ? T("settings.off") : std::string("\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"); },
                [](App &app) {
                    if (!app.cfg.parentPin.empty() && app.keyboard(T("settings.parental_pin_enter"), "") != app.cfg.parentPin) {
                        app.toast(T("settings.parental_pin_wrong"));
                        return;
                    }
                    app.cfg.parentPin = app.keyboard(T("settings.parental_pin_new"), "");
                    app.saveConfig();
                    app.toast(app.cfg.parentPin.empty() ? T("settings.parental_pin_cleared") : T("settings.parental_pin_set"));
                });
            choice(T("settings.crossfade"), D("crossfade"),
                [](App &app) { return app.cfg.crossfadeSec ? std::to_string(app.cfg.crossfadeSec) + " s" : T("settings.off"); },
                [](App &app, int d) { app.cfg.crossfadeSec = std::clamp(app.cfg.crossfadeSec + d, 0, 12); app.saveConfig(); });
            choice(T("settings.speed"), D("speed"),
                [](App &app) {
                    char b[16];
                    snprintf(b, sizeof(b), "%.2fx", app.status.speed > 0 ? app.status.speed : 1.0f);
                    return std::string(b);
                },
                [](App &app, int d) {
                    float v = std::clamp(std::round(((app.status.speed > 0 ? app.status.speed : 1.0f) + d * 0.05f) * 20.0f) / 20.0f, 0.5f, 2.0f);
                    app.status.speed = v;
                    app.cfg.speed = v;
                    if (app.service) ytmcSetSpeed(v);
                },
                [](App &app) { app.status.speed = 1.0f; app.cfg.speed = 1.0f; if (app.service) ytmcSetSpeed(1.0f); });
            choice(T("settings.sleep_timer"), D("sleep_timer"),
                [](App &app) {
                    u32 s = app.status.sleep_left_s;
                    if (!s) return T("settings.off");
                    char b[16];
                    snprintf(b, sizeof(b), "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
                    return std::string(b);
                },
                [](App &app, int d) {
                    static const int steps[] = {0, 15, 30, 45, 60, 90};
                    int left = (int)(app.status.sleep_left_s + 59) / 60, i = 0;
                    for (int k = 0; k < 6; k++) if (steps[k] <= left) i = k;
                    if (d > 0 && i < 5) i++;
                    else if (d < 0 && steps[i] == left && i > 0) i--;
                    if (app.service) ytmcSetSleepTimer((u32)steps[i]);
                });
            toggle(T("settings.autoradio"), D("autoradio"), [](App &app) { return app.cfg.autoRadio; },
                [](App &app) { app.cfg.autoRadio = !app.cfg.autoRadio; app.saveConfig(); });
            toggle(T("settings.headphone_pause"), D("headphone_pause"), [](App &app) { return app.cfg.headphonePause; },
                [](App &app) { app.cfg.headphonePause = !app.cfg.headphonePause; app.saveConfig(); });
            toggle(T("settings.notify_track"), D("notify_track"), [](App &app) { return app.cfg.notifyTrack; },
                [](App &app) { app.cfg.notifyTrack = !app.cfg.notifyTrack; app.saveConfig(); });
            break;

        case CatLyrics:
            choice(T("settings.lyric_offset"), D("lyric_offset"),
                [](App &app) {
                    char b[16];
                    snprintf(b, sizeof(b), "%+.2f s", app.cfg.lyricOffsetMs / 1000.0);
                    return std::string(b);
                },
                [](App &app, int d) { app.cfg.lyricOffsetMs = std::clamp(app.cfg.lyricOffsetMs + d * 250, -5000, 5000); app.saveConfig(); },
                [](App &app) { app.cfg.lyricOffsetMs = 0; app.saveConfig(); });
            choice(T("settings.visualizer_mode"), D("visualizer"), [](App &app) { return T("viz." + viz::mode(app.cfg.vizMode).id); },
                [this](App &app, int d) {
                    std::vector<std::string> ids;
                    for (auto &m : viz::modes()) ids.push_back(m.id);
                    app.cfg.vizMode = ids[cycleIndex(ids, app.cfg.vizMode, d)];
                    app.saveConfig();
                    m_rebuild = true;
                });
            for (auto &p : viz::mode(m_vizMode).params) {
                std::string key = p.key, md = m_vizMode;
                int step = p.step;
                choice(T("viz.p." + key), T("settings.desc.viz_param"),
                    [md, key](App &app) {
                        for (auto &pp : viz::mode(md).params) if (pp.key == key) return viz::valueText(pp, viz::get(app.cfg, md, key));
                        return std::string();
                    },
                    [md, key, step](App &app, int d) { viz::set(app.cfg, md, key, viz::get(app.cfg, md, key) + d * step); app.saveConfig(); });
            }
            break;

        case CatStorage:
            choice(T("settings.quality"), D("quality"), [](App &app) { return app.cfg.highQuality ? T("settings.quality_high") : T("settings.quality_low"); },
                [](App &app, int) { app.cfg.highQuality = !app.cfg.highQuality; app.saveConfig(); });
            choice(T("settings.download_quality"), D("download_quality"),
                [](App &app) { return app.cfg.downloadHighQuality ? T("settings.quality_high") : T("settings.quality_low"); },
                [](App &app, int) { app.cfg.downloadHighQuality = !app.cfg.downloadHighQuality; app.saveConfig(); });
            choice(T("settings.cover_size"), D("cover_size"),
                [](App &app) { return std::to_string(app.cfg.downloadCoverSize) + " \xC3\x97 " + std::to_string(app.cfg.downloadCoverSize); },
                [](App &app, int d) {
                    static const int sizes[] = {120, 300, 544, 800, 1200};
                    int i = 2;
                    for (int k = 0; k < 5; k++) if (sizes[k] <= app.cfg.downloadCoverSize) i = k;
                    app.cfg.downloadCoverSize = sizes[std::clamp(i + d, 0, 4)];
                    app.saveConfig();
                }, [](App &) {});
            action(T("m3u.import"), D("m3u_import"), none, [](App &app) { app.importM3uMenu(); });
            action(T("settings.clear_downloads"), D("clear_downloads"), none, [](App &app) { app.dl.clearFinished(); app.toast(T("toast.done")); });
            action(T("settings.clear_images"), D("clear_images"), none, [](App &app) { app.gfx.clearImageCache(); app.toast(T("toast.done")); });
            action(T("settings.paths"), D("paths"), [](App &) { return std::string(ytm::kConfigDir); }, [](App &) {});
            break;

        case CatAccounts:
            action("YouTube Music", D("youtube"),
                [](App &app) { return app.loggedIn ? (app.account.empty() ? T("settings.logged_in") : app.account) : T("settings.not_logged_in"); },
                [](App &app) {
                    std::vector<MenuOption> o = {{T("login.setup"), [&app] { app.openSetup(true); }}};
                    o.push_back({T("login.reload_cookies"), [&app] { app.reloadSession(); app.toast(T("toast.session_reloaded")); }});
                    if (app.loggedIn) o.push_back({T("login.signout"), [&app] { app.signOutYouTube(); }});
                    o.push_back({T("dialog.cancel"), nullptr});
                    app.menu("YouTube Music", o);
                });
            action("Spotify", D("spotify"),
                [](App &app) {
                    if (app.cfg.spotifyClientId.empty()) return T("spotify.no_client_id");
                    if (!app.spotifyLoggedIn) return T("settings.not_logged_in");
                    return app.spotifyUser.empty() || app.gfx.measure(app.spotifyUser, 17) == 0 ? T("settings.logged_in") : app.spotifyUser;
                },
                [](App &app) { app.spotifyMenu(); });
            choice(T("settings.region"), D("region"),
                [](App &app) {
                    for (auto &r : kRegions) if (app.cfg.hl == r.hl && app.cfg.gl == r.gl) return std::string(r.label);
                    return app.cfg.hl + "-" + app.cfg.gl;
                },
                [](App &app, int d) {
                    int n = sizeof(kRegions) / sizeof(kRegions[0]), cur = 0;
                    for (int i = 0; i < n; i++) if (app.cfg.hl == kRegions[i].hl && app.cfg.gl == kRegions[i].gl) cur = i;
                    cur = (cur + d + n) % n;
                    app.cfg.hl = kRegions[cur].hl; app.cfg.gl = kRegions[cur].gl;
                    app.saveConfig();
                    app.reloadSession();
                });
            action(T("settings.run_setup"), D("run_setup"), none, [](App &app) { app.openSetup(false); });
            break;

        case CatSystem:
            action("NXMusic by emoc4n", D("about"), [](App &) { return std::string("v" APP_VERSION_STR); }, [](App &) {});
            action(T("settings.check_updates"), D("check_updates"), none, [](App &app) { app.checkForUpdate(); });
            toggle(T("settings.auto_update"), D("auto_update"), [](App &app) { return app.cfg.autoUpdateCheck; },
                [](App &app) { app.cfg.autoUpdateCheck = !app.cfg.autoUpdateCheck; app.saveConfig(); });
            choice(T("settings.update_channel"), D("update_channel"),
                [](App &app) { return T("settings.channel_" + app.cfg.updateChannel); },
                [](App &app, int) { app.cfg.updateChannel = app.cfg.updateChannel == "nightly" ? "stable" : "nightly"; app.saveConfig(); });
            action(T("settings.update_source"), D("update_source"),
                [](App &app) { return app.cfg.updateRepo.empty() ? T("settings.none") : app.cfg.updateRepo; },
                [](App &app) {
                    std::string r = app.keyboard(T("settings.update_source_hint"), app.cfg.updateRepo);
                    if (r == app.cfg.updateRepo) return;
                    app.cfg.updateRepo = r;
                    app.saveConfig();
                });
            action(T("bug.title"), D("bug"), none, [](App &app) { app.push(makeBugReportView(app)); });
            action(T("settings.service_status"), D("service"),
                [](App &app) { return app.service ? T("settings.running") : T("settings.not_running"); },
                [](App &app) {
                    if (app.service) { app.toast(T("settings.running")); return; }
                    if (app.ensureService()) app.toast(T("toast.service_started"));
                    else app.toast(T("toast.service_failed"));
                });
            action(T("settings.service_stop"), D("service_stop"), none,
                [](App &app) {
                    app.menu(T("settings.service_stop") + "?", {
                        {T("dialog.yes"), [&app] { ytmcShutdown(); ytmcExit(); app.service = false; app.toast(T("toast.service_stopped")); }},
                        {T("dialog.no"), [] {}},
                    });
                });
            break;
        }
        m_sel = std::clamp(m_sel, 0, std::max(0, (int)m_rows.size() - 1));
    }

    std::vector<std::pair<std::string, std::string>> hints() override {
        std::vector<std::pair<std::string, std::string>> h = {{GLYPH_L GLYPH_R, T("settings.categories")}};
        if (m_sel >= 0 && m_sel < (int)m_rows.size() && m_rows[m_sel].change && !m_rows[m_sel].on)
            h.push_back({GLYPH_DPAD, T("hint.change")});
        return h;
    }

    bool scrollBy(App &, int, int, int, int dy) override {
        if (!dy) return false;
        m_touchScroll = true;
        m_scroll = std::clamp(m_scroll - dy, 0.0f, (float)std::max(0, m_totalH - m_viewH));
        return true;
    }

    bool handleInput(App &app, const Input &in) override {
        if (in.down) m_touchScroll = false;
        if (m_rows.empty() || m_rebuild) { m_rebuild = false; m_vizMode = app.cfg.vizMode; m_bgShown = !app.cfg.background.empty(); m_effect = app.cfg.effect; build(); }
        if (in.pressed(HidNpadButton_L)) { selectChip(app, m_cat - 1); return true; }
        if (in.pressed(HidNpadButton_R)) { selectChip(app, m_cat + 1); return true; }
        if (m_rows.empty()) return false;
        if (in.repeat(HidNpadButton_AnyUp)) { if (m_sel == 0) return false; m_sel--; return true; }
        if (in.repeat(HidNpadButton_AnyDown)) { if (m_sel + 1 >= (int)m_rows.size()) return false; m_sel++; return true; }
        Row &r = m_rows[m_sel];
        if (in.repeat(HidNpadButton_AnyLeft)) { if (r.change) { r.change(app, -1); return true; } return false; }
        if (in.repeat(HidNpadButton_AnyRight)) { if (r.change) r.change(app, +1); return true; }
        if (in.pressed(HidNpadButton_A)) { if (r.activate) r.activate(app); return true; }
        return false;
    }

    void draw(App &app, int top) override {
        if (m_rebuild || m_vizMode != app.cfg.vizMode || m_bgShown != !app.cfg.background.empty() || m_effect != app.cfg.effect) {
            m_rebuild = false;
            m_vizMode = app.cfg.vizMode;
            m_bgShown = !app.cfg.background.empty(); m_effect = app.cfg.effect;
            int sel = m_sel;
            build();
            m_sel = std::clamp(sel, 0, std::max(0, (int)m_rows.size() - 1));
        }
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int bottom = kContentBottom, viewH = bottom - top;
        const int rowH = 78, gap = 10, step = rowH + gap;
        int total = (int)m_rows.size() * step;
        int selY = m_sel * step;
        m_totalH = total; m_viewH = viewH;
        if (!m_touchScroll) {
            if (selY < m_scroll) m_scroll = (float)selY;
            if (selY + rowH > m_scroll + viewH) m_scroll = (float)(selY + rowH - viewH + 4);
        }
        SDL_Rect clip{kContentX - 16, top - 6, kContentW + 40, viewH + 6};
        g.clip(&clip);
        int x = kContentX, w = kContentW;
        for (int i = 0; i < (int)m_rows.size(); i++) {
            int y = top + i * step - (int)m_scroll;
            if (y + rowH < top - 6 || y > bottom) continue;
            const Row &r = m_rows[i];
            bool f = i == m_sel;
            // Flat rows: bold title with the description under it on the left,
            // the control on the right (switch, value box or button).
            if (f) g.rrect(x, y, w, rowH, 12, th.surface);
            if (i + 1 < (int)m_rows.size() && !f && i + 1 != m_sel) g.rect(x + 16, y + rowH + gap / 2, w - 32, 1, th.divider.withAlpha(120));
            int rightW = 0, cy = y + rowH / 2;
            if (r.on) {
                bool on = r.on(app);
                int sw = 56, sh = 30, sx = x + w - 20 - sw, sy = cy - sh / 2;
                g.rrect(sx, sy, sw, sh, sh / 2, on ? th.accent : th.textFaint.withAlpha(110));
                g.circle(on ? sx + sw - sh / 2 : sx + sh / 2, sy + sh / 2, sh / 2 - 4, on ? th.accentText : th.text);
                rightW = sw + 30;
            } else {
                std::string v = r.value ? r.value(app) : "";
                int right = x + w - 20, bh = 42, by = cy - bh / 2;
                if (r.change) {   // value box with arrows: ◀ value ▶
                    int vw = std::min(g.measure(v, 18), w / 2 - 120);
                    int bw = std::max(220, vw + 84), bx = right - bw;
                    g.rrect(bx, by, bw, bh, 10, f ? th.surfaceHi : th.chip);
                    Color ac = f ? th.accent : th.textFaint;
                    g.text("\xE2\x97\x80", bx + 14, by + 11, 15, ac);
                    g.text("\xE2\x96\xB6", bx + bw - 14, by + 11, 15, ac, 0, Align::Right);
                    g.text(v, bx + bw / 2, by + 10, 18, th.text, bw - 70, Align::Center);
                    rightW = bw + 30;
                } else if (r.activate && !v.empty()) {   // info value + chevron
                    int vw = std::min(g.measure(v, 18), w / 2 - 80);
                    int bw = vw + 64, bx = right - bw;
                    g.rrect(bx, by, bw, bh, 10, f ? th.surfaceHi : th.chip);
                    g.text(v, bx + 18, by + 10, 18, th.text, vw + 4);
                    g.icon(Gfx::Icon::ChevronRight, bx + bw - 34, by + 10, 22, th.textDim);
                    rightW = bw + 30;
                } else if (r.activate) {   // outlined button
                    std::string label = T("settings.open");
                    int bw = g.measure(label, 17) + 58, bx = right - bw;
                    g.rrectOutline(bx, by, bw, bh, bh / 2, 2, f ? th.text : th.textFaint);
                    g.setBold(true);
                    g.text(label, bx + 20, by + 11, 17, th.text);
                    g.setBold(false);
                    g.icon(Gfx::Icon::ChevronRight, bx + bw - 34, by + 10, 22, th.text);
                    rightW = bw + 30;
                } else if (!v.empty()) {
                    int vw = g.text(v, right, by + 10, 18, th.textDim, w / 2 - 60, Align::Right);
                    rightW = vw + 30;
                }
            }
            int tw = w - rightW - 40;
            g.setBold(true);
            if (r.desc.empty()) g.text(r.label, x + 22, cy - 13, 20, th.text, tw);
            else g.text(r.label, x + 22, y + 13, 20, th.text, tw);
            g.setBold(false);
            if (!r.desc.empty()) g.text(r.desc, x + 22, y + 44, 15, th.textDim, tw);
            if (f) app.drawFocus(x, y, w, rowH, 12);
            int idx = i;
            app.hit(x, y, w, rowH, [this, &app, idx] {
                if (m_sel == idx || m_rows[idx].on) { if (m_rows[idx].activate) m_rows[idx].activate(app); }
                m_sel = idx;
            });
        }
        g.clip(nullptr);
        if (total > viewH) {
            int barH = std::max(40, viewH * viewH / total);
            int barY = top + (int)((viewH - barH) * (m_scroll / std::max(1.0f, (float)(total - viewH))));
            g.rrect(kContentX + kContentW + 12, barY, 5, barH, 2, th.textFaint);
        }
    }

private:
    std::vector<Row> m_rows;
    bool  m_rebuild = false;
    bool  m_bgShown = false;
    std::string m_effect = "off";
    bool  m_touchScroll = false;
    int   m_totalH = 0, m_viewH = 0;
    std::string m_vizMode;
    int   m_cat = 0;
    int   m_sel = 0;
    float m_scroll = 0;
};

class EqView : public View {
public:
    std::string title() override { return T("settings.equalizer"); }
    std::string statusText() override { return eqLabel(m_eq); }

    void onShow(App &app) override {
        m_eq = app.cfg.eq;
        YtmEqConfig live{};
        if (R_SUCCEEDED(ytmcGetEq(&live))) m_eq = live;
    }

    std::vector<std::pair<std::string, std::string>> hints() override {
        return {{GLYPH_DPAD, T("hint.adjust")}, {GLYPH_L GLYPH_R, T("eq.presets")}, {GLYPH_X, T("hint.reset")},
                {GLYPH_Y, m_eq.enabled ? T("eq.disable") : T("eq.enable")}};
    }

    void apply(App &app) {
        app.cfg.eq = m_eq;
        ytmcSetEq(&m_eq);
    }

    bool handleInput(App &app, const Input &in) override {
        if (in.pressed(HidNpadButton_Y) || in.pressed(HidNpadButton_A)) { m_eq.enabled = !m_eq.enabled; apply(app); return true; }
        if (in.pressed(HidNpadButton_L) || in.pressed(HidNpadButton_R)) {
            m_preset = (m_preset + (in.pressed(HidNpadButton_R) ? 1 : -1) + ytm::kEqPresetCount) % ytm::kEqPresetCount;
            ytm::applyEqPreset(m_eq, m_preset);
            if (m_preset != 0) m_eq.enabled = 1;
            apply(app);
            return true;
        }
        if (in.repeat(HidNpadButton_AnyLeft)) { if (m_band > 0) { m_band--; return true; } return false; }
        if (in.repeat(HidNpadButton_AnyRight)) { m_band = std::min(m_band + 1, YTM_EQ_BANDS); return true; }
        float *v = m_band == 0 ? &m_eq.preamp_db : &m_eq.gains_db[m_band - 1];
        if (in.repeat(HidNpadButton_AnyUp)) { *v = std::min(12.0f, *v + 1); m_eq.enabled = 1; apply(app); return true; }
        if (in.repeat(HidNpadButton_AnyDown)) { *v = std::max(-12.0f, *v - 1); m_eq.enabled = 1; apply(app); return true; }
        if (in.pressed(HidNpadButton_X)) { ytm::applyEqPreset(m_eq, 0); apply(app); return true; }
        return false;
    }

    void draw(App &app, int top) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int cols = YTM_EQ_BANDS + 1;
        int colW = kContentW / cols;
        int sliderTop = top + 50, sliderH = 260;
        // 0 dB line and grid
        for (int db = -12; db <= 12; db += 6) {
            int y = sliderTop + (int)((12 - db) / 24.0f * sliderH);
            g.rect(kContentX, y, kContentW, 1, db == 0 ? th.textFaint : th.divider);
            g.text((db > 0 ? "+" : "") + std::to_string(db), kContentX - 8, y - 9, 13, th.textFaint, 0, Align::Right);
        }
        for (int c = 0; c < cols; c++) {
            float val = c == 0 ? m_eq.preamp_db : m_eq.gains_db[c - 1];
            int cx = kContentX + c * colW + colW / 2;
            g.rrect(cx - 3, sliderTop, 6, sliderH, 3, th.surfaceHi);
            int zeroY = sliderTop + sliderH / 2;
            int vy = sliderTop + (int)((12 - val) / 24.0f * sliderH);
            Color fill = m_eq.enabled ? th.accent : th.textFaint;
            g.rect(cx - 3, std::min(zeroY, vy), 6, std::abs(vy - zeroY), fill);
            g.circle(cx, vy, 11, c == m_band ? th.text : fill);
            g.text(c == 0 ? T("eq.preamp") : std::string(ytm::kEqBandLabels[c - 1]), cx, sliderTop + sliderH + 18, 16,
                   c == m_band ? th.text : th.textDim, 0, Align::Center);
            char buf[16];
            snprintf(buf, sizeof(buf), "%+.0f", val);
            g.text(buf, cx, sliderTop - 34, 15, c == m_band ? th.accent : th.textFaint, 0, Align::Center);
            if (c == m_band) app.drawFocus(cx - colW / 2 + 6, sliderTop - 40, colW - 12, sliderH + 90, 10);
            int col = c;
            app.hit(cx - colW / 2, sliderTop - 20, colW, sliderH + 40, [this, &app, col, sliderTop, sliderH] {
                m_band = col;
                float v = 12.0f - (float)(app.tapY - sliderTop) / sliderH * 24.0f;
                v = std::round(std::clamp(v, -12.0f, 12.0f));
                (col == 0 ? m_eq.preamp_db : m_eq.gains_db[col - 1]) = v;
                m_eq.enabled = 1;
                apply(app);
            });
        }
        std::string state = m_eq.enabled ? T("eq.on") : T("eq.off");
        g.text(state + "  \xE2\x80\xA2  " + T("eq.hint"), kContentX, sliderTop + sliderH + 56, 17, th.textDim, kContentW);
    }

private:
    YtmEqConfig m_eq{};
    int m_band = 1;
    int m_preset = 0;
};

} // namespace

ViewPtr makeSettingsView() { return std::make_shared<SettingsView>(); }
ViewPtr makeEqView() { return std::make_shared<EqView>(); }
