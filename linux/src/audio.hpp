// Plays the decoder's audio through PulseAudio (also PipeWire's pulse server), the Linux side of
// windows/src/audio.*. The decoder pushes 16-bit stereo at the service's rate (48, 32, 24 or
// 16 kHz); a thread hands it to the default output, which converts to its own rate. A new rate
// (another service) reopens the stream.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

class AudioPlayer {
public:
    void start();
    void stop();
    // From the decoder thread. Keeps at most ~1 s queued: a live signal comes at the real speed,
    // so more only means the decoder got ahead (a recording read too fast) - then it waits.
    void push(const int16_t *pcm, size_t values, int rate);
    void clear();                         // another service: drop what is queued
    std::atomic<float> volume{1.0f};
    std::atomic<bool> paused{false};      // keeps decoding, plays silence
    std::atomic<bool> playing{false};
    std::atomic<int> underruns{0};
    std::atomic<int> rate{0};
    ~AudioPlayer() { stop(); }

private:
    void loop();
    int read(int16_t *out, int values, int waitMs);
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<int16_t> ring_;
    size_t head_ = 0, count_ = 0;          // ring_ holds count_ values from head_
    int ringRate_ = 0;
};
