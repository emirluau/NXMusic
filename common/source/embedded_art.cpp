#include "ytm/embedded_art.hpp"
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <algorithm>

namespace ytm {

bool isAudioPath(const std::string &p) {
    size_t dot = p.rfind('.');
    if (dot == std::string::npos) return false;
    std::string e = p.substr(dot + 1);
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    return e == "mp3" || e == "flac" || e == "wav" || e == "ogg" || e == "opus" || e == "webm" || e == "weba" || e == "m4a";
}

namespace {
constexpr size_t kMaxTag = 16 * 1024 * 1024;

uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
uint32_t syncsafe(const uint8_t *b) { return (uint32_t)(b[0] & 0x7f) << 21 | (uint32_t)(b[1] & 0x7f) << 14 | (uint32_t)(b[2] & 0x7f) << 7 | (b[3] & 0x7f); }

// Removes ID3 "unsynchronisation" (0xFF 0x00 -> 0xFF).
void unsync(std::vector<uint8_t> &v) {
    size_t o = 0;
    for (size_t i = 0; i < v.size(); i++) {
        v[o++] = v[i];
        if (v[i] == 0xFF && i + 1 < v.size() && v[i + 1] == 0x00) i++;
    }
    v.resize(o);
}

// Skips a text-encoded, NUL-terminated string; returns the position after it.
size_t skipText(const std::vector<uint8_t> &d, size_t p, size_t end, uint8_t enc) {
    if (enc == 1 || enc == 2) {   // UTF-16: double NUL on an even offset
        while (p + 1 < end && !(d[p] == 0 && d[p + 1] == 0)) p += 2;
        return p + 2;
    }
    while (p < end && d[p] != 0) p++;
    return p + 1;
}

bool looksLikeImage(const uint8_t *p, size_t n) {
    return n > 8 && ((p[0] == 0xFF && p[1] == 0xD8) || (p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G'));
}

bool fromId3(FILE *f, std::string &out) {
    uint8_t h[10];
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) != 0) return false;
    int ver = h[3];
    uint8_t flags = h[5];
    uint32_t size = syncsafe(h + 6);
    if (size == 0 || size > kMaxTag) return false;
    std::vector<uint8_t> d(size);
    if (fread(d.data(), 1, size, f) != size) return false;
    if ((flags & 0x80) && ver < 4) unsync(d);
    size_t p = 0;
    if ((flags & 0x40) && ver >= 3 && d.size() >= 4) {   // extended header
        uint32_t ext = ver == 4 ? syncsafe(&d[0]) : be32(&d[0]) + 4;
        p = std::min<size_t>(ext, d.size());
    }
    bool best = false;
    while (p + (ver == 2 ? 6 : 10) <= d.size()) {
        std::string id;
        uint32_t fsize;
        size_t hdr;
        uint16_t fflags = 0;
        if (ver == 2) {
            id.assign((const char *)&d[p], 3);
            fsize = (uint32_t)d[p + 3] << 16 | (uint32_t)d[p + 4] << 8 | d[p + 5];
            hdr = 6;
        } else {
            id.assign((const char *)&d[p], 4);
            fsize = ver == 4 ? syncsafe(&d[p + 4]) : be32(&d[p + 4]);
            fflags = (uint16_t)(d[p + 8] << 8 | d[p + 9]);
            hdr = 10;
        }
        if (id[0] == 0 || fsize == 0 || p + hdr + fsize > d.size()) break;
        size_t s = p + hdr, end = s + fsize;
        p = end;
        bool pic = (ver == 2 && id == "PIC") || (ver != 2 && id == "APIC");
        if (!pic) continue;
        std::vector<uint8_t> fr(d.begin() + s, d.begin() + end);
        if (ver == 4) {
            size_t q = 0;
            if (fflags & 0x0001) q = 4;                 // data length indicator
            if (fflags & 0x0002) { std::vector<uint8_t> t(fr.begin() + q, fr.end()); unsync(t); fr = t; q = 0; }
            if (q) fr.erase(fr.begin(), fr.begin() + q);
        }
        if (fr.size() < 4) continue;
        uint8_t enc = fr[0];
        size_t q = 1;
        if (ver == 2) q += 3;                           // image format "JPG"
        else { while (q < fr.size() && fr[q]) q++; q++; }   // MIME type
        if (q >= fr.size()) continue;
        uint8_t type = fr[q++];
        q = skipText(fr, q, fr.size(), enc);           // description
        if (q >= fr.size() || !looksLikeImage(&fr[q], fr.size() - q)) continue;
        bool front = type == 3;
        if (out.empty() || (front && !best)) {
            out.assign((const char *)&fr[q], fr.size() - q);
            best = front;
            if (front) break;
        }
    }
    return !out.empty();
}

bool fromFlac(FILE *f, std::string &out) {
    uint8_t m[4];
    if (fread(m, 1, 4, f) != 4 || memcmp(m, "fLaC", 4) != 0) return false;
    for (int guard = 0; guard < 128; guard++) {
        uint8_t h[4];
        if (fread(h, 1, 4, f) != 4) break;
        bool last = h[0] & 0x80;
        int type = h[0] & 0x7f;
        uint32_t len = (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
        if (type == 6 && len > 32 && len < kMaxTag) {
            std::vector<uint8_t> b(len);
            if (fread(b.data(), 1, len, f) != len) break;
            size_t q = 4;
            uint32_t ml = be32(&b[q]); q += 4 + ml;
            if (q + 4 > len) break;
            uint32_t dl = be32(&b[q]); q += 4 + dl;
            q += 16;                                    // width, height, depth, colours
            if (q + 4 > len) break;
            uint32_t n = be32(&b[q]); q += 4;
            if (q + n > len || !looksLikeImage(&b[q], n)) break;
            out.assign((const char *)&b[q], n);
            return true;
        }
        if (fseek(f, len, SEEK_CUR) != 0) break;
        if (last) break;
    }
    return false;
}
} // namespace

bool readEmbeddedArt(const std::string &path, std::string &out) {
    out.clear();
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = fromId3(f, out);
    if (!ok) { fseek(f, 0, SEEK_SET); ok = fromFlac(f, out); }
    fclose(f);
    return ok;
}

} // namespace ytm
