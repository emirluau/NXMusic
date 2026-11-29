#include "local_tags.hpp"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>

namespace {

uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
uint32_t le32(const uint8_t *b) { return (uint32_t)b[3] << 24 | (uint32_t)b[2] << 16 | (uint32_t)b[1] << 8 | b[0]; }
uint32_t syncsafe(const uint8_t *b) { return (uint32_t)(b[0] & 0x7f) << 21 | (uint32_t)(b[1] & 0x7f) << 14 | (uint32_t)(b[2] & 0x7f) << 7 | (b[3] & 0x7f); }

void putUtf8(std::string &o, uint32_t c) {
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { o += (char)(0xE0 | c >> 12); o += (char)(0x80 | (c >> 6 & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
    else { o += (char)(0xF0 | c >> 18); o += (char)(0x80 | (c >> 12 & 0x3F)); o += (char)(0x80 | (c >> 6 & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == 0 || s.back() == ' ')) s.pop_back();
    size_t a = 0;
    while (a < s.size() && s[a] == ' ') a++;
    return s.substr(a);
}

// ID3 text frame payload -> UTF-8 (first string only).
std::string id3Text(const uint8_t *p, size_t n) {
    if (n < 1) return "";
    uint8_t enc = p[0];
    p++; n--;
    std::string o;
    if (enc == 0) { for (size_t i = 0; i < n && p[i]; i++) putUtf8(o, p[i]); }
    else if (enc == 3) { for (size_t i = 0; i < n && p[i]; i++) o += (char)p[i]; }
    else {
        bool bigEndian = enc == 2;
        size_t i = 0;
        if (enc == 1 && n >= 2) {
            if (p[0] == 0xFE && p[1] == 0xFF) { bigEndian = true; i = 2; }
            else if (p[0] == 0xFF && p[1] == 0xFE) { bigEndian = false; i = 2; }
        }
        for (; i + 1 < n; i += 2) {
            uint32_t c = bigEndian ? (p[i] << 8 | p[i + 1]) : (p[i + 1] << 8 | p[i]);
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
                uint32_t c2 = bigEndian ? (p[i + 2] << 8 | p[i + 3]) : (p[i + 3] << 8 | p[i + 2]);
                c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00);
                i += 2;
            }
            putUtf8(o, c);
        }
    }
    return trim(o);
}

bool fromId3v2(FILE *f, LocalTags &t) {
    uint8_t h[10];
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) != 0) return false;
    int ver = h[3];
    uint32_t size = syncsafe(h + 6);
    long end = 10 + (long)size, pos = 10;
    if ((h[5] & 0x40) && ver >= 3) {   // extended header
        uint8_t e[4];
        if (fread(e, 1, 4, f) != 4) return false;
        pos += ver == 4 ? syncsafe(e) : be32(e) + 4;
    }
    int found = 0;
    while (pos + (ver == 2 ? 6 : 10) <= end && found < 3) {
        fseek(f, pos, SEEK_SET);
        uint8_t fh[10];
        size_t hl = ver == 2 ? 6 : 10;
        if (fread(fh, 1, hl, f) != hl || fh[0] == 0) break;
        std::string id((const char *)fh, ver == 2 ? 3 : 4);
        uint32_t fs = ver == 2 ? (uint32_t)(fh[3] << 16 | fh[4] << 8 | fh[5]) : ver == 4 ? syncsafe(fh + 4) : be32(fh + 4);
        if (fs == 0 || pos + (long)hl + (long)fs > end) break;
        std::string *dst = nullptr;
        if (id == "TIT2" || id == "TT2") dst = &t.title;
        else if (id == "TPE1" || id == "TP1") dst = &t.artist;
        else if (id == "TALB" || id == "TAL") dst = &t.album;
        if (dst && fs < 4096) {
            std::vector<uint8_t> d(fs);
            if (fread(d.data(), 1, fs, f) == fs) { *dst = id3Text(d.data(), fs); found++; }
        }
        pos += (long)hl + (long)fs;
    }
    return found > 0;
}

bool fromId3v1(FILE *f, LocalTags &t) {
    uint8_t b[128];
    if (fseek(f, -128, SEEK_END) != 0 || fread(b, 1, 128, f) != 128 || memcmp(b, "TAG", 3) != 0) return false;
    auto field = [&](int off, int len) { std::string s; for (int i = 0; i < len && b[off + i]; i++) putUtf8(s, b[off + i]); return trim(s); };
    if (t.title.empty()) t.title = field(3, 30);
    if (t.artist.empty()) t.artist = field(33, 30);
    if (t.album.empty()) t.album = field(63, 30);
    return !t.title.empty();
}

// Vorbis comment block: vendor, then "KEY=value" entries.
void vorbisComments(const uint8_t *p, size_t n, LocalTags &t) {
    if (n < 8) return;
    uint32_t vl = le32(p);
    size_t q = 4 + (size_t)vl;
    if (q + 4 > n) return;
    uint32_t count = le32(p + q);
    q += 4;
    for (uint32_t i = 0; i < count && q + 4 <= n; i++) {
        uint32_t l = le32(p + q);
        q += 4;
        if (q + l > n) break;
        std::string kv((const char *)p + q, l);
        q += l;
        size_t eq = kv.find('=');
        if (eq == std::string::npos) continue;
        std::string k = kv.substr(0, eq), v = trim(kv.substr(eq + 1));
        for (auto &c : k) c = (char)toupper((unsigned char)c);
        if (k == "TITLE" && t.title.empty()) t.title = v;
        else if (k == "ARTIST" && t.artist.empty()) t.artist = v;
        else if (k == "ALBUM" && t.album.empty()) t.album = v;
    }
}

bool fromFlac(FILE *f, LocalTags &t) {
    uint8_t h[4];
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 4, f) != 4 || memcmp(h, "fLaC", 4) != 0) return false;
    for (int guard = 0; guard < 64; guard++) {
        uint8_t bh[4];
        if (fread(bh, 1, 4, f) != 4) return false;
        bool last = bh[0] & 0x80;
        int type = bh[0] & 0x7F;
        uint32_t len = (uint32_t)(bh[1] << 16 | bh[2] << 8 | bh[3]);
        if (type == 4 && len < 1024 * 1024) {
            std::vector<uint8_t> d(len);
            if (fread(d.data(), 1, len, f) != len) return false;
            vorbisComments(d.data(), len, t);
            return true;
        }
        if (last || fseek(f, len, SEEK_CUR) != 0) return false;
    }
    return false;
}

bool fromOgg(FILE *f, LocalTags &t) {
    std::vector<uint8_t> d(64 * 1024);
    fseek(f, 0, SEEK_SET);
    size_t n = fread(d.data(), 1, d.size(), f);
    if (n < 4 || memcmp(d.data(), "OggS", 4) != 0) return false;
    for (const char *magic : {"OpusTags", "\x03vorbis"}) {
        size_t ml = strlen(magic);
        auto it = std::search(d.begin(), d.begin() + n, magic, magic + ml);
        if (it == d.begin() + n) continue;
        size_t off = (size_t)(it - d.begin()) + ml;
        vorbisComments(d.data() + off, n - off, t);   // may run into a page header; fine for short tags
        return true;
    }
    return false;
}

} // namespace

bool readLocalTags(const std::string &path, LocalTags &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = fromFlac(f, out) || fromOgg(f, out) || fromId3v2(f, out);
    if (out.title.empty() || out.artist.empty()) ok = fromId3v1(f, out) || ok;
    fclose(f);
    return ok && !out.title.empty();
}
