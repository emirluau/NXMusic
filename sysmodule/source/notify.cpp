// "Now playing" toast through the Ultrahand overlay menu: it shows JSON files
// dropped into /config/ultrahand/notifications/ (icon: a 50x50 RGBA file
// named after the notification's prefix in assets/notifications/).
#include "notify.hpp"
#include "ytm/config.hpp"
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb/stb_image.h"
#pragma GCC diagnostic pop

namespace {
const char *kDir = "sdmc:/config/ultrahand/notifications";
const char *kIconDir = "sdmc:/config/ultrahand/assets/notifications";
const char *kPrefix = "NXMusic";

std::string jsonEscape(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) o += ' ';
        else o += (char)c;
    }
    return o;
}

bool dirExists(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
} // namespace

bool ultrahandInstalled() { return dirExists("sdmc:/config/ultrahand"); }

void notifyNowPlaying(const std::string &title, const std::string &artist, const std::string &coverJpg) {
    if (!ultrahandInstalled()) return;
    mkdir(kDir, 0777);
    // Only one of ours at a time: drop the previous toast if it is still queued.
    if (DIR *d = opendir(kDir)) {
        while (dirent *e = readdir(d)) {
            if (strncmp(e->d_name, kPrefix, strlen(kPrefix)) == 0)
                remove((std::string(kDir) + "/" + e->d_name).c_str());
        }
        closedir(d);
    }
    // Icon from the cover (50x50 RGBA).
    if (!coverJpg.empty()) {
        int w = 0, h = 0, n = 0;
        unsigned char *px = stbi_load_from_memory((const unsigned char *)coverJpg.data(), (int)coverJpg.size(), &w, &h, &n, 4);
        if (px && w > 0 && h > 0) {
            std::vector<unsigned char> out(50 * 50 * 4);
            int side = w < h ? w : h, ox = (w - side) / 2, oy = (h - side) / 2;
            for (int y = 0; y < 50; y++)
                for (int x = 0; x < 50; x++) {
                    int sx = ox + x * side / 50, sy = oy + y * side / 50;
                    memcpy(&out[(y * 50 + x) * 4], px + ((size_t)sy * w + sx) * 4, 4);
                }
            mkdir("sdmc:/config/ultrahand/assets", 0777);
            mkdir(kIconDir, 0777);
            if (FILE *f = fopen((std::string(kIconDir) + "/" + kPrefix + ".rgba").c_str(), "wb")) {
                fwrite(out.data(), 1, out.size(), f);
                fclose(f);
            }
        }
        if (px) stbi_image_free(px);
    }
    static unsigned counter = 0;
    std::string text = "Now Playing: " + title + (artist.empty() ? "" : " - " + artist);
    std::string json = "{\n  \"title\": \"NXMusic\",\n  \"text\": \"" + jsonEscape(text) +
                       "\",\n  \"font_size\": 26,\n  \"duration\": 4000,\n  \"priority\": 10\n}\n";
    std::string path = std::string(kDir) + "/" + kPrefix + "-" + std::to_string(++counter) + ".notify";
    std::string tmp = path + ".tmp";
    if (FILE *f = fopen(tmp.c_str(), "wb")) {
        fwrite(json.data(), 1, json.size(), f);
        fclose(f);
        rename(tmp.c_str(), path.c_str());
    }
}
