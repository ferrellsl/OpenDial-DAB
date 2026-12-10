#include "audio.hpp"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <algorithm>
#include <cstring>

extern "C" int __android_log_print(int, const char *, const char *, ...);
#define ALOG(...) __android_log_print(4, "Audio", __VA_ARGS__)

static const size_t RING_VALUES = 48000 * 2 * 2;   // 2 s of 48 kHz stereo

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
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD taskIndex = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Audio", &taskIndex);

    IMMDeviceEnumerator *en = nullptr;
    IMMDevice *dev = nullptr;
    IAudioClient *client = nullptr;
    IAudioRenderClient *render = nullptr;
    UINT32 bufferFrames = 0;
    bool started = false;
    int openRate = 0;
    std::vector<int16_t> chunk;

    auto close = [&]() {
        if (render) { render->Release(); render = nullptr; }
        if (client) { client->Stop(); client->Release(); client = nullptr; }
        if (dev) { dev->Release(); dev = nullptr; }
        started = false;
        playing = false;
        openRate = 0;
    };
    // (Re)opens the default device at sample rate r; false = no device now (try again later).
    auto open = [&](int r) -> bool {
        close();
        if (!en && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           __uuidof(IMMDeviceEnumerator), (void **)&en))) return false;
        if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) return false;
        if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&client))) return false;
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = 2;
        wf.nSamplesPerSec = r;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = 4;
        wf.nAvgBytesPerSec = r * 4;
        const REFERENCE_TIME quarterSecond = 2500000;   // 100 ns units
        HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                        quarterSecond, 0, &wf, nullptr);
        if (FAILED(hr)) { ALOG("IAudioClient::Initialize failed 0x%08lx", (unsigned long)hr); return false; }
        client->GetBufferSize(&bufferFrames);
        if (FAILED(client->GetService(__uuidof(IAudioRenderClient), (void **)&render))) return false;
        openRate = r;
        ALOG("WASAPI open: %d Hz, buffer %u frames", r, bufferFrames);
        return true;
    };

    bool ok = false;
    while (running_) {
        int r = rate.load();
        if (r <= 0) { Sleep(20); continue; }                 // nothing played yet
        if (!ok || r != openRate) {
            ok = open(r);
            if (!ok) { Sleep(500); continue; }
            // pre-buffer 0.25 s, like OpenDial
            for (int i = 0; i < 50 && running_; i++) {
                { std::lock_guard<std::mutex> l(m_); if (count_ >= (size_t)r / 2) break; }
                Sleep(20);
            }
        }
        UINT32 padding = 0;
        HRESULT hr = client->GetCurrentPadding(&padding);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) { ok = false; continue; }   // headphones unplugged etc.
        UINT32 room = bufferFrames - padding;
        const UINT32 target = (UINT32)r / 10;                // ~100 ms queued in the device
        if (padding >= target || room == 0) { Sleep(10); continue; }
        UINT32 want = std::min(room, target - padding);
        chunk.resize(want * 2);
        int n = read(chunk.data(), (int)want * 2, started ? 30 : 200);
        if (n <= 0) { if (started) underruns++; continue; }
        UINT32 frames = (UINT32)n / 2;
        BYTE *out = nullptr;
        if (FAILED(render->GetBuffer(frames, &out))) { ok = false; continue; }
        float v = paused ? 0.0f : volume.load();
        int16_t *dst = reinterpret_cast<int16_t *>(out);
        if (v >= 0.999f) memcpy(dst, chunk.data(), frames * 4);
        else for (UINT32 i = 0; i < frames * 2; i++) dst[i] = (int16_t)(chunk[i] * v);
        render->ReleaseBuffer(frames, 0);
        if (!started) {
            client->Start();
            started = true;
            playing = true;
            ALOG("Audio playback started");
        }
    }
    close();
    if (en) en->Release();
    if (task) AvRevertMmThreadCharacteristics(task);
    CoUninitialize();
}
