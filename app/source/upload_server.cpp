#include "upload_server.hpp"
#include "ytm/config.hpp"
#include <switch.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <cstdio>

namespace {

const char *kPage = R"(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>NXMusic sign-in</title>
<style>body{font-family:system-ui,sans-serif;background:#141416;color:#eee;margin:0;padding:24px;max-width:640px}
h1{font-size:22px}ol{line-height:1.6;color:#bbb}textarea{width:100%;height:180px;background:#222;color:#eee;border:1px solid #444;border-radius:8px;padding:8px;font:12px monospace;box-sizing:border-box}
button,label.f{display:inline-block;margin-top:12px;padding:12px 22px;border-radius:24px;border:0;background:#e60012;color:#fff;font-size:16px;cursor:pointer}
label.f{background:#333}#s{margin-top:16px;font-size:16px}</style></head><body>
<h1>Send YouTube cookies to NXMusic</h1>
<ol><li>Sign in to <b>music.youtube.com</b> in a private/incognito window.</li>
<li>Export cookies in <b>Netscape format</b> (for example with the <i>Get cookies.txt LOCALLY</i> extension).</li>
<li>Choose the file or paste its text below, then press <b>Send</b>.</li></ol>
<label class="f">Choose cookies.txt<input id="f" type="file" accept=".txt,text/plain" hidden></label>
<textarea id="t" placeholder="# Netscape HTTP Cookie File ..."></textarea>
<button id="b">Send to Switch</button><div id="s"></div>
<script>
f.onchange=()=>{const r=new FileReader();r.onload=()=>t.value=r.result;r.readAsText(f.files[0])};
b.onclick=async()=>{s.textContent='Sending...';try{const r=await fetch(location.pathname.replace(/\/$/,'')+'/upload',{method:'POST',headers:{'Content-Type':'text/plain'},body:t.value});
s.textContent=await r.text()}catch(e){s.textContent='Error: '+e}};
</script></body></html>)";

const char *kSpotifyPage = R"(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>NXMusic - Spotify</title>
<style>body{font-family:system-ui,sans-serif;background:#141416;color:#eee;margin:0;padding:24px;max-width:640px}
h1{font-size:22px}ol{line-height:1.7;color:#bbb}a.b,button{display:inline-block;margin:10px 0;padding:12px 22px;border-radius:24px;border:0;background:#1ed760;color:#000;font-size:16px;font-weight:600;text-decoration:none;cursor:pointer}
input{width:100%;padding:12px;background:#222;color:#eee;border:1px solid #444;border-radius:8px;font:14px monospace;box-sizing:border-box}#s{margin-top:16px;font-size:16px}</style></head><body>
<h1>Connect Spotify to NXMusic</h1>
<ol><li>Tap the button below and sign in to Spotify, then press <b>Agree</b>.</li>
<li>You will land on a page that <b>does not load</b> (127.0.0.1). That is expected.</li>
<li>Copy the <b>whole address</b> from the address bar (it contains <code>code=</code>), come back to this tab and paste it below.</li></ol>
<a class="b" href="%AUTH%" target="_blank" rel="noopener">Open Spotify sign-in</a>
<input id="t" placeholder="http://127.0.0.1:8888/callback?code=...">
<button id="b">Send to Switch</button><div id="s"></div>
<script>
b.onclick=async()=>{s.textContent='Sending...';try{const r=await fetch(location.pathname.replace(/\/$/,'')+'/spotify',{method:'POST',headers:{'Content-Type':'text/plain'},body:t.value.trim()});
s.textContent=await r.text()}catch(e){s.textContent='Error: '+e}};
</script></body></html>)";

std::string htmlAttr(const std::string &s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;"; else if (c == '"') o += "&quot;"; else if (c == '<') o += "&lt;"; else o += c;
    }
    return o;
}

void sendAll(int fd, const std::string &s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t n = send(fd, s.data() + off, s.size() - off, 0);
        if (n <= 0) return;
        off += (size_t)n;
    }
}

void reply(int fd, int code, const char *status, const std::string &type, const std::string &body) {
    char head[256];
    snprintf(head, sizeof(head), "HTTP/1.0 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
             code, status, type.c_str(), body.size());
    sendAll(fd, head);
    sendAll(fd, body);
}

} // namespace

bool UploadServer::startSpotify(const std::string &authUrl, int port) {
    stop();
    m_spotify = true;
    m_authUrl = authUrl;
    { std::lock_guard<std::mutex> lk(m_mtx); m_spotifyUrl.clear(); }
    return start(port);
}

bool UploadServer::start(int port) {
    if (m_run) return true;
    u64 r[2];
    randomGet(r, sizeof(r));
    char tok[24];
    snprintf(tok, sizeof(tok), "%08llx", (unsigned long long)(r[0] & 0xffffffffULL));
    m_token = tok;
    m_received = false;

    m_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (m_listen < 0) { m_error = "socket failed"; return false; }
    int yes = 1;
    setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(m_listen, (sockaddr *)&addr, sizeof(addr)) < 0 || listen(m_listen, 4) < 0) {
        close(m_listen);
        m_listen = -1;
        m_error = "port " + std::to_string(port) + " busy";
        return false;
    }
    in_addr ip{};
    ip.s_addr = (in_addr_t)gethostid();
    m_url = std::string("http://") + inet_ntoa(ip) + ":" + std::to_string(port) + "/" + m_token;
    m_run = true;
    m_thread = std::thread([this] { loop(); });
    return true;
}

void UploadServer::stop() {
    if (!m_run) return;
    m_run = false;
    if (m_thread.joinable()) m_thread.join();
    m_spotify = false;
    if (m_listen >= 0) close(m_listen);
    m_listen = -1;
}

void UploadServer::loop() {
    while (m_run) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(m_listen, &set);
        timeval tv{0, 200000};
        if (select(m_listen + 1, &set, nullptr, nullptr, &tv) <= 0) continue;
        int fd = accept(m_listen, nullptr, nullptr);
        if (fd < 0) continue;
        timeval to{5, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof(to));
        handle(fd);
        close(fd);
    }
}

void UploadServer::handle(int fd) {
    std::string req;
    char buf[4096];
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos && req.size() < 16384) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) return;
        req.append(buf, n);
        headerEnd = req.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) return;
    std::string head = req.substr(0, headerEnd);
    std::string method = head.substr(0, head.find(' '));
    size_t p1 = head.find(' ') + 1;
    std::string path = head.substr(p1, head.find(' ', p1) - p1);
    std::string base = "/" + m_token;

    if (method == "GET" && (path == base || path == base + "/")) {
        if (m_spotify) {
            std::string page = kSpotifyPage;
            page.replace(page.find("%AUTH%"), 6, htmlAttr(m_authUrl));
            reply(fd, 200, "OK", "text/html; charset=utf-8", page);
        } else reply(fd, 200, "OK", "text/html; charset=utf-8", kPage);
        return;
    }
    std::string want = base + (m_spotify ? "/spotify" : "/upload");
    if (method != "POST" || path != want) {
        reply(fd, 404, "Not Found", "text/plain", "Not found");
        return;
    }
    size_t len = 0;
    std::string lower;
    for (char c : head) lower += (char)tolower((unsigned char)c);
    size_t cl = lower.find("content-length:");
    if (cl != std::string::npos) len = strtoul(lower.c_str() + cl + 15, nullptr, 10);
    if (len == 0 || len > 512 * 1024) { reply(fd, 413, "Too Large", "text/plain", "File missing or too large."); return; }
    std::string body = req.substr(headerEnd + 4);
    while (body.size() < len) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        body.append(buf, n);
    }
    if (body.size() < len) { reply(fd, 400, "Bad Request", "text/plain", "Upload interrupted."); return; }
    if (m_spotify) {
        if (body.find("code=") == std::string::npos || body.find("state=") == std::string::npos) {
            reply(fd, 400, "Bad Request", "text/plain; charset=utf-8",
                  "That address has no code= in it. Copy the full address of the page you landed on after pressing Agree.");
            return;
        }
        { std::lock_guard<std::mutex> lk(m_mtx); m_spotifyUrl = body; }
        m_received = true;
        reply(fd, 200, "OK", "text/plain; charset=utf-8", "Done! Look at your Switch - NXMusic is finishing the sign-in.");
        return;
    }
    if (body.find("youtube.com") == std::string::npos ||
        (body.find("SAPISID") == std::string::npos && body.find("__Secure-3PAPISID") == std::string::npos)) {
        reply(fd, 400, "Bad Request", "text/plain; charset=utf-8",
              "These cookies have no YouTube sign-in (SAPISID). Sign in to music.youtube.com first, then export again.");
        return;
    }
    ytm::ensureDirs();
    FILE *f = fopen(ytm::kCookieFile, "wb");
    if (!f) { reply(fd, 500, "Error", "text/plain", "Could not write to the SD card."); return; }
    fwrite(body.data(), 1, body.size(), f);
    fclose(f);
    m_received = true;
    reply(fd, 200, "OK", "text/plain; charset=utf-8", "Done! NXMusic received your cookies. You can close this page.");
}
