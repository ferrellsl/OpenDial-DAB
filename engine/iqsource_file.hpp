// iqsource_file.hpp - an IQ recording played back as an OpenDial sample source (iq::Source).
//
// The file is raw interleaved I/Q at 2.048 MS/s (DAB), in one of:
//   u8  - unsigned 8 bit, 127.5 = zero: what an RTL-SDR delivers (rtl_sdr, ODR-DabMod -F u8)
//   s8  - signed 8 bit (HackRF, ODR-DabMod -F s8)
// Both come out of stream() as cu8, the format every OpenDial source delivers.
// realtime = true paces the blocks at the sample rate, like a live dongle; false delivers them
// as fast as the reader takes them (use with IqSourceInput's lossless mode).
#pragma once

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <atomic>

#include "iqsource.hpp"

namespace iq {

class FileSource : public Source {
public:
    enum class Format { U8, S8 };

    FileSource(const std::string &path, Format fmt, bool realtime, bool loop)
        : path_(path), fmt_(fmt), realtime_(realtime), loop_(loop) {
        f_ = std::fopen(path.c_str(), "rb");
    }
    // An open file descriptor (Android: from the system's file picker). Takes it over.
    FileSource(int fd, const std::string &name, Format fmt, bool realtime, bool loop)
        : path_(name), fmt_(fmt), realtime_(realtime), loop_(loop) {
        f_ = fdopen(fd, "rb");
    }
    ~FileSource() override { if (f_) std::fclose(f_); }

    bool ok() const { return f_ != nullptr; }

    const char *kind() const override { return "file"; }
    std::string describe() const override {
        return path_ + (fmt_ == Format::U8 ? " (u8)" : " (s8)") + (f_ ? "" : " - could not open");
    }

    int setSampleRate(uint32_t sps) override { rate_ = sps; return 0; }
    uint32_t sampleRate() override { return rate_; }
    int setFrequency(uint32_t hz) override { freq_ = hz; return 0; }   // a recording has one frequency
    uint32_t frequency() override { return freq_; }
    void flush() override {}
    bool directSampling() override { return false; }

    std::vector<int> gainSteps() override { return {}; }
    int setGainMode(bool) override { return 0; }
    int setGain(int) override { return 0; }
    int gain() override { return 0; }

    bool readBurst(uint8_t *buf, int len, int *got) override {
        *got = f_ ? int(std::fread(buf, 1, len, f_)) : 0;
        convert(buf, *got);
        return *got > 0;
    }

    int stream(SampleFn fn, void *ctx) override {
        if (!f_) return -1;
        cancel_ = false;
        std::vector<uint8_t> buf(kBlock);
        auto start = std::chrono::steady_clock::now();
        uint64_t sent = 0;
        while (!cancel_) {
            size_t n = std::fread(buf.data(), 1, buf.size(), f_);
            if (n < 2) {
                if (loop_) { std::fseek(f_, 0, SEEK_SET); continue; }
                break;
            }
            convert(buf.data(), int(n));
            fn(buf.data(), uint32_t(n), ctx);
            sent += n / 2;
            if (realtime_) {
                auto due = start + std::chrono::microseconds(sent * 1000000ull / rate_);
                std::this_thread::sleep_until(due);
            }
        }
        return 0;
    }
    void cancel() override { cancel_ = true; }

private:
    static constexpr size_t kBlock = 131072;   // 64 k samples, ~32 ms at 2.048 MS/s

    void convert(uint8_t *b, int n) {
        if (fmt_ == Format::S8)
            for (int i = 0; i < n; i++) b[i] = uint8_t(b[i] ^ 0x80);   // two's complement -> offset
    }

    std::string path_;
    Format fmt_;
    bool realtime_, loop_;
    std::FILE *f_ = nullptr;
    uint32_t rate_ = 2048000, freq_ = 0;
    std::atomic<bool> cancel_{false};
};

}  // namespace iq
