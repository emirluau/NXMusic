// Full-screen player: large cover on the left, synced lyrics (or the queue)
// on the right, over a gradient taken from the cover colour. The app keeps
// drawing the player bar underneath.
#include "views.hpp"
#include "visualizer.hpp"
#include <algorithm>
#include <cmath>

namespace {

std::string bigThumb(const std::string &url) {
    auto p = url.rfind("=w");
    if (p != std::string::npos && url.find("googleusercontent") != std::string::npos)
        return url.substr(0, p) + "=w544-h544-l90-rj";
    auto vi = url.find("/vi/");
    if (vi != std::string::npos) {
        auto slash = url.find('/', vi + 4);
        if (slash != std::string::npos) return url.substr(0, slash) + "/hqdefault.jpg";
    }
    return url;
}


// Derived from the logical screen size so the interface-size setting applies here too.
#define kAreaH (kPlayerY - 6)               // above the player bar
#define kLyricX (kScreenW / 2)
#define kLyricW (kScreenW - kScreenW / 2 - 80)
#define kLyricBottom (kAreaH - 24)
constexpr int kLyricTop = 92;
constexpr int kLineGap = 22, kLyricSize = 30;
constexpr int kLyricNowSize = 36;   // the line being sung (lines are wrapped for this size)

class NowPlayingView : public View {
public:
    std::string title() override { return T("nav.nowplaying"); }
    bool fullscreen() override { return true; }

    std::vector<std::pair<std::string, std::string>> hints() override {
        if (m_moving >= 0) return {{GLYPH_DPAD, T("queue.move_hint")}, {GLYPH_A, T("queue.done")}};
        if (m_showQueue) return {{GLYPH_X, T("hint.shuffle")}, {GLYPH_Y, T("player.lyrics")}, {GLYPH_A, T("queue.options")}};
        std::vector<std::pair<std::string, std::string>> h = {{"RS", T("hint.visualizer")}, {GLYPH_L GLYPH_R, T("hint.seek")}, {GLYPH_X, T("hint.shuffle")},
                {GLYPH_Y, T("hint.queue")}, {GLYPH_A, T("hint.play_pause")}};
        if (m_hasLyrics) h.insert(h.begin(), {"LS", T("hint.lyric_card")});
        return h;
    }

    void syncQueue(App &app) {
        if (app.status.queue_revision == m_queueRev && !m_queue.empty() == (app.status.queue_length > 0)) return;
        m_queueRev = app.status.queue_revision;
        m_queue.clear();
        std::vector<YtmTrack> buf(64);
        u32 off = 0;
        while (off < app.status.queue_length) {
            u32 n = 0;
            if (R_FAILED(ytmcGetQueue(off, buf.data(), (u32)buf.size(), &n)) || n == 0) break;
            m_queue.insert(m_queue.end(), buf.begin(), buf.begin() + n);
            off += n;
        }
    }

    bool scrollBy(App &, int, int, int, int dy) override {
        if (!dy) return false;
        if (m_showQueue) {
            // Queue list: move the selection one row per row height dragged.
            m_dragAcc += dy;
            while (m_dragAcc <= -58 && m_queueSel + 1 < (int)m_queue.size()) { m_queueSel++; m_dragAcc += 58; }
            while (m_dragAcc >= 58 && m_queueSel > 0) { m_queueSel--; m_dragAcc -= 58; }
            if (std::abs(m_dragAcc) >= 58) m_dragAcc = 0;   // at an end
            return true;
        }
        m_manualScroll -= dy;               // lyrics: scroll by hand, re-follow after a few seconds
        m_manualUntil = nowMs() + 4000;
        return true;
    }

    bool handleInput(App &app, const Input &in) override {
        const YtmStatus &s = app.status;
        // Right stick left/right: cycle visualizer modes.
        if (in.rstick & (HidNpadButton_StickRLeft | HidNpadButton_StickRRight)) {
            auto &ms = viz::modes();
            int i = 0;
            for (int k = 0; k < (int)ms.size(); k++) if (ms[k].id == app.cfg.vizMode) i = k;
            i = (i + ((in.rstick & HidNpadButton_StickRRight) ? 1 : -1) + (int)ms.size()) % (int)ms.size();
            app.cfg.vizMode = ms[i].id;
            app.saveConfig();
            app.toast(T("settings.visualizer") + ": " + T("viz." + ms[i].id));
            return true;
        }
        if (m_moving >= 0) {   // move mode: up/down carries the song, A/B drops it
            int n = (int)m_queue.size();
            int d = in.repeat(HidNpadButton_AnyUp) ? -1 : in.repeat(HidNpadButton_AnyDown) ? 1 : 0;
            if (d && m_moving + d >= 0 && m_moving + d < n) {
                if (R_SUCCEEDED(ytmcMoveInQueue((u32)m_moving, (u32)(m_moving + d)))) {
                    std::swap(m_queue[m_moving], m_queue[m_moving + d]);
                    m_moving += d; m_queueSel = m_moving;
                }
            }
            if (in.pressed(HidNpadButton_A) || in.pressed(HidNpadButton_B) || in.pressed(HidNpadButton_Y)) m_moving = -1;
            return true;
        }
        if (in.pressed(HidNpadButton_StickL) && !m_showQueue && m_hasLyrics) {   // lyric card from the current line
            int cur = lyricLineAt(app.lyrics, (uint32_t)std::max<int64_t>(0, (int64_t)s.position_ms - app.cfg.lyricOffsetMs));
            app.push(makeLyricCardView(std::max(0, cur)));
            return true;
        }
        if (in.pressed(HidNpadButton_Y)) {
            m_showQueue = !m_showQueue;
            m_queueSel = std::max(0, s.queue_index);
            return true;
        }
        if (in.repeat(HidNpadButton_L)) { ytmcSeek(s.position_ms > 10000 ? s.position_ms - 10000 : 0); return true; }
        if (in.repeat(HidNpadButton_R)) { ytmcSeek(s.position_ms + 10000); return true; }
        if (in.repeat(HidNpadButton_AnyLeft)) { ytmcPrev(); return true; }
        if (in.repeat(HidNpadButton_AnyRight)) { ytmcNext(); return true; }
        if (m_showQueue) {
            if (in.repeat(HidNpadButton_AnyUp)) { if (m_queueSel > 0) m_queueSel--; return true; }
            if (in.repeat(HidNpadButton_AnyDown)) { if (m_queueSel + 1 < (int)m_queue.size()) m_queueSel++; return true; }
            if (in.pressed(HidNpadButton_A) && m_queueSel < (int)m_queue.size()) { songMenu(app, m_queueSel); return true; }
            if (in.pressed(HidNpadButton_X)) { ytmcSetShuffle(!s.shuffle); return true; }
            return false;
        }
        // Lyrics: up/down scroll manually (synced lyrics re-follow after a few seconds).
        if (in.repeat(HidNpadButton_AnyUp)) { m_manualScroll -= 80; m_manualUntil = nowMs() + 4000; return true; }
        if (in.repeat(HidNpadButton_AnyDown)) { m_manualScroll += 80; m_manualUntil = nowMs() + 4000; return true; }
        if (in.pressed(HidNpadButton_A)) { ytmcTogglePause(); return true; }
        if (in.pressed(HidNpadButton_X)) { ytmcSetShuffle(!s.shuffle); return true; }
        return false;
    }

    void draw(App &app, int) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        const YtmStatus &s = app.status;
        if (app.npMode >= 0) {   // opened from the bar's lyrics / queue button
            m_showQueue = app.npMode == 1;
            m_queueSel = std::max(0, s.queue_index);
            app.npMode = -1;
        }
        bool has = s.queue_index >= 0;
        std::string cover = has ? bigThumb(s.track.thumb) : "";

        // Backdrop + visualizer (see visualizer.cpp).
        // No lyrics to show: the cover moves to the middle (animated).
        bool centred = !m_showQueue && (!has || (!app.lyricsLoading && (app.lyrics.lines.empty() || app.lyrics.instrumental)));
        m_hasLyrics = has && !app.lyrics.lines.empty() && !app.lyrics.instrumental;
        int artS = std::max(200, std::min(400, kAreaH - 224));
        float targetX = centred ? (kScreenW - artS) / 2.0f : (float)std::max(40, (kLyricX - artS) / 2 + 30);
        m_artX += (targetX - m_artX) * 0.15f;
        if (std::fabs(targetX - m_artX) < 0.5f) m_artX = targetX;
        int artX = (int)m_artX, artY = 110;
        viz::Layout lay{artX, artY, artS, kScreenW, kAreaH};
        m_viz.update(app);
        bool coverDrawn = m_viz.drawBack(app, cover, lay);
        g.rect(0, kAreaH, kScreenW, kScreenH - kAreaH, th.bg);

        if (!centred) g.text(m_showQueue ? T("player.up_next") : T("player.lyrics"), 48, 26, 20, th.text);
        g.icon(Gfx::Icon::Minimize, kScreenW - 64, 24, 26, th.text);
        app.hit(kScreenW - 76, 14, 48, 48, [&app] { app.pop(); });

        // Cover + title
        if (coverDrawn) {
        } else if (has) {
            g.rrect(artX, artY, artS, artS, 10, th.surface);
            g.image(cover, artX, artY, artS, artS, th.surface);
        } else {
            g.rrect(artX, artY, artS, artS, 10, th.surface);
            int lh = artS / 2, lw = 302 * lh / 329;
            g.asset("logo.png", artX + (artS - lw) / 2, artY + (artS - lh) / 2, lw, lh);
        }
        Align ta = centred ? Align::Center : Align::Left;
        int tx = centred ? artX + artS / 2 : artX, tw = centred ? 700 : artS + 40;
        g.text(has ? std::string(s.track.title) : T("player.nothing"), tx, artY + artS + 18, 24, th.text, tw, ta);
        g.text(has ? std::string(s.track.artist) : T("player.nothing_hint"), tx, artY + artS + 54, 17, th.textDim, tw, ta);
        std::string state;
        if (s.state == YtmState_Loading) state = T("player.loading");
        else if (s.state == YtmState_Error) state = T("status.error") + ": " + s.error;
        else if (s.state == YtmState_Playing && s.buffered_pct < 5 && s.track.source == YtmSource_Stream) state = T("player.buffering");
        if (!state.empty()) g.text(state, artX, artY - 34, 16, s.state == YtmState_Error ? rgb(0xFF6060) : th.accent, artS);

        if (m_showQueue) drawQueue(app);
        else if (!centred || m_artX > 160) { if (!centred) drawLyrics(app); }
    }

private:
    void drawLyrics(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        const Lyrics &ly = app.lyrics;
        int cx = kLyricX;
        if (app.status.queue_index < 0) return;
        if (app.lyricsLoading) { app.drawSpinner(cx + 30, 300, 16); return; }
        if (ly.instrumental) { g.text(T("player.instrumental"), cx, 280, kLyricSize, th.textDim, kLyricW); return; }
        if (ly.lines.empty()) {
            g.text(T("player.no_lyrics"), cx, 260, 26, th.textDim, kLyricW);
            g.text(T("player.no_lyrics_hint"), cx, 304, 17, th.textFaint, kLyricW);
            return;
        }
        // Lay out wrapped lines (cached per lyrics/key).
        if (m_layoutKey != ly.key + std::to_string(ly.lines.size())) {
            m_layoutKey = ly.key + std::to_string(ly.lines.size());
            m_wrapped.clear();
            m_manualScroll = 0;
            m_scroll = 0;
            for (int i = 0; i < (int)ly.lines.size(); i++) {
                for (auto &part : wrap(g, ly.lines[i].text.empty() ? "\xE2\x99\xAA" : ly.lines[i].text)) m_wrapped.push_back({i, part});
            }
        }
        int lineH = g.lineHeight(kLyricNowSize) + 4;
        int cur = lyricLineAt(ly, (uint32_t)std::max<int64_t>(0, (int64_t)app.status.position_ms - app.cfg.lyricOffsetMs));
        // Target: current line at ~1/3 of the area; plain lyrics follow playback proportionally.
        float target = 0;
        int viewH = kLyricBottom - kLyricTop;
        int totalH = 0;
        std::vector<int> ys;
        int prev = -1;
        for (auto &w : m_wrapped) {
            if (w.first != prev && prev >= 0) totalH += kLineGap;
            prev = w.first;
            ys.push_back(totalH);
            totalH += lineH;
        }
        if (ly.synced && cur >= 0) {
            for (size_t k = 0; k < m_wrapped.size(); k++)
                if (m_wrapped[k].first == cur) { target = (float)ys[k] - viewH / 3.0f; break; }
        } else if (!ly.synced && app.status.duration_ms) {
            target = (float)(totalH - viewH) * app.status.position_ms / app.status.duration_ms;
        }
        if (nowMs() < m_manualUntil) target = m_scroll + m_manualScroll, m_manualScroll = 0;
        target = std::clamp(target, 0.0f, (float)std::max(0, totalH - viewH / 2));
        m_scroll += (target - m_scroll) * 0.12f;

        SDL_Rect clip{cx - 10, kLyricTop, kLyricW + 40, viewH};
        g.clip(&clip);
        for (size_t k = 0; k < m_wrapped.size(); k++) {
            int y = kLyricTop + ys[k] - (int)m_scroll;
            if (y + lineH < kLyricTop || y > kLyricBottom) continue;
            int li = m_wrapped[k].first;
            Color c = !ly.synced ? th.text.withAlpha(220)
                    : li == cur ? th.text
                    : li < cur ? th.text.withAlpha(150) : th.text.withAlpha(90);
            bool now = ly.synced && li == cur;
            if (now && !th.light) {
                // White halo added behind the line being sung (no bold).
                std::string line = m_wrapped[k].second;
                Color gc{255, 255, 255, 255};   // white glow
                g.clip(nullptr);
                // A single wide blur is too faint to see and stacked tight
                // blurs wash the text out: two wide layers + one medium one.
                const int levels[] = {3, 3, 2};
                for (int lv : levels)
                    app.drawBlurred(lv, [&](int w, int) {
                        float k2 = w / (float)kScreenW;      // blur target is smaller than the screen
                        SDL_RenderSetScale(app.renderer(), k2, k2);
                        g.text(line, cx, y, kLyricNowSize, gc, kLyricW + 40);
                        return true;
                    }, nullptr, true);
                g.clip(&clip);
            }
            g.text(m_wrapped[k].second, cx, y + (now ? 0 : 3), now ? kLyricNowSize : kLyricSize, c, kLyricW + 40);
            if (ly.synced) {
                uint32_t ms = ly.lines[li].ms;
                app.hit(cx - 10, y, kLyricW, lineH, [ms] { ytmcSeek(ms); });
            }
        }
        g.clip(nullptr);
        if (!ly.source.empty()) g.text(ly.source, cx, kLyricBottom + 4, 13, th.textFaint, kLyricW);
    }

    void songMenu(App &app, int idx) {
        int cur = app.status.queue_index;
        std::vector<MenuOption> o;
        o.push_back({T("queue.play_now"), [idx] { ytmcJumpTo((u32)idx); }});
        if (cur >= 0 && idx != cur && idx != cur + 1)
            o.push_back({T("queue.play_next"), [this, idx, cur] {
                u32 to = (u32)(idx < cur ? cur : cur + 1);
                if (R_SUCCEEDED(ytmcMoveInQueue((u32)idx, to))) { m_queueSel = (int)to; m_queueRev = ~0u; }
            }});
        o.push_back({T("queue.move"), [this, idx] { m_moving = idx; m_queueSel = idx; }});
        if (m_queue[idx].id[0]) {
            ytm::Item it;
            it.videoId = m_queue[idx].id;
            it.title = m_queue[idx].title;
            it.artist = m_queue[idx].artist;
            it.thumb = m_queue[idx].thumb;
            o.push_back({T("share.title"), [&app, it] { app.shareItem(it); }});
        }
        if (idx != cur)
            o.push_back({T("queue.remove"), [this, &app, idx] {
                if (R_SUCCEEDED(ytmcRemoveFromQueue((u32)idx))) {
                    if (idx < (int)m_queue.size()) m_queue.erase(m_queue.begin() + idx);
                    m_queueSel = std::min(m_queueSel, std::max(0, (int)m_queue.size() - 1));
                    app.toast(T("queue.removed"));
                }
            }});
        app.menu(m_queue[idx].title, o);
    }

    std::vector<std::string> wrap(Gfx &g, const std::string &text) {
        std::vector<std::string> out;
        std::string line, word;
        auto flush = [&] {
            if (word.empty()) return;
            std::string cand = line.empty() ? word : line + " " + word;
            if (!line.empty() && g.measure(cand, kLyricNowSize) > kLyricW) { out.push_back(line); line = word; }
            else line = cand;
            word.clear();
        };
        for (char ch : text) {
            if (ch == ' ') flush();
            else word += ch;
        }
        flush();
        if (!line.empty()) out.push_back(line);
        if (out.empty()) out.push_back("");
        return out;
    }

    void drawQueue(App &app) {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        const YtmStatus &s = app.status;
        if (m_moving < 0) syncQueue(app);
        int qx = kLyricX - 16, qy = kLyricTop - 20, qw = kLyricW + 60, qh = kLyricBottom - qy;
        int rowH = 58, visible = qh / rowH;
        int first = std::clamp(m_queueSel - visible / 2, 0, std::max(0, (int)m_queue.size() - visible));
        // The clip leaves room around the rows so the focus ring (drawn
        // outside the row) is never cut off at the list edges.
        const int pad = 8;
        SDL_Rect clip{qx - pad, qy - pad, qw + pad * 2, qh + pad * 2};
        g.clip(&clip);
        visible = std::max(1, (qh - pad) / rowH);
        first = std::clamp(m_queueSel - visible / 2, 0, std::max(0, (int)m_queue.size() - visible));
        for (int i = first; i < (int)m_queue.size() && i < first + visible; i++) {
            const YtmTrack &t = m_queue[i];
            int y = qy + (i - first) * rowH;
            bool cur = i == s.queue_index, foc = i == m_queueSel;
            if (foc) g.rrect(qx, y, qw, rowH - 6, 8, i == m_moving ? th.accent.withAlpha(70) : th.text.withAlpha(30));
            g.image(t.thumb, qx + 8, y + 5, 42, 42, th.surface);
            g.text(t.title, qx + 62, y + 5, 18, cur ? th.accent : th.text, qw - 150);
            g.text(t.artist, qx + 62, y + 28, 14, th.textDim, qw - 150);
            if (t.duration_ms) g.text(ytm::formatDuration(t.duration_ms), qx + qw - 12, y + 16, 14, th.textDim, 0, Align::Right);
            if (foc) app.drawFocus(qx, y, qw, rowH - 6, 8);
            int idx = i;
            app.hit(qx, y, qw, rowH - 6, [this, &app, idx] {
                if (m_moving >= 0) return;
                if (m_queueSel == idx) songMenu(app, idx);   // second tap: options
                else m_queueSel = idx;
            });
        }
        g.clip(nullptr);
        if (m_queue.empty()) g.text(T("player.queue_empty"), kLyricX, 260, 22, th.textDim, kLyricW);
    }

    bool  m_hasLyrics = false;
    bool  m_showQueue = false;
    int   m_queueSel = 0;
    int   m_moving = -1;
    int   m_dragAcc = 0;      // queue index being moved, -1 = not moving
    u32   m_queueRev = ~0u;
    std::vector<YtmTrack> m_queue;
    viz::Visualizer m_viz;
    float m_artX = 150;
    std::string m_layoutKey;
    std::vector<std::pair<int, std::string>> m_wrapped;
    float m_scroll = 0, m_manualScroll = 0;
    u64   m_manualUntil = 0;
};

} // namespace

ViewPtr makeNowPlayingView() { return std::make_shared<NowPlayingView>(); }
