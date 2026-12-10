// iq_input.hpp - the bridge between OpenDial's sample sources and welle.io's DAB receiver.
//
//     iq::Source (USB / rtl_tcp / SpyServer / file)  --cu8 blocks-->  ring  --complex float-->  welle.io
//        pushes: stream() calls a function per block                    pulls: getSamples()
//
// OpenDial's sources PUSH samples (the source's stream() calls the radio once per block, on the
// source's own thread). welle.io's OFDM processor PULLS them (InputInterface::getSamples, from
// its own thread). IqSourceInput is welle.io's InputInterface on the outside and the receiver of
// an iq::Source stream on the inside; a ring buffer of cu8 bytes sits between the two threads,
// exactly like welle.io's own rtl_sdr / rtl_tcp inputs.
//
// DAB runs the source at 2,048,000 samples a second (welle.io's INPUT_RATE), not OpenDial's HD
// rate of 1,488,375. Every OpenDial source takes the rate from setSampleRate(), so nothing in
// them changes.
//
// "lossless": a live source cannot wait, so a full ring drops the block (the OFDM sync recovers).
// A file can wait, so with lossless = true the push blocks until the decoder has made room: a
// recording then decodes as fast as the CPU allows, with no gaps.
#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "iqsource.hpp"          // OpenDial (app/src/main/cpp)
#include "radio-controller.h"    // welle.io (InputInterface)
#include "ringbuffer.h"          // welle.io

namespace dab {

class IqSourceInput : public InputInterface {
public:
    IqSourceInput(std::unique_ptr<iq::Source> src, bool lossless)
        : src_(std::move(src)), lossless_(lossless), ring_(16 * 1024 * 1024) {}   // 16 MB = ~4 s of cu8

    ~IqSourceInput() override { stop(); }

    iq::Source &source() { return *src_; }

    // True once the source's stream() has returned on its own (end of file, network gone).
    bool ended() const { return ended_; }

    // ---- welle.io's InputInterface ----
    void setFrequency(int hz) override {
        frequency_ = hz;
        src_->setFrequency(uint32_t(hz));
        src_->flush();
        ring_.FlushRingBuffer();
    }
    int getFrequency() const override { return frequency_; }

    // welle.io asks this only while it waits for more samples than the ring holds, so a source
    // whose stream has ended (end of file, network gone) ends the receiver (InputFailure).
    bool is_ok() override { return !ended_ && !src_->lost(); }

    bool restart() override {
        if (running_) return true;
        if (src_->setSampleRate(INPUT_RATE) < 0) return false;
        if (frequency_ > 0) src_->setFrequency(uint32_t(frequency_));
        ring_.FlushRingBuffer();
        running_ = true;
        ended_ = false;
        thread_ = std::thread([this] {
            src_->stream(&IqSourceInput::onBlock, this);
            ended_ = true;
        });
        return true;
    }

    void stop() override {
        if (!running_) return;
        running_ = false;
        src_->cancel();
        if (thread_.joinable()) thread_.join();
    }

    void reset() override { ring_.FlushRingBuffer(); }

    int32_t getSamples(DSPCOMPLEX *out, int32_t n) override {
        if (int32_t(tmp_.size()) < 2 * n) tmp_.resize(2 * n);
        int32_t got = ring_.getDataFromBuffer(tmp_.data(), 2 * n) / 2;
        for (int32_t i = 0; i < got; i++)
            out[i] = DSPCOMPLEX((float(tmp_[2 * i]) - 127.5f) / 128.0f,
                                (float(tmp_[2 * i + 1]) - 127.5f) / 128.0f);
        return got;
    }

    // The spectrum view is not part of the first milestone.
    std::vector<DSPCOMPLEX> getSpectrumSamples(int size) override { return std::vector<DSPCOMPLEX>(size); }

    int32_t getSamplesToRead() override { return ring_.GetRingBufferReadAvailable() / 2; }

    // welle.io counts gain in steps (index); OpenDial's sources in tenths of a dB.
    float setGain(int index) override {
        auto steps = src_->gainSteps();
        if (steps.empty()) return 0;
        index = std::max(0, std::min(index, int(steps.size()) - 1));
        src_->setGainMode(true);
        src_->setGain(steps[index]);
        gainIndex_ = index;
        gainTenths_ = steps[index];
        return steps[index] / 10.0f;
    }
    float getGain() const override { return gainTenths_ / 10.0f; }
    int getGainIndex() const override { return gainIndex_; }
    int getGainCount() override { return int(src_->gainSteps().size()); }
    void setAgc(bool agc) override { src_->setGainMode(!agc); }
    std::string getDescription() override { return std::string(src_->kind()) + "\n" + src_->describe(); }

    uint64_t droppedBytes() const { return dropped_; }

private:
    static void onBlock(unsigned char *buf, uint32_t len, void *ctx) {
        auto *self = static_cast<IqSourceInput *>(ctx);
        len &= ~1u;   // whole I/Q pairs only
        if (self->lossless_) {
            while (self->running_ && self->ring_.WriteSpace() < int32_t(len))
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        } else if (self->ring_.WriteSpace() < int32_t(len)) {
            self->dropped_ += len;
            return;
        }
        self->ring_.putDataIntoBuffer(buf, int32_t(len));
    }

    std::unique_ptr<iq::Source> src_;
    bool lossless_;
    RingBuffer<uint8_t> ring_;
    std::vector<uint8_t> tmp_;
    std::thread thread_;
    std::atomic<bool> running_{false}, ended_{false};
    std::atomic<uint64_t> dropped_{0};
    int frequency_ = 0;
    int gainIndex_ = -1;
    int gainTenths_ = 0;
};

}  // namespace dab
