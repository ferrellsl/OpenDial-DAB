#include "audio.hpp"
#include <pulse/error.h>
#include <pulse/simple.h>
#include <algorithm>
#include <chrono>
#include <cstring>

extern "C" int __android_log_print(int, const char *, const char *, ...);
#define ALOG(...) __android_log_print(4, "Audio", __VA_ARGS__)

static const size_t RING_VALUES = 48000 * 2 * 2;   // 2 s of 48 kHz stereo

static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void AudioPlayer::start() {
    if (running_) return;
    {
        std::lock_guard<std::mutex> l(m_);
        ring_.assign(RING_VALUES, 0);
        head_ = count_ = 0;
    }
    running_ = true;
    underruns = 0;
    thread_ = std::thread([this] { loop(); });
}

void AudioPlayer::stop() {
    running_ = false;
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    playing = false;
}

void AudioPlayer::clear() {
    std::lock_guard<std::mutex> l(m_);
    head_ = count_ = 0;
    cv_.notify_all();
}

void AudioPlayer::push(const int16_t *pcm, size_t values, int r) {
    if (!running_ || values == 0) return;
    std::unique_lock<std::mutex> l(m_);
    if (r != ringRate_) {                  // another rate: the old samples can't be played at it
        head_ = count_ = 0;
        ringRate_ = r;
        rate = r;
    }
    // ~1 s queued at most: wait (a decoder that got ahead) up to 2 s, then make room
    size_t limit = std::min(ring_.size(), (size_t)r * 2);
    cv_.wait_for(l, std::chrono::seconds(2), [&] { return !running_ || count_ + values <= limit; });
    if (!running_) return;
    if (count_ + values > ring_.size()) {  // still full: drop the oldest
        size_t drop = count_ + values - ring_.size();
        head_ = (head_ + drop) % ring_.size();
        count_ -= std::min(drop, count_);
    }
    size_t n = std::min(values, ring_.size());
    size_t tail = (head_ + count_) % ring_.size();
    for (size_t i = 0; i < n; i++) ring_[(tail + i) % ring_.size()] = pcm[i];
    count_ += n;
    cv_.notify_all();
}

int AudioPlayer::read(int16_t *out, int values, int waitMs) {
    std::unique_lock<std::mutex> l(m_);
    cv_.wait_for(l, std::chrono::milliseconds(waitMs), [&] { return !running_ || count_ > 0; });
    int n = (int)std::min((size_t)values, count_);
    n &= ~1;                               // whole stereo frames
    for (int i = 0; i < n; i++) out[i] = ring_[(head_ + i) % ring_.size()];
    head_ = (head_ + n) % ring_.size();
    count_ -= n;
    cv_.notify_all();
    return n;
}

void AudioPlayer::loop() {
    pa_simple *pa = nullptr;
    int openRate = 0;
    bool started = false;
    std::vector<int16_t> chunk;

    auto close = [&]() {
        if (pa) pa_simple_free(pa);
        pa = nullptr;
        openRate = 0;
        started = false;
        playing = false;
    };
    // (Re)opens the default output at sample rate r; false = no server now (try again later).
    auto open = [&](int r) -> bool {
        close();
        pa_sample_spec ss{};
        ss.format = PA_SAMPLE_S16LE;
        ss.channels = 2;
        ss.rate = (uint32_t)r;
        pa_buffer_attr ba;
        ba.maxlength = (uint32_t)-1;
        ba.tlength = (uint32_t)(r * 4 / 10);        // ~100 ms in the server, like the WASAPI side
        ba.prebuf = (uint32_t)-1;
        ba.minreq = (uint32_t)-1;
        ba.fragsize = (uint32_t)-1;
        int err = 0;
        pa = pa_simple_new(nullptr, "OpenDial-DAB", PA_STREAM_PLAYBACK, nullptr, "DAB radio", &ss, nullptr, &ba, &err);
        if (!pa) { ALOG("pa_simple_new failed: %s", pa_strerror(err)); return false; }
        openRate = r;
        ALOG("PulseAudio open: %d Hz", r);
        return true;
    };

    bool ok = false;
    while (running_) {
        int r = rate.load();
        if (r <= 0) { sleepMs(20); continue; }                // nothing played yet
        if (!ok || r != openRate) {
            ok = open(r);
            if (!ok) { sleepMs(500); continue; }
            // pre-buffer 0.25 s, like OpenDial
            for (int i = 0; i < 50 && running_; i++) {
                { std::lock_guard<std::mutex> l(m_); if (count_ >= (size_t)r / 2) break; }
                sleepMs(20);
            }
        }
        int want = r / 50;                                     // 20 ms per write
        chunk.resize(want * 2);
        int n = read(chunk.data(), want * 2, started ? 30 : 200);
        if (n <= 0) { if (started) underruns++; continue; }
        float v = paused ? 0.0f : volume.load();
        if (v < 0.999f) for (int i = 0; i < n; i++) chunk[i] = (int16_t)(chunk[i] * v);
        int err = 0;
        if (pa_simple_write(pa, chunk.data(), (size_t)n * 2, &err) < 0) {   // blocks while the server is full
            ALOG("pa_simple_write failed: %s", pa_strerror(err));
            ok = false;
            continue;
        }
        if (!started) {
            started = true;
            playing = true;
            ALOG("Audio playback started");
        }
    }
    close();
}
