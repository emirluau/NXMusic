// Settings and equalizer screens.
#include "views.hpp"
#include "ytm/eq_presets.hpp"
#include "visualizer.hpp"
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

class SettingsView : public View {
public:
    struct Row {
        std::string header;                              // non-empty => section header
        std::string label;
        std::function<std::string(App &)> value;
        std::function<void(App &, int)> change;          // left/right
        std::function<void(App &)> activate;             // A
    };

    std::string title() override { return T("nav.settings"); }

    void onShow(App &app) override { m_vizMode = app.cfg.vizMode; build(); }

    void build() {
        m_rows.clear();
        auto header = [&](const std::string &h) { Row r; r.header = h; m_rows.push_back(r); };
        auto row = [&](const std::string &l, std::function<std::string(App &)> v, std::function<void(App &, int)> c,
                       std::function<void(App &)> a = nullptr) {
            Row r; r.label = l; r.value = v; r.change = c; r.activate = a;
            if (!r.activate && r.change) r.activate = [c](App &app) { c(app, +1); };
            m_rows.push_back(r);
        };

        header(T("settings.appearance"));
        row(T("settings.language"),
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
        row(T("settings.home_source"), [](App &app) { return app.cfg.homeSource == "spotify" ? std::string("Spotify") : std::string("YouTube Music"); },
            [](App &app, int) {
                app.cfg.homeSource = app.cfg.homeSource == "spotify" ? "youtube" : "spotify";
                app.saveConfig();
                if (app.cfg.homeSource == "spotify" && !app.spotifyLoggedIn) app.toast(T("home.spotify_login"));
                app.refreshHome();
            });
        row(T("settings.notify_track"), [](App &app) { return T(app.cfg.notifyTrack ? "settings.on" : "settings.off"); },
            [](App &app, int) {
                app.cfg.notifyTrack = !app.cfg.notifyTrack;
                app.saveConfig();
                if (app.service) ytmcReloadConfig();
            });
        row(T("settings.theme"), [](App &app) { return T("theme." + app.cfg.theme); },
            [](App &app, int d) { app.cfg.theme = themeIds()[cycleIndex(themeIds(), app.cfg.theme, d)]; app.saveConfig(); app.applyAppearance(); });
        row(T("settings.accent"), [](App &app) { return T("accent." + app.cfg.accent); },
            [](App &app, int d) { app.cfg.accent = accentIds()[cycleIndex(accentIds(), app.cfg.accent, d)]; app.saveConfig(); app.applyAppearance(); });
        row(T("settings.ui_scale"), [](App &app) { return std::to_string(app.cfg.uiScale) + "%"; },
            [](App &app, int d) {
                static const int steps[] = {80, 90, 100, 110, 120, 130};
                int i = 0;
                for (int k = 0; k < 6; k++) if (steps[k] <= app.cfg.uiScale) i = k;
                i = std::clamp(i + d, 0, 5);
                app.cfg.uiScale = steps[i];
                app.saveConfig();
            }, [](App &) {});
        row(T("settings.background"),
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
        row(T("settings.background_dim"), [](App &app) { return std::to_string(app.cfg.backgroundDim) + "%"; },
            [](App &app, int d) { app.cfg.backgroundDim = std::clamp(app.cfg.backgroundDim + d * 10, 0, 90); app.saveConfig(); },
            [](App &) {});
        row(T("settings.background_blur"),
            [](App &app) { return app.cfg.backgroundBlur ? std::to_string(app.cfg.backgroundBlur) + " / 5" : T("settings.off"); },
            [](App &app, int d) { app.cfg.backgroundBlur = std::clamp(app.cfg.backgroundBlur + d, 0, 5); app.saveConfig(); },
            [](App &) {});

        // Visualizer: mode + the settings of the selected mode.
        header(T("settings.visualizer"));
        row(T("settings.visualizer_mode"), [](App &app) { return T("viz." + viz::mode(app.cfg.vizMode).id); },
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
            row("    " + T("viz.p." + key),
                [md, key](App &app) {
                    for (auto &pp : viz::mode(md).params) if (pp.key == key) return viz::valueText(pp, viz::get(app.cfg, md, key));
                    return std::string();
                },
                [md, key, step](App &app, int d) {
                    viz::set(app.cfg, md, key, viz::get(app.cfg, md, key) + d * step);
                    app.saveConfig();
                });
        }

        header(T("settings.playback"));
        row(T("settings.volume"), [](App &app) { return std::to_string((int)std::lround(app.status.volume * 100)) + "%"; },
            [](App &app, int d) { app.setVolume(std::round((app.status.volume + d * 0.05f) * 20.0f) / 20.0f); }, [](App &) {});
        row(T("settings.equalizer"), [](App &app) { return eqLabel(app.cfg.eq); }, nullptr,
            [](App &app) { app.push(makeEqView()); });
        row(T("settings.sleep_timer"),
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
                if (d > 0 && steps[i] == left && i < 5) i++;
                else if (d > 0 && steps[i] < left && i < 5) i++;
                else if (d < 0 && steps[i] == left && i > 0) i--;
                if (app.service) ytmcSetSleepTimer((u32)steps[i]);
            });
        row(T("settings.speed"),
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
        row(T("settings.crossfade"),
            [](App &app) { return app.cfg.crossfadeSec ? std::to_string(app.cfg.crossfadeSec) + " s" : T("settings.off"); },
            [](App &app, int d) { app.cfg.crossfadeSec = std::clamp(app.cfg.crossfadeSec + d, 0, 12); app.saveConfig(); });
        row(T("settings.headphone_pause"), [](App &app) { return T(app.cfg.headphonePause ? "settings.on" : "settings.off"); },
            [](App &app, int) { app.cfg.headphonePause = !app.cfg.headphonePause; app.saveConfig(); });
        row(T("settings.lyric_offset"),
            [](App &app) {
                char b[16];
                snprintf(b, sizeof(b), "%+.2f s", app.cfg.lyricOffsetMs / 1000.0);
                return std::string(b);
            },
            [](App &app, int d) { app.cfg.lyricOffsetMs = std::clamp(app.cfg.lyricOffsetMs + d * 250, -5000, 5000); app.saveConfig(); });
        row(T("settings.quality"), [](App &app) { return app.cfg.highQuality ? T("settings.quality_high") : T("settings.quality_low"); },
            [](App &app, int) { app.cfg.highQuality = !app.cfg.highQuality; app.saveConfig(); });
        row(T("settings.download_quality"), [](App &app) { return app.cfg.downloadHighQuality ? T("settings.quality_high") : T("settings.quality_low"); },
            [](App &app, int) { app.cfg.downloadHighQuality = !app.cfg.downloadHighQuality; app.saveConfig(); });
        row(T("settings.autoradio"), [](App &app) { return app.cfg.autoRadio ? T("settings.on") : T("settings.off"); },
            [](App &app, int) { app.cfg.autoRadio = !app.cfg.autoRadio; app.saveConfig(); });

        header(T("settings.content"));
        row(T("settings.region"),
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

        header(T("settings.account"));
        row("YouTube Music",
            [](App &app) { return app.loggedIn ? (app.account.empty() ? T("settings.logged_in") : app.account) : T("settings.not_logged_in"); },
            nullptr, [](App &app) {
                std::vector<MenuOption> o = {{T("login.setup"), [&app] { app.openSetup(true); }}};
                o.push_back({T("login.reload_cookies"), [&app] { app.reloadSession(); app.toast(T("toast.session_reloaded")); }});
                if (app.loggedIn) o.push_back({T("login.signout"), [&app] { app.signOutYouTube(); }});
                o.push_back({T("dialog.cancel"), nullptr});
                app.menu("YouTube Music", o);
            });
        row("Spotify",
            [](App &app) {
                if (app.cfg.spotifyClientId.empty()) return T("spotify.no_client_id");
                if (!app.spotifyLoggedIn) return T("settings.not_logged_in");
                return app.spotifyUser.empty() ? T("settings.logged_in") : app.spotifyUser;
            },
            nullptr, [](App &app) { app.spotifyMenu(); });
        row(T("settings.run_setup"), [](App &) { return std::string(); }, nullptr, [](App &app) { app.openSetup(false); });

        header(T("settings.service"));
        row(T("settings.service_status"), [](App &app) { return app.service ? T("settings.running") : T("settings.not_running"); }, nullptr,
            [](App &app) {
                if (app.service) { app.toast(T("settings.running")); return; }
                if (app.ensureService()) app.toast(T("toast.service_started"));
                else app.toast(T("toast.service_failed"));
            });
        row(T("settings.service_stop"), [](App &) { return std::string(); }, nullptr,
            [](App &app) {
                app.menu(T("settings.service_stop") + "?", {
                    {T("dialog.yes"), [&app] { ytmcShutdown(); ytmcExit(); app.service = false; app.toast(T("toast.service_stopped")); }},
                    {T("dialog.no"), [] {}},
                });
            });

        header(T("settings.storage"));
        row(T("settings.clear_images"), [](App &) { return std::string(); }, nullptr,
            [](App &app) { app.gfx.clearImageCache(); app.toast(T("toast.done")); });
        row(T("settings.clear_downloads"), [](App &) { return std::string(); }, nullptr,
            [](App &app) { app.dl.clearFinished(); app.toast(T("toast.done")); });

        header(T("settings.about"));
        row("NXMusic by emoc4n", [](App &) { return std::string("v" APP_VERSION_STR); }, nullptr, [](App &) {});
        row(T("settings.update_source"),
            [](App &app) { return app.cfg.updateRepo.empty() ? T("settings.none") : app.cfg.updateRepo; }, nullptr,
            [](App &app) {
                std::string r = app.keyboard(T("settings.update_source_hint"), app.cfg.updateRepo);
                if (r == app.cfg.updateRepo) return;
                app.cfg.updateRepo = r;
                app.saveConfig();
            });
        row(T("settings.auto_update"), [](App &app) { return app.cfg.autoUpdateCheck ? T("settings.on") : T("settings.off"); },
            [](App &app, int) { app.cfg.autoUpdateCheck = !app.cfg.autoUpdateCheck; app.saveConfig(); });
        row(T("settings.check_updates"), [](App &) { return std::string(); }, nullptr,
            [](App &app) { app.checkForUpdate(); });
        row(T("bug.title"), [](App &) { return std::string(); }, nullptr,
            [](App &app) { app.push(makeBugReportView(app)); });
        row(T("settings.paths"), [](App &) { return std::string(ytm::kConfigDir); }, nullptr, [](App &) {});

        m_sel = std::clamp(m_sel, 0, (int)m_rows.size() - 1);
        if (!m_rows[m_sel].header.empty()) m_sel++;
    }

    bool move(int dir) {
        int i = m_sel;
        do { i += dir; } while (i >= 0 && i < (int)m_rows.size() && !m_rows[i].header.empty());
        if (i < 0 || i >= (int)m_rows.size()) return false;   // let the app move focus to the bars
        m_sel = i;
        return true;
    }

    std::vector<std::pair<std::string, std::string>> hints() override {
        if (m_sel >= 0 && m_sel < (int)m_rows.size() && m_rows[m_sel].change) return {{GLYPH_DPAD, T("hint.change")}};
        return {};
    }

    bool handleInput(App &app, const Input &in) override {
        if (m_rows.empty()) { m_vizMode = app.cfg.vizMode; build(); }
        if (in.repeat(HidNpadButton_AnyUp)) return move(-1);
        if (in.repeat(HidNpadButton_AnyDown)) return move(+1);
        Row &r = m_rows[m_sel];
        if (in.repeat(HidNpadButton_AnyLeft)) { if (r.change) { r.change(app, -1); return true; } return false; }
        if (in.repeat(HidNpadButton_AnyRight)) { if (r.change) r.change(app, +1); return true; }
        if (in.pressed(HidNpadButton_A)) { if (r.activate) r.activate(app); return true; }
        return false;
    }

    void draw(App &app, int top) override {
        if (m_rebuild || m_vizMode != app.cfg.vizMode) {   // visualizer mode changed: its settings rows change
            m_rebuild = false;
            m_vizMode = app.cfg.vizMode;
            int sel = m_sel;
            build();
            m_sel = std::clamp(sel, 0, (int)m_rows.size() - 1);
        }
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int bottom = kContentBottom, viewH = bottom - top;
        const int rowH = 58, headH = 48;
        int y = 0, selY = 0, total = 0;
        for (int i = 0; i < (int)m_rows.size(); i++) {
            if (i == m_sel) selY = y;
            y += m_rows[i].header.empty() ? rowH : headH;
        }
        total = y;
        if (selY - headH < m_scroll) m_scroll = (float)std::max(0, selY - headH);
        if (selY + rowH > m_scroll + viewH) m_scroll = (float)(selY + rowH - viewH);
        SDL_Rect clip{kContentX - 16, top, kContentW + 40, viewH};
        g.clip(&clip);
        y = top - (int)m_scroll;
        for (int i = 0; i < (int)m_rows.size(); i++) {
            const Row &r = m_rows[i];
            if (!r.header.empty()) {
                if (y > top - headH && y < bottom) g.text(r.header, kContentX, y + 16, 18, th.accent);
                y += headH;
                continue;
            }
            if (y > top - rowH && y < bottom) {
                bool f = i == m_sel;
                g.rrect(kContentX - 8, y + 2, kContentW + 16, rowH - 6, 8, f ? th.surfaceHi : th.surface);
                g.text(r.label, kContentX + 12, y + 15, 20, th.text, kContentW / 2);
                std::string v = r.value ? r.value(app) : "";
                if (!v.empty()) {
                    std::string shown = r.change ? "\xE2\x97\x80  " + v + "  \xE2\x96\xB6" : v;
                    g.text(shown, kContentX + kContentW - 12, y + 15, 19, f ? th.accent : th.textDim, kContentW / 2 - 20, Align::Right);
                }
                if (f) app.drawFocus(kContentX - 8, y + 2, kContentW + 16, rowH - 6, 8);
                int idx = i;
                app.hit(kContentX - 8, y + 2, kContentW + 16, rowH - 6, [this, &app, idx] {
                    if (m_sel == idx && m_rows[idx].activate) m_rows[idx].activate(app);
                    m_sel = idx;
                });
            }
            y += rowH;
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
    std::string m_vizMode;
    int   m_sel = 1;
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
