// dab_engine.hpp - OpenDial-DAB's radio engine: welle.io's DAB receiver behind a small API that
// the UIs (Windows Win32, Android via JNI, the test CLI) call, in the shape of OpenDial's engine:
//
//     open(source) -> tune(channel) / scan() -> services() -> play(SId) -> Listener callbacks
//
// Threads: welle.io runs its own OFDM thread and one decoder thread per played service; the
// Listener's functions are called from those threads. Control calls (open, tune, play, stop)
// come from one thread at a time, as in OpenDial.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "iqsource.hpp"
#include "radio-controller.h"

class RadioReceiver;

namespace dab {

class IqSourceInput;

struct ServiceInfo {
    uint32_t sid = 0;
    std::string label, shortLabel;
    int pty = 0;
    bool audio = false;
    bool dabPlus = false;   // AAC (DAB+) rather than MP2 (DAB)
    int subchId = -1;
    int bitrate = 0;        // kbps
    std::string protection;
};

struct Slide {               // a MOT slideshow image: the station's "art"
    std::string name, mime;  // mime: image/jpeg or image/png
    std::vector<uint8_t> data;
};

class Listener {
public:
    virtual ~Listener() = default;
    virtual void onSync(bool) {}
    virtual void onSnr(float) {}
    virtual void onEnsemble(uint16_t /*eid*/, const std::string & /*label*/) {}
    virtual void onServiceFound(uint32_t /*sid*/) {}
    // Interleaved stereo 16-bit PCM; rate 48000 / 32000 / 24000 / 16000 depending on the service.
    virtual void onAudio(const int16_t * /*pcm*/, size_t /*samples*/, int /*rate*/, const std::string & /*mode*/) {}
    virtual void onDls(const std::string & /*text*/) {}
    // DL Plus (when the station sends it): which part of the DLS is the song's artist and title.
    // Both empty, or running false: no song item now (talk, news...).
    virtual void onDlPlus(const std::string & /*artist*/, const std::string & /*title*/, bool /*running*/) {}
    virtual void onSlide(const Slide &) {}
    virtual void onErrors(int /*frameErrors*/, int /*aacErrors*/, bool /*rsUncorrected*/, int /*rsCorrected*/) {}
    virtual void onMessage(bool /*error*/, const std::string &) {}
    virtual void onInputEnded() {}
};

// Band III, channels 5A (174.928 MHz) .. 13F (239.200 MHz).
struct Channel { std::string name; int hz; };
std::vector<Channel> bandIII();

class Engine : public RadioControllerInterface, public ProgrammeHandlerInterface {
public:
    explicit Engine(Listener &listener);
    ~Engine() override;
    void forwardDlPlus(const std::string &artist, const std::string &title, bool running);   // internal

    // Takes the source. lossless: a recording (wait for the decoder rather than drop samples).
    bool open(std::unique_ptr<iq::Source> src, bool lossless);
    void close();

    // Tunes to a Band III channel ("5A".."13F") and starts receiving. False: unknown channel.
    bool tune(const std::string &channel);
    // Starts receiving on whatever the source delivers (a recording).
    void start();

    bool synced() const { return synced_; }
    bool inputEnded() const;
    std::string ensembleLabel() const;
    uint16_t ensembleId() const;
    std::vector<ServiceInfo> services() const;
    // Waits until the ensemble's service list is complete (labels in), or stop() returns true.
    void waitForEnsemble(const std::function<bool()> &stop);

    // Waits until the FIC has told where service sid's audio is (on a live signal: a few frames
    // after sync). False if stop() returned true first.
    bool waitForService(uint32_t sid, const std::function<bool()> &stop);
    bool play(uint32_t sid);

    // Scan: tunes each Band III channel, dwell ms waiting for sync; calls found(channel) for each
    // channel with an ensemble. Stops early when stop() returns true.
    void scan(int dwellMs, const std::function<void(const Channel &, const std::string &label)> &found,
              const std::function<bool()> &stop);

    // ---- gain (tenths of a dB, as OpenDial's sources count it) ----
    std::vector<int> gainSteps() const;          // empty: the source has no gain (a recording)
    void setGain(int tenths, bool agc);          // agc = the tuner's own AGC
    std::string sourceDescription() const;

private:
    // ---- RadioControllerInterface (welle.io's receiver -> us) ----
    void onSNR(float snr) override;
    void onFrequencyCorrectorChange(int, int) override {}
    void onSyncChange(char isSync) override;
    void onSignalPresence(bool) override {}
    void onServiceDetected(uint32_t sId) override;
    void onNewEnsemble(uint16_t eId) override { eid_ = eId; }
    void onSetEnsembleLabel(DabLabel &label) override;
    void onDateTimeUpdate(const dab_date_time_t &) override {}
    void onFIBDecodeSuccess(bool, const uint8_t *) override {}
    void onNewImpulseResponse(std::vector<float> &&) override {}
    void onConstellationPoints(std::vector<DSPCOMPLEX> &&) override {}
    void onNewNullSymbol(std::vector<DSPCOMPLEX> &&) override {}
    void onTIIMeasurement(tii_measurement_t &&) override {}
    void onMessage(message_level_t level, const std::string &text, const std::string &text2) override;
    void onInputFailure() override;

    // ---- ProgrammeHandlerInterface (the played service -> us) ----
    void onFrameErrors(int frameErrors) override;
    void onNewAudio(std::vector<int16_t> &&audioData, int sampleRate, const std::string &mode) override;
    void onRsErrors(bool uncorrectedErrors, int numCorrectedErrors) override;
    void onAacErrors(int aacErrors) override;
    void onNewDynamicLabel(const std::string &label) override;
    void onMOT(const mot_file_t &mot_file) override;
    void onPADLengthError(size_t, size_t) override {}

    Listener &l_;
    std::unique_ptr<IqSourceInput> input_;
    std::unique_ptr<RadioReceiver> rx_;
    std::atomic<bool> synced_{false};
    std::atomic<uint16_t> eid_{0};   // from onNewEnsemble: callbacks run under welle.io locks, never call rx_ in them
    std::atomic<int> frameErrors_{0}, aacErrors_{0};
};

}  // namespace dab
