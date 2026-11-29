// Random-access byte sources used by the decoders.
#pragma once
#include <switch.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include "ytm/resolver.hpp"

class ByteSource {
public:
    virtual ~ByteSource() = default;
    // Returns bytes read, 0 on EOF, <0 on error/abort.
    virtual int64_t read(void *buf, size_t n) = 0;
    virtual bool    seek(int64_t pos) = 0;
    virtual int64_t tell() const = 0;
    virtual int64_t size() const = 0;          // -1 if unknown
    virtual int     bufferedPct() const { return 100; }
    virtual void    abort() {}
    bool skip(int64_t n) { return seek(tell() + n); }
};

class FileSource : public ByteSource {
public:
    bool open(const char *path);
    ~FileSource() override;
    int64_t read(void *buf, size_t n) override;
    bool    seek(int64_t pos) override;
    int64_t tell() const override { return m_pos; }
    int64_t size() const override { return m_size; }
private:
    FILE   *m_f = nullptr;
    int64_t m_pos = 0, m_size = -1;
};

// HTTP source with a background prefetch thread and a ring buffer.
// Uses ranged requests so YouTube doesn't throttle and seeks are cheap.
class HttpSource : public ByteSource {
public:
    explicit HttpSource(const ytm::StreamInfo &info, size_t capacity = 1024 * 1024);
    ~HttpSource() override;
    bool    start();
    int64_t read(void *buf, size_t n) override;
    bool    seek(int64_t pos) override;
    int64_t tell() const override { return m_readPos; }
    int64_t size() const override { return m_size; }
    int     bufferedPct() const override;
    void    abort() override;

private:
    static void threadEntry(void *arg);
    void fetchLoop();

    ytm::StreamInfo m_info;
    std::vector<uint8_t> m_buf;
    size_t  m_cap;
    int64_t m_bufStart = 0;   // file offset of oldest byte in ring
    int64_t m_bufEnd = 0;     // file offset after newest byte in ring
    int64_t m_readPos = 0;
    int64_t m_size = -1;
    uint32_t m_gen = 0;       // bumps on out-of-window seeks
    bool    m_eof = false;
    bool    m_failed = false;
    std::atomic<bool> m_abort{false};
    mutable std::mutex m_mtx;
    std::condition_variable m_cv;
    Thread  m_thread{};
    bool    m_threadStarted = false;
};
