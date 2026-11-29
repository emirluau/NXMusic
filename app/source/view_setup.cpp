// First-run setup: welcome, language, appearance, YouTube Music sign-in
// (Google code / cookies over Wi-Fi / cookies.txt on the SD card), Spotify,
// done. Every account step can be skipped. Re-opened from Settings or the
// account button with accountsOnly = true.
#include "views.hpp"
#include "upload_server.hpp"
#include "spotify.hpp"
#include <algorithm>

namespace {

enum Step { StWelcome, StLanguage, StAppearance, StYouTube, StSpotify, StDone };
enum YtMode { YtMenu, YtUpload, YtGuide };

constexpr int kPX = 160, kPY = 40, kPW = 960, kPH = 600;   // panel
constexpr u64 kAnimMs = 260;

float easeOut(float t) { t = 1 - t; return 1 - t * t * t; }

class SetupView : public View {
public:
    explicit SetupView(bool accountsOnly) : m_accountsOnly(accountsOnly) {
        m_steps = accountsOnly ? std::vector<Step>{StYouTube, StSpotify}
                               : std::vector<Step>{StWelcome, StLanguage, StAppearance, StYouTube, StSpotify, StDone};
    }
    ~SetupView() override {
        m_server.stop();
        if (m_rt) SDL_DestroyTexture(m_rt);
    }

    std::string title() override { return T("setup.title"); }
    bool modal() override { return true; }

    void onShow(App &app) override {
        auto langs = i18n::available();
        for (int i = 0; i < (int)langs.size(); i++) if (langs[i].code == app.cfg.language) m_sel = i;
    }

    // ------------------------------------------------------------ input
    bool handleInput(App &app, const Input &in) override {
        Step st = m_steps[m_idx];
        if (st == StYouTube && m_yt != YtMenu) {
            if (in.pressed(HidNpadButton_B)) { leaveYtMode(); return true; }
            if (m_yt == YtGuide && in.pressed(HidNpadButton_A)) { checkCookies(app); return true; }
            return true;
        }
        if (in.pressed(HidNpadButton_B)) {
            if (m_idx > 0) { m_idx--; m_sel = 0; animate(-1); }
            else if (m_accountsOnly) app.pop();
            return true;
        }
        if (in.pressed(HidNpadButton_Plus) && st != StDone) { next(app); return true; }   // skip
        int count = optionCount(app);
        if (st == StAppearance) {
            if (in.repeat(HidNpadButton_AnyUp)) { m_row = std::max(0, m_row - 1); return true; }
            if (in.repeat(HidNpadButton_AnyDown)) { m_row = std::min(2, m_row + 1); return true; }
            if (m_row < 2 && (in.repeat(HidNpadButton_AnyLeft) || in.repeat(HidNpadButton_AnyRight))) {
                int d = in.repeat(HidNpadButton_AnyRight) ? 1 : -1;
                if (m_row == 0) {
                    auto &ids = themeIds();
                    int i = (int)(std::find(ids.begin(), ids.end(), app.cfg.theme) - ids.begin());
                    app.cfg.theme = ids[(i + d + ids.size()) % ids.size()];
                } else {
                    auto &ids = accentIds();
                    int i = (int)(std::find(ids.begin(), ids.end(), app.cfg.accent) - ids.begin());
                    app.cfg.accent = ids[(i + d + ids.size()) % ids.size()];
                }
                app.saveConfig();
                app.applyAppearance();
                return true;
            }
            if (in.pressed(HidNpadButton_A)) { if (m_row == 2) next(app); else m_row++; return true; }
            return true;
        }
        if (count > 0) {
            if (in.repeat(HidNpadButton_AnyUp)) { m_sel = (m_sel + count - 1) % count; return true; }
            if (in.repeat(HidNpadButton_AnyDown)) { m_sel = (m_sel + 1) % count; return true; }
        }
        if (in.pressed(HidNpadButton_A)) { activate(app, m_sel); return true; }
        return true;
    }

    // ------------------------------------------------------------ drawing
    void draw(App &app, int) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        if (m_yt == YtUpload && m_server.received() && !m_uploadDone) {
            m_uploadDone = true;
            signedIn(app);
        }


        g.rect(0, 0, kScreenW, kScreenH, th.bg);
        // Accent glow only on the "Make it yours" page, where colours are picked.
        if (m_steps[m_idx] == StAppearance) g.gradient(0, 0, kScreenW, 360, th.accent.withAlpha(th.light ? 50 : 40), th.bg.withAlpha(0));

        // Page transition: draw the page into a texture and slide/fade it in.
        SDL_Renderer *r = g.renderer();
        float t = m_animStart ? std::min(1.0f, (float)(nowMs() - m_animStart) / kAnimMs) : 1.0f;
        bool anim = t < 1.0f;
        if (anim) {
            if (!m_rt) {
                m_rt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, kScreenW, kScreenH);
                if (m_rt) SDL_SetTextureBlendMode(m_rt, SDL_BLENDMODE_BLEND);
            }
            if (!m_rt || SDL_SetRenderTarget(r, m_rt) != 0) anim = false;
            else {
                SDL_SetRenderDrawColor(r, 0, 0, 0, 0);
                SDL_RenderClear(r);
            }
        }
        g.rrect(kPX, kPY, kPW, kPH, 22, th.panel);

        // progress dots
        int n = (int)m_steps.size();
        int dx = kScreenW / 2 - (n * 22) / 2;
        for (int i = 0; i < n; i++)
            g.rrect(dx + i * 22, kPY + kPH - 34, i == m_idx ? 18 : 8, 8, 4, i == m_idx ? th.accent : th.divider);

        switch (m_steps[m_idx]) {
        case StWelcome: drawWelcome(app); break;
        case StLanguage: drawLanguage(app); break;
        case StAppearance: drawAppearance(app); break;
        case StYouTube: drawYouTube(app); break;
        case StSpotify: drawSpotify(app); break;
        case StDone: drawDone(app); break;
        }
        if (anim) {
            SDL_SetRenderTarget(r, nullptr);
            float e = easeOut(t);
            SDL_SetTextureAlphaMod(m_rt, (uint8_t)(255 * e));
            SDL_Rect dst{(int)(m_animDir * 70 * (1 - e)), 0, kScreenW, kScreenH};
            SDL_RenderCopy(r, m_rt, nullptr, &dst);
        }

        // footer hints
        std::vector<std::pair<std::string, std::string>> h;
        if (m_steps[m_idx] != StDone && m_yt == YtMenu) h.push_back({GLYPH_PLUS, T("setup.skip")});
        if (m_idx > 0 || m_accountsOnly || m_yt != YtMenu) h.push_back({GLYPH_B, T("hint.back")});
        h.push_back({GLYPH_A, T("hint.ok")});
        int x = kScreenW - 24;
        for (int i = (int)h.size() - 1; i >= 0; i--) {
            x -= g.text(h[i].second, x, kScreenH - 44, 17, th.textDim, 0, Align::Right) + 6;
            x -= g.text(h[i].first, x, kScreenH - 47, 22, th.textDim, 0, Align::Right) + 24;
        }
    }

private:

    int optionCount(App &app) {
        switch (m_steps[m_idx]) {
        case StWelcome: return 1;
        case StLanguage: return (int)i18n::available().size();
        case StYouTube: return app.loggedIn ? 2 : 3;
        case StSpotify: return app.spotifyLoggedIn ? 2 : 4;
        case StDone: return 1;
        default: return 0;
        }
    }

    void animate(int dir) {
        m_animStart = nowMs();
        m_animDir = dir;
    }

    void next(App &app) {
        leaveYtMode(false);
        m_sel = 0;
        m_row = 0;
        if (m_idx + 1 < (int)m_steps.size()) { m_idx++; animate(+1); return; }
        finish(app);
    }

    void finish(App &app) {
        if (!app.cfg.setupDone) {
            app.cfg.setupDone = true;
            app.saveConfig();
        }
        app.pop();
    }

    // Draws a vertical list of option buttons, returns nothing; handles touch.
    void options(App &app, int x, int y, int w, const std::vector<std::pair<Gfx::Icon, std::string>> &opts,
                 const std::vector<std::string> &subs = {}) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int rowH = subs.empty() ? 56 : 70;
        for (int i = 0; i < (int)opts.size(); i++) {
            int ry = y + i * (rowH + 10);
            bool f = i == m_sel;
            g.rrect(x, ry, w, rowH, 14, f ? th.surfaceHi : th.surface);
            g.icon(opts[i].first, x + 20, ry + (rowH - 28) / 2, 28, f ? th.accent : th.textDim);
            int ty = subs.empty() ? ry + 16 : ry + 12;
            g.text(opts[i].second, x + 66, ty, 20, th.text, w - 90);
            if (!subs.empty() && i < (int)subs.size()) g.text(subs[i], x + 66, ry + 40, 15, th.textDim, w - 90);
            if (f) app.drawFocus(x, ry, w, rowH, 14);
            int idx = i;
            app.hit(x, ry, w, rowH, [this, &app, idx] { m_sel = idx; activate(app, idx); });
        }
    }

    void heading(App &app, const std::string &title, const std::string &sub, int y = kPY + 150) {
        app.gfx.text(title, kScreenW / 2, y, 34, app.th.text, kPW - 80, Align::Center);
        if (!sub.empty()) app.gfx.text(sub, kScreenW / 2, y + 50, 18, app.th.textDim, kPW - 120, Align::Center);
    }

    void drawWelcome(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        // Hand in the text colour (white on dark themes, dark on light).
        g.asset("hello.png", kScreenW / 2 - 50, kPY + 105, 100, 100, th.text);
        // "Welcome to {}" with the NXMusic wordmark in place of {}.
        std::string w = T("setup.welcome_logo");
        size_t ph = w.find("{}");
        std::string a = ph == std::string::npos ? w + " " : w.substr(0, ph), b = ph == std::string::npos ? "" : w.substr(ph + 2);
        int size = 36, lh = 60, ty = kPY + 240;
        int lw = 0, lhh = 0;
        g.assetSize("wordmark_60.png", lw, lhh);
        if (lhh) lw = lw * lh / lhh; else lw = 890 * lh / 309;
        int aw = a.empty() ? 0 : g.measure(a, size), bw = b.empty() ? 0 : g.measure(b, size);
        int x = kScreenW / 2 - (aw + lw + bw + (a.empty() ? 0 : 12)) / 2;
        if (!a.empty()) { g.text(a, x, ty, size, th.text); x += aw + 12; }
        g.asset("wordmark_60.png", x, ty + (g.lineHeight(size) - lh) / 2, lw, lh, th.text);
        x += lw;
        if (!b.empty()) g.text(b, x, ty, size, th.text);
        g.text(T("setup.welcome_sub"), kScreenW / 2, kPY + 316, 18, th.textDim, kPW - 160, Align::Center);
        options(app, kScreenW / 2 - 170, kPY + 372, 340, {{Gfx::Icon::ChevronRight, T("setup.start")}});
    }

    void drawLanguage(App &app) {
        heading(app, T("setup.language"), T("setup.language_sub"), kPY + 40);
        auto langs = i18n::available();
        std::vector<std::pair<Gfx::Icon, std::string>> o;
        for (auto &l : langs) o.push_back({l.code == app.cfg.language ? Gfx::Icon::Check : Gfx::Icon::Languages,
                                           l.code == "auto" ? T("settings.auto") : l.name});
        options(app, kScreenW / 2 - 220, kPY + 140, 440, o);
    }

    void drawAppearance(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        heading(app, T("setup.appearance"), T("setup.appearance_sub"), kPY + 40);
        // themes
        int y = kPY + 150;
        g.text(T("settings.theme"), kPX + 80, y, 18, th.textDim);
        auto &ids = themeIds();
        int cw = 240, gap = 30, x0 = kScreenW / 2 - (3 * cw + 2 * gap) / 2;
        // Three cards visible, scrolled to keep the selected theme in view.
        int cur = 0;
        for (int i = 0; i < (int)ids.size(); i++) if (ids[i] == app.cfg.theme) cur = i;
        int first = std::clamp(cur - 1, 0, std::max(0, (int)ids.size() - 3));
        if (first > 0) g.icon(Gfx::Icon::ChevronLeft, x0 - 44, y + 34 + 50, 30, th.textDim);
        if (first + 3 < (int)ids.size()) g.icon(Gfx::Icon::ChevronRight, x0 + 3 * cw + 2 * gap + 14, y + 34 + 50, 30, th.textDim);
        for (int i = first; i < first + 3 && i < (int)ids.size(); i++) {
            Theme pv = makeTheme(ids[i], app.cfg.accent);
            int x = x0 + (i - first) * (cw + gap), cy = y + 34;
            g.rrect(x, cy, cw, 130, 14, pv.bg);
            g.rrect(x + 12, cy + 12, 60, 106, 8, pv.panel);
            g.rrect(x + 82, cy + 12, cw - 94, 106, 8, pv.panel);
            g.rrect(x + 94, cy + 26, 70, 12, 6, pv.text);
            g.rrect(x + 94, cy + 48, 110, 10, 5, pv.textDim);
            g.rrect(x + 94, cy + 84, 50, 22, 11, pv.accent);
            bool sel = app.cfg.theme == ids[i];
            g.text(T("theme." + ids[i]), x + cw / 2, cy + 140, 17, sel ? th.text : th.textDim, cw, Align::Center);
            if (sel) {
                if (m_row == 0) app.drawFocus(x, cy, cw, 130, 14);
                else g.rrectOutline(x - 3, cy - 3, cw + 6, 136, 16, 3, th.accent);
            }
            std::string id = ids[i];
            app.hit(x, cy, cw, 130, [this, &app, id] { m_row = 0; app.cfg.theme = id; app.saveConfig(); app.applyAppearance(); });
        }
        // accents
        y += 230;
        g.text(T("settings.accent"), kPX + 80, y, 18, th.textDim);
        auto &acc = accentIds();
        int sw = 56, sg = 22, ax = kScreenW / 2 - ((int)acc.size() * sw + ((int)acc.size() - 1) * sg) / 2;
        for (int i = 0; i < (int)acc.size(); i++) {
            int x = ax + i * (sw + sg);
            if (acc[i] == "cover") {   // "from cover": show the placeholder cover instead of a colour
                g.circle(x + sw / 2, y + 64, sw / 2, th.surface);
                g.imageRound("romfs:/assets/placeholder.png", x + sw / 2, y + 64, sw / 2, th.surface);
            } else {
                g.circle(x + sw / 2, y + 64, sw / 2, accentColor(acc[i]));
            }
            bool sel = app.cfg.accent == acc[i];
            if (sel) {
                g.icon(Gfx::Icon::Check, x + 14, y + 50, 28, rgb(0xFFFFFF));
                if (m_row == 1) app.drawFocus(x, y + 36, sw, sw, sw / 2);
            }
            std::string id = acc[i];
            app.hit(x, y + 36, sw, sw, [this, &app, id] { m_row = 1; app.cfg.accent = id; app.saveConfig(); app.applyAppearance(); });
        }
        // continue
        int bw = 300, bx = kScreenW / 2 - bw / 2, by = kPY + kPH - 96;
        g.rrect(bx, by, bw, 50, 25, th.accent);
        g.text(T("setup.continue"), kScreenW / 2, by + 13, 20, th.accentText, 0, Align::Center);
        if (m_row == 2) app.drawFocus(bx, by, bw, 50, 25);
        app.hit(bx, by, bw, 50, [this, &app] { next(app); });
    }

    // ---- YouTube Music
    void drawYouTube(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        g.asset("youtube.png", kScreenW / 2 - 40, kPY + 30, 80, 56, th.text);
        if (m_yt == YtUpload) { drawUpload(app); return; }
        if (m_yt == YtGuide) { drawGuide(app); return; }
        if (app.loggedIn) {
            heading(app, T("setup.yt_title"), i18n::trf("setup.signed_in_as", app.account.empty() ? "YouTube Music" : app.account), kPY + 126);
            options(app, kScreenW / 2 - 230, kPY + 250, 460,
                    {{Gfx::Icon::ChevronRight, T("setup.continue")}, {Gfx::Icon::LogOut, T("login.signout")}});
            return;
        }
        heading(app, T("setup.yt_title"), T("setup.yt_sub"), kPY + 124);
        options(app, kScreenW / 2 - 300, kPY + 234, 600,
                {{Gfx::Icon::Phone, T("setup.yt_upload")},
                 {Gfx::Icon::Cookie, T("setup.yt_sd")}, {Gfx::Icon::ChevronRight, T("setup.later")}},
                {T("setup.yt_upload_sub"), T("setup.yt_sd_sub"), T("setup.later_sub")});
        (void)th;
    }

    void drawUpload(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        heading(app, T("setup.upload_title"), "", kPY + 124);
        if (!m_server.running()) {
            g.text(T("status.error") + ": " + m_server.lastError(), kScreenW / 2, kPY + 220, 18, th.text, kPW - 100, Align::Center);
            return;
        }
        int qs = 230, qx = kPX + 90, qy = kPY + 180;
        g.qr(m_server.url(), qx, qy, qs);
        int tx = qx + qs + 60, tw = kPX + kPW - 60 - tx;
        g.text(T("setup.upload_step1"), tx, qy, 19, th.textDim, tw);
        g.text(m_server.url(), tx, qy + 32, 22, th.text, tw);
        g.text(T("setup.upload_step2"), tx, qy + 84, 17, th.textDim, tw);
        g.text(T("setup.upload_step3"), tx, qy + 114, 17, th.textDim, tw);
        g.text(T("setup.upload_step4"), tx, qy + 144, 17, th.textDim, tw);
        if (m_uploadDone) g.text(T("setup.upload_got"), tx, qy + 200, 19, th.accent, tw);
        else { app.drawSpinner(tx + 14, qy + 214, 10); g.text(T("setup.upload_waiting"), tx + 36, qy + 204, 17, th.textDim, tw - 40); }
        g.text(T("setup.upload_note"), kScreenW / 2, kPY + kPH - 84, 15, th.textFaint, kPW - 120, Align::Center);
    }

    void drawGuide(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        heading(app, T("setup.guide_title"), "", kPY + 124);
        int x = kPX + 90, y = kPY + 180, w = kPW - 180;
        for (int i = 1; i <= 5; i++) {
            g.circle(x + 14, y + 14, 14, th.accent);
            g.text(std::to_string(i), x + 14, y + 3, 17, th.accentText, 0, Align::Center);
            g.text(T("setup.guide_" + std::to_string(i)), x + 44, y + 2, 18, th.text, w - 44);
            y += 48;
        }
        g.rrect(x, y + 4, w, 46, 10, th.surface);
        g.text("SD:/config/nxmusic/cookies.txt", x + w / 2, y + 15, 20, th.accent, w - 20, Align::Center);
        int bw = 320, bx = kScreenW / 2 - bw / 2, by = y + 70;
        g.rrect(bx, by, bw, 48, 24, th.accent);
        g.text(m_checking ? T("status.loading") : T("setup.guide_check"), kScreenW / 2, by + 12, 19, th.accentText, 0, Align::Center);
        app.drawFocus(bx, by, bw, 48, 24);
        app.hit(bx, by, bw, 48, [this, &app] { checkCookies(app); });
    }

    // ---- Spotify
    void drawSpotify(App &app) {
        Gfx &g = app.gfx;
        g.asset("spotify.png", kScreenW / 2 - 30, kPY + 28, 60, 60, app.th.text);
        if (app.spotifyLoggedIn) {
            heading(app, "Spotify", i18n::trf("setup.signed_in_as", app.spotifyUser.empty() ? "Spotify" : app.spotifyUser), kPY + 126);
            options(app, kScreenW / 2 - 230, kPY + 250, 460,
                    {{Gfx::Icon::ChevronRight, T("setup.continue")}, {Gfx::Icon::LogOut, T("spotify.logout")}});
            return;
        }
        heading(app, T("setup.sp_title"), T("spotify.connect_body"), kPY + 118);
        std::string idState = app.cfg.spotifyClientId.empty() ? T("spotify.no_client_id") : app.cfg.spotifyClientId.substr(0, 8) + "\xE2\x80\xA6";
        options(app, kScreenW / 2 - 300, kPY + 206, 600,
                {{Gfx::Icon::Sliders, T("spotify.set_client_id")}, {Gfx::Icon::Phone, T("spotify.login_phone")},
                 {Gfx::Icon::Globe, T("spotify.login_console")}, {Gfx::Icon::ChevronRight, T("setup.later")}},
                {idState, T("spotify.login_phone_sub"), T("setup.sp_console_sub"), T("setup.later_sub")});
        g.text(T("setup.sp_note"), kScreenW / 2, kPY + 532, 15, app.th.textFaint, kPW - 120, Align::Center);
    }

    void drawDone(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        g.circle(kScreenW / 2, kPY + 130, 56, th.accent);
        g.icon(Gfx::Icon::Check, kScreenW / 2 - 32, kPY + 98, 64, th.accentText);
        heading(app, T("setup.done"), T("setup.done_sub"), kPY + 220);
        options(app, kScreenW / 2 - 170, kPY + 360, 340, {{Gfx::Icon::Music, T("setup.finish")}});
    }

    // ------------------------------------------------------------ actions
    void activate(App &app, int i) {
        switch (m_steps[m_idx]) {
        case StWelcome: next(app); break;
        case StLanguage: {
            auto langs = i18n::available();
            if (i < (int)langs.size() && langs[i].code != app.cfg.language) {
                app.cfg.language = langs[i].code;
                app.saveConfig();
                app.applyAppearance();
            }
            next(app);
            break;
        }
        case StYouTube:
            if (app.loggedIn) {
                if (i == 0) next(app);
                else app.signOutYouTube();
                break;
            }
            if (i == 0) {
                animate(+1);
                m_yt = YtUpload;
                m_uploadDone = false;
                m_server.start(8080);
            } else if (i == 1) { animate(+1); m_yt = YtGuide; }
            else next(app);
            break;
        case StSpotify:
            if (app.spotifyLoggedIn) {
                if (i == 0) next(app);
                else app.spotifyMenu();
                break;
            }
            if (i == 0) {
                std::string id = app.keyboard(T("spotify.client_id_prompt"), app.cfg.spotifyClientId);
                while (!id.empty() && isspace((unsigned char)id.back())) id.pop_back();
                if (!id.empty()) { app.cfg.spotifyClientId = id; app.saveConfig(); app.reloadSpotify(); }
            } else if (i == 1) app.spotifyLoginPhone();
            else if (i == 2) app.spotifyLoginConsole();
            else next(app);
            break;
        case StDone: finish(app); break;
        default: break;
        }
    }

    void leaveYtMode(bool anim = true) {
        if (anim && m_yt != YtMenu) animate(-1);
        m_server.stop();
        m_yt = YtMenu;
    }

    void signedIn(App &app) {
        app.reloadSession();
        app.toast(T("login.signed_in"));
        if (app.service) ytmcReloadConfig();
        // Move on once the session is loaded.
        std::weak_ptr<View> weak = shared_from_this();
        app.async([] {}, [weak, &app] {
            auto self = std::static_pointer_cast<SetupView>(weak.lock());
            if (self && self->m_steps[self->m_idx] == StYouTube) self->next(app);
        });
    }

    void checkCookies(App &app) {
        if (m_checking) return;
        m_checking = true;
        auto ok = std::make_shared<bool>(false);
        std::weak_ptr<View> weak = shared_from_this();
        app.async([ok] {
                      ytm::Cookies c;
                      *ok = c.load(ytm::kCookieFile) && (!c.get("SAPISID").empty() || !c.get("__Secure-3PAPISID").empty());
                  },
                  [weak, ok, &app] {
                      auto self = std::static_pointer_cast<SetupView>(weak.lock());
                      if (!self) return;
                      self->m_checking = false;
                      if (*ok) { self->m_yt = YtMenu; self->signedIn(app); }
                      else app.toast(T("setup.guide_missing"));
                  });
    }

    bool m_accountsOnly;
    std::vector<Step> m_steps;
    int  m_idx = 0, m_sel = 0, m_row = 0;
    YtMode m_yt = YtMenu;
    // Cookie upload
    UploadServer m_server;
    bool m_uploadDone = false;
    bool m_checking = false;
    // transitions
    u64 m_animStart = 0;
    int m_animDir = 1;
    SDL_Texture *m_rt = nullptr;
};

// Spotify sign-in from a phone/PC: the console serves a small page (QR code)
// that links to Spotify's sign-in; the user pastes back the address they land
// on. Needed because the console web applet is often unavailable.
class SpotifyPhoneView : public View {
public:
    std::string title() override { return "Spotify"; }
    bool modal() override { return true; }
    ~SpotifyPhoneView() override { m_server.stop(); }

    void onShow(App &app) override {
        if (m_started) return;
        m_started = true;
        m_pk = spotify::makePkce();
        m_server.startSpotify(spotify::authorizeUrl(app.cfg.spotifyClientId, spotify::kConsoleRedirect, m_pk));
    }

    bool handleInput(App &app, const Input &in) override {
        if (in.pressed(HidNpadButton_B)) { app.pop(); return true; }
        return true;
    }

    void draw(App &app, int) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        if (m_server.received() && !m_done) {
            m_done = true;
            std::string back = m_server.spotifyReturnUrl();
            std::string code = spotify::queryParam(back, "code");
            if (spotify::queryParam(back, "state") != m_pk.state || code.empty()) {
                app.toast(T("spotify.login_failed"));
            } else {
                app.spotifyExchange(code, m_pk.verifier, spotify::kConsoleRedirect);
            }
            m_server.stop();
            app.pop();
            return;
        }
        g.rect(0, 0, kScreenW, kScreenH, th.bg);
        g.rrect(kPX, kPY, kPW, kPH, 22, th.panel);
        g.asset("spotify.png", kScreenW / 2 - 30, kPY + 28, 60, 60, app.th.text);
        g.text(T("spotify.phone_title"), kScreenW / 2, kPY + 124, 30, th.text, kPW - 80, Align::Center);
        if (!m_server.running()) {
            g.text(T("status.error") + ": " + m_server.lastError(), kScreenW / 2, kPY + 240, 18, th.text, kPW - 100, Align::Center);
        } else {
            int qs = 230, qx = kPX + 90, qy = kPY + 180;
            g.qr(m_server.url(), qx, qy, qs);
            int tx = qx + qs + 60, tw = kPX + kPW - 60 - tx;
            g.text(T("spotify.phone_step1"), tx, qy, 19, th.textDim, tw);
            g.text(m_server.url(), tx, qy + 32, 22, th.text, tw);
            g.text(T("spotify.phone_step2"), tx, qy + 84, 17, th.textDim, tw);
            g.text(T("spotify.phone_step3"), tx, qy + 114, 17, th.textDim, tw);
            g.text(T("spotify.phone_step4"), tx, qy + 144, 17, th.textDim, tw);
            app.drawSpinner(tx + 14, qy + 214, 10);
            g.text(T("setup.upload_waiting"), tx + 36, qy + 204, 17, th.textDim, tw - 40);
        }
        g.text(T("spotify.phone_note"), kScreenW / 2, kPY + kPH - 84, 15, th.textFaint, kPW - 120, Align::Center);
        g.text(GLYPH_B " " + T("hint.back"), kScreenW - 24, kScreenH - 44, 17, th.textDim, 0, Align::Right);
    }

private:
    UploadServer m_server;
    spotify::Pkce m_pk;
    bool m_started = false, m_done = false;
};

} // namespace

ViewPtr makeSpotifyPhoneView() { return std::make_shared<SpotifyPhoneView>(); }

ViewPtr makeSetupView(bool accountsOnly) { return std::make_shared<SetupView>(accountsOnly); }
