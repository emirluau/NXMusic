// Tiny LAN web page for sending cookies.txt from a phone or PC to the
// console, so the SD card does not have to be removed. Runs only while the
// sign-in screen is open and only answers on a random one-time path.
#pragma once
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <utility>

class UploadServer {
public:
    ~UploadServer() { stop(); }
    bool start(int port = 8080);
    // Spotify mode: the page links to authUrl; the user pastes the address
    // they land on (http://127.0.0.1:8888/callback?code=...) back into it.
    bool startSpotify(const std::string &authUrl, int port = 8080);
    std::string spotifyReturnUrl() { std::lock_guard<std::mutex> lk(m_mtx); return m_spotifyUrl; }
    void stop();
    bool running() const { return m_run; }
    std::string url() const { return m_url; }
    // Set once a valid cookies.txt has been written to the SD card.
    bool received() const { return m_received; }
    std::string lastError() { std::lock_guard<std::mutex> lk(m_mtx); return m_error; }

private:
    void loop();
    void handle(int fd);
    int m_listen = -1;
    std::thread m_thread;
    std::atomic<bool> m_run{false}, m_received{false};
    std::string m_token, m_url, m_error, m_authUrl, m_spotifyUrl;
    bool m_spotify = false;
    std::mutex m_mtx;
};
