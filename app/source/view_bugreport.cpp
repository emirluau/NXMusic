// "Report a bug": writes sdmc:/config/nxmusic/bugreport.txt (version, firmware,
// settings and the end of the log, with anything sign-in related left out)
// and shows a QR code that opens a new GitHub issue on a phone.
#include "app.hpp"
#include "views.hpp"
#include "i18n.hpp"
#include "ytm/config.hpp"
#include "crash.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <deque>
#include <ctime>
#include <sys/stat.h>

namespace {

constexpr const char *kReportFile = "sdmc:/config/nxmusic/bugreport.txt";

std::string lower(std::string s) { for (auto &c : s) c = (char)std::tolower((unsigned char)c); return s; }

bool sensitive(const std::string &line) {
    static const char *words[] = {"cookie", "token", "authorization", "sapisid", "secret", "password", "bearer", "code=", "@"};
    std::string l = lower(line);
    for (auto *w : words) if (l.find(w) != std::string::npos) return true;
    return false;
}

bool exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

std::string firmware() {
    u32 v = hosversionGet();
    char b[32];
    snprintf(b, sizeof(b), "%u.%u.%u", HOSVER_MAJOR(v), HOSVER_MINOR(v), HOSVER_MICRO(v));
    return b;
}

bool writeReport(const ytm::Config &cfg) {
    FILE *f = fopen(kReportFile, "w");
    if (!f) return false;
    time_t t = time(nullptr);
    char when[32];
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M", localtime(&t));
    fprintf(f, "NXMusic bug report (%s)\n\n", when);
    fprintf(f, "App version: %s\nFirmware: %s\n", APP_VERSION_STR, firmware().c_str());
    fprintf(f, "Language: %s  Theme: %s  UI scale: %d\n", cfg.language.c_str(), cfg.theme.c_str(), cfg.uiScale);
    fprintf(f, "Quality: %s  Download quality: %s  Speed: %.2f  Crossfade: %d s  Auto radio: %d\n",
            cfg.highQuality ? "high" : "low", cfg.downloadHighQuality ? "high" : "low", cfg.speed, cfg.crossfadeSec, cfg.autoRadio);
    fprintf(f, "Visualizer: %s  Update source: %s\n", cfg.vizMode.c_str(), cfg.updateRepo.c_str());
    fprintf(f, "YouTube Music signed in: %s  Spotify set up: %s\n\n",
            exists(ytm::kCookieFile) ? "yes" : "no", cfg.spotifyClientId.empty() ? "no" : "yes");
    for (const char *cf : {crash::kFile, crash::kLastFile}) {
        if (FILE *c = fopen(cf, "r")) {
            fprintf(f, "---- %s ----\n", cf);
            char cb[512];
            while (fgets(cb, sizeof(cb), c)) fputs(cb, f);
            fclose(c);
            fprintf(f, "\n");
            break;
        }
    }
    fprintf(f, "---- log (last lines, sign-in details removed) ----\n");
    if (FILE *lg = fopen(ytm::kLogFile, "r")) {
        std::deque<std::string> tail;
        char buf[1024];
        while (fgets(buf, sizeof(buf), lg)) {
            tail.emplace_back(buf);
            if (tail.size() > 300) tail.pop_front();
        }
        fclose(lg);
        for (auto &l : tail) fputs(sensitive(l) ? "[removed]\n" : l.c_str(), f);
    } else fprintf(f, "(no log)\n");
    fclose(f);
    return true;
}

std::string urlEncode(const std::string &s) {
    std::string o;
    char b[4];
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { snprintf(b, sizeof(b), "%%%02X", c); o += b; }
    }
    return o;
}

class BugReportView : public View {
public:
    explicit BugReportView(App &app) {
        m_ok = writeReport(app.cfg);
        std::string body = std::string("What happened:\n\nSteps:\n1. \n\nNXMusic v" APP_VERSION_STR ", firmware ") + firmware() +
                           "\nAttach config/nxmusic/bugreport.txt";
        m_url = "https://github.com/" + app.cfg.updateRepo + "/issues/new?title=" + urlEncode("[Bug] ") + "&body=" + urlEncode(body);
    }
    std::string title() override { return T("bug.title"); }
    bool handleInput(App &, const Input &) override { return false; }   // B pops

    void draw(App &app, int top) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int qs = 300, qx = kContentX + 24, qy = top + 20;
        g.qr(m_url, qx, qy, qs);
        int tx = qx + qs + 40, tw = kContentX + kContentW - tx - 16, y = qy;
        auto para = [&](const std::string &s, int size, Color c) {   // word-wrapped paragraph
            std::string line, word;
            auto out = [&] { g.text(line, tx, y, size, c, tw); y += g.lineHeight(size) + 2; line.clear(); };
            for (size_t i = 0; i <= s.size(); i++) {
                if (i < s.size() && s[i] != ' ') { word += s[i]; continue; }
                std::string cand = line.empty() ? word : line + " " + word;
                if (!line.empty() && g.measure(cand, size) > tw) { out(); line = word; } else line = cand;
                word.clear();
            }
            if (!line.empty()) out();
            y += 12;
        };
        para(T("bug.step1"), 20, th.text);
        para(T("bug.step2"), 18, th.textDim);
        para(m_ok ? T("bug.saved") : T("bug.save_failed"), 18, m_ok ? th.textDim : th.accent);
        para(kReportFile, 17, th.accent);
        para(T("bug.privacy"), 15, th.textFaint);
    }

private:
    bool m_ok = false;
    std::string m_url;
};

// "Share": a QR code with the song's YouTube Music link.
class ShareView : public View {
public:
    explicit ShareView(const ytm::Item &it) : m_item(it), m_url("https://music.youtube.com/watch?v=" + it.videoId) {}
    std::string title() override { return T("share.title"); }
    bool handleInput(App &, const Input &) override { return false; }
    void draw(App &app, int top) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int qs = 300, qx = kContentX + 24, qy = top + 20;
        g.qr(m_url, qx, qy, qs);
        int tx = qx + qs + 40, tw = kContentX + kContentW - tx - 16;
        g.image(m_item.thumb, tx, qy, 120, 120, th.surface);
        g.text(m_item.title, tx, qy + 140, 26, th.text, tw);
        g.text(m_item.artist.empty() ? m_item.subtitle : m_item.artist, tx, qy + 178, 19, th.textDim, tw);
        g.text(T("share.scan"), tx, qy + 222, 18, th.textDim, tw);
        g.text(m_url, tx, qy + 254, 15, th.accent, tw);
    }
private:
    ytm::Item m_item;
    std::string m_url;
};

} // namespace

ViewPtr makeShareView(const ytm::Item &item) { return std::make_shared<ShareView>(item); }

ViewPtr makeBugReportView(App &app) { return std::make_shared<BugReportView>(app); }
