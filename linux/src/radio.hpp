// The radio: dab::Engine with a USB RTL-SDR, an rtl_tcp server or a recording, run from one worker
// thread (tuning and scanning take seconds; the window never waits). The engine's callbacks
// (decoder threads) land in a snapshot the window reads five times a second; the audio goes to
// the AudioPlayer. The Linux side of windows/src/radio.* (plus rtl_tcp).
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "audio.hpp"
#include "dab_engine.hpp"
#include "dabsong.hpp"

struct DabService {
    unsigned sid = 0;
    std::string label, shortLabel, kind, protection;   // kind: "DAB+", "DAB", "data"
    int kbps = 0, pty = 0, subch = -1;
    bool audio() const { return kind != "data"; }
};

struct Snapshot {
    bool sync = false, everSynced = false;
    float snr = 0;
    std::string ensemble;
    unsigned eid = 0;
    std::vector<DabService> services;
    std::string dls;
    std::string slide;                 // the newest slide's bytes (JPEG/PNG), "" = none yet
    int slideGen = 0;
    // cover art online: the song from the DLS / DL Plus, and whether the slide is the song's own
    bool hasSong = false;
    std::string songArtist, songTitle;
    int songSerial = 0;
    bool slideIsSongArt = false;
    long long frameErrors = 0, aacErrors = 0, rsCorrected = 0, rsUncorrected = 0;
    long long lastErrorMs = 0;
    std::string audioMode;
    int audioRate = 0;
    bool inputEnded = false;
};

class Radio : public dab::Listener {
public:
    enum Source { NONE, USB, TCP, FILE };
    Radio();
    ~Radio() override;

    // Opens RTL-SDR number `device`, sets the gain, then tunes `channel` (or scans Band III
    // first). Runs on the worker; message() says how it went.
    void startUsb(int device, const std::string &channel, bool scanFirst, int gainIndex, bool agc);
    // The same with an rtl_tcp server (host, port) instead of a dongle on this computer.
    void startTcp(const std::string &host, int port, const std::string &channel, bool scanFirst, int gainIndex, bool agc);
    // A recording (2.048 MS/s, u8; ".s8" in the name = s8), played at the real speed, looping.
    void openFile(const std::string &path);
    void stop();

    Source source() const { return source_; }
    bool on() const { return source_ != NONE; }
    bool live() const { Source s = source_; return s == USB || s == TCP; }   // a receiver we can tune
    bool opening() const { return opening_; }
    std::string message() const;            // why the radio is off, or what it is doing
    std::string sourceName() const;
    std::string sourceDescription() const;
    std::string channel() const;            // what the source is on; "" = a recording without one

    void tune(const std::string &channel);
    void scan();
    void stopScan() { stopScan_ = true; }
    bool scanning() const { return scanning_; }
    // Channels the scan found since the last call (channel, ensemble label), and whether it ended.
    std::vector<std::pair<std::string, std::string>> takeScanFound(bool &ended);

    void play(unsigned sid);
    unsigned playingSid() const { return playingSid_; }
    void setPaused(bool p) { player_.paused = p; }
    bool paused() const { return player_.paused; }
    void setVolume(int percent) { player_.volume = percent / 100.0f; }

    std::vector<int> gainSteps() const;
    void setGain(int index, bool agc);
    std::string gainText() const;

    void tick();                            // 5 times a second, from the window
    Snapshot snapshot() const;
    std::vector<std::string> log() const;
    void addLog(const std::string &line);
    static void setLogFile(const std::string &path);    // test hook
    void setMessage(const std::string &m);  // what the window shows while the radio is off

private:
    // dab::Listener (decoder threads)
    void onSync(bool) override;
    void onSnr(float) override;
    void onAudio(const int16_t *pcm, size_t samples, int rate, const std::string &mode) override;
    void onDls(const std::string &) override;
    void onDlPlus(const std::string &artist, const std::string &title, bool running) override;
    void onSlide(const dab::Slide &) override;
    void onErrors(int frame, int aac, bool rsUncorrected, int rsCorrected) override;
    void onMessage(bool error, const std::string &) override;
    void onInputEnded() override;

    void post(std::function<void()> f);
    void workerLoop();
    void resetPlaying();
    // After a live source opened (on the worker): gain, then tune or scan.
    void liveOpened(std::unique_ptr<iq::Source> src, Source kind, const std::string &name, const std::string &report,
                    const std::string &channel, bool scanFirst, int gainIndex, bool agc);

    AudioPlayer player_;
    std::unique_ptr<dab::Engine> engine_;

    std::atomic<Source> source_{NONE};
    std::atomic<bool> opening_{false}, scanning_{false}, stopScan_{false}, closing_{false};
    std::atomic<unsigned> playingSid_{0};
    std::atomic<bool> pollBusy_{false};
    long long nextPollMs_ = 0;

    mutable std::mutex m_;
    Snapshot snap_;
    dabsong::Tracker song_;
    dabsong::SlideJudge judge_;
    std::string message_, sourceName_, sourceDesc_, channel_;
    std::vector<int> gainSteps_;
    int gainIndex_ = -1;
    bool agc_ = false;
    std::vector<std::pair<std::string, std::string>> scanFound_;
    bool scanEnded_ = false;
    std::deque<std::string> log_;

    std::thread worker_;
    std::mutex qm_;
    std::condition_variable qcv_;
    std::deque<std::function<void()>> queue_;
    bool stopWorker_ = false;
};

std::string ptyName(int pty);                 // DAB programme type (the international table)
