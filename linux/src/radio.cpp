#include "radio.hpp"
#include <algorithm>
#include <ctime>
#include <fcntl.h>
#include <regex>
#include <unistd.h>
#include "iqsource_file.hpp"
#include "iqsource_tcp.hpp"
#include "iqsource_usb.hpp"
#include "store.hpp"
#include "util.hpp"

Radio::Radio() {
    engine_.reset(new dab::Engine(*this));
    player_.start();
    worker_ = std::thread([this] { workerLoop(); });
}

Radio::~Radio() {
    stop();
    {
        std::lock_guard<std::mutex> l(qm_);
        stopWorker_ = true;
    }
    qcv_.notify_all();
    if (worker_.joinable()) worker_.join();
    player_.stop();
    engine_.reset();
}

void Radio::post(std::function<void()> f) {
    {
        std::lock_guard<std::mutex> l(qm_);
        queue_.push_back(std::move(f));
    }
    qcv_.notify_all();
}

void Radio::workerLoop() {
    while (true) {
        std::function<void()> f;
        {
            std::unique_lock<std::mutex> l(qm_);
            qcv_.wait(l, [&] { return stopWorker_ || !queue_.empty(); });
            if (queue_.empty()) return;
            f = std::move(queue_.front());
            queue_.pop_front();
        }
        f();
    }
}

void Radio::setMessage(const std::string &m) {
    std::lock_guard<std::mutex> l(m_);
    message_ = m;
}
std::string Radio::message() const { std::lock_guard<std::mutex> l(m_); return message_; }
std::string Radio::sourceName() const { std::lock_guard<std::mutex> l(m_); return sourceName_; }
std::string Radio::sourceDescription() const { std::lock_guard<std::mutex> l(m_); return sourceDesc_; }
std::string Radio::channel() const { std::lock_guard<std::mutex> l(m_); return channel_; }
std::vector<int> Radio::gainSteps() const { std::lock_guard<std::mutex> l(m_); return gainSteps_; }

static std::string g_logFile;               // test hook --logfile: the Details log, also to a file
void Radio::setLogFile(const std::string &path) { g_logFile = path; }

void Radio::addLog(const std::string &line) {
    std::lock_guard<std::mutex> l(m_);
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    log_.push_back(fmt("%02d:%02d:%02d  ", t.tm_hour, t.tm_min, t.tm_sec) + line);
    if (!g_logFile.empty()) {
        if (::FILE *f = fopen(g_logFile.c_str(), "a")) {
            fprintf(f, "%s\n", log_.back().c_str());
            fclose(f);
        }
    }
    while (log_.size() > 200) log_.pop_front();
}
std::vector<std::string> Radio::log() const {
    std::lock_guard<std::mutex> l(m_);
    return std::vector<std::string>(log_.begin(), log_.end());
}

Snapshot Radio::snapshot() const {
    std::lock_guard<std::mutex> l(m_);
    Snapshot s = snap_;
    s.hasSong = song_.hasSong();
    s.songArtist = song_.song().artist;
    s.songTitle = song_.song().title;
    s.songSerial = song_.serial();
    s.slideIsSongArt = judge_.isSongArt(snap_.slide, song_.serial(), song_.hasSong());
    return s;
}

void Radio::resetPlaying() {
    std::lock_guard<std::mutex> l(m_);
    Snapshot fresh;
    fresh.services = {};
    snap_ = fresh;
    song_.reset();
    judge_.reset();
    playingSid_ = 0;
    player_.clear();
}

// ------------------------------------------------------------------ sources

void Radio::startUsb(int device, const std::string &channel, bool scanFirst, int gainIndex, bool agc) {
    stop();
    opening_ = true;
    setMessage("Opening the RTL-SDR…");
    post([=] {
        closing_ = false;
        int n = (int)rtlsdr_get_device_count();
        if (n <= 0) {
            setMessage("No RTL-SDR found. Plug it in, then click Start radio. (No dongle here? Use an rtl_tcp server or a recording from \xE2\x9A\x99.)");
            opening_ = false;
            return;
        }
        int index = std::min(std::max(device, 0), n - 1);
        std::string report;
        auto src = iq::UsbSource::openIndex((uint32_t)index, &report);
        if (!src) {
            setMessage("The RTL-SDR did not open. Is another program using it, or may this user not open it? "
                       "(The .deb installs a udev rule for that; replug the dongle after installing.)");
            addLog(report);
            opening_ = false;
            return;
        }
        std::string name = src->product();
        if (trim(name).empty()) name = rtlsdr_get_device_name(index);
        liveOpened(std::move(src), USB, trim(name), report, channel, scanFirst, gainIndex, agc);
    });
    if (scanFirst) scan();
}

void Radio::startTcp(const std::string &host, int port, const std::string &channel, bool scanFirst, int gainIndex, bool agc) {
    stop();
    opening_ = true;
    setMessage(fmt("Connecting to rtl_tcp at %s:%d\xE2\x80\xA6", host.c_str(), port));
    post([=] {
        closing_ = false;
        std::string report;
        auto src = iq::TcpSource::open(host, port, &report);
        if (!src) {
            setMessage(fmt("No rtl_tcp server answered at %s:%d. Is rtl_tcp running there (rtl_tcp -a 0.0.0.0)? ", host.c_str(), port) + report);
            addLog(report);
            opening_ = false;
            return;
        }
        liveOpened(std::move(src), TCP, fmt("rtl_tcp %s:%d", host.c_str(), port), report, channel, scanFirst, gainIndex, agc);
    });
    if (scanFirst) scan();
}

void Radio::liveOpened(std::unique_ptr<iq::Source> src, Source kind, const std::string &name, const std::string &report,
                       const std::string &channel, bool scanFirst, int gainIndex, bool agc) {
    engine_->open(std::move(src), false);
    {
        std::lock_guard<std::mutex> l(m_);
        sourceName_ = name;
        sourceDesc_ = report;
        gainSteps_ = engine_->gainSteps();
        gainIndex_ = gainIndex >= 0 && gainIndex < (int)gainSteps_.size() ? gainIndex : (int)gainSteps_.size() * 2 / 3;
        agc_ = agc;
        channel_ = channel;
        message_.clear();
    }
    addLog("Opened " + name);
    source_ = kind;
    opening_ = false;
    {
        std::lock_guard<std::mutex> l(m_);
        if (!gainSteps_.empty()) engine_->setGain(gainSteps_[gainIndex_], agc_);
        else if (agc_) engine_->setGain(0, true);
    }
    if (!scanFirst) {
        addLog("Tune " + channel);
        engine_->tune(channel);
    }
}

void Radio::openFile(const std::string &path) {
    stop();
    opening_ = true;
    std::string name = path.substr(path.find_last_of('/') + 1);
    post([=] {
        closing_ = false;
        int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) {
            setMessage("The recording did not open: " + name);
            opening_ = false;
            return;
        }
        bool s8 = upper(name).find(".S8") != std::string::npos;
        auto src = std::make_unique<iq::FileSource>(fd, name, s8 ? iq::FileSource::Format::S8 : iq::FileSource::Format::U8,
                                                    true, true);
        if (!src->ok()) {
            setMessage("The recording did not open: " + name);
            opening_ = false;
            return;
        }
        // a recording made on a known channel says so in its name ("12B.iq")
        std::smatch mt;
        std::string ch;
        static const std::regex re("(^|[^0-9A-Za-z])(5[A-Da-d]|[6-9][A-Da-d]|1[0-2][A-Da-d]|13[A-Fa-f])([^0-9A-Za-z]|$)");
        if (std::regex_search(name, mt, re)) ch = upper(mt[2].str());
        engine_->open(std::move(src), false);
        engine_->start();
        {
            std::lock_guard<std::mutex> l(m_);
            sourceName_ = name;
            sourceDesc_ = path + (s8 ? " (s8)" : " (u8)") + ", 2.048 MS/s, looping";
            gainSteps_.clear();
            channel_ = ch;
            message_.clear();
        }
        addLog("Opened " + name);
        source_ = FILE;
        opening_ = false;
    });
}

void Radio::stop() {
    stopScan_ = true;
    closing_ = true;
    player_.clear();
    if (source_ == NONE && !opening_) {
        resetPlaying();
        return;
    }
    source_ = NONE;
    post([this] {
        engine_->close();
        player_.clear();
        addLog("Stopped");
    });
    resetPlaying();
    setMessage("");
}

// ------------------------------------------------------------------ tuning

void Radio::tune(const std::string &ch) {
    if (!live() || scanning_) return;
    {
        std::lock_guard<std::mutex> l(m_);
        channel_ = ch;
    }
    resetPlaying();
    addLog("Tune " + ch);
    post([this, ch] { engine_->tune(ch); });
}

void Radio::scan() {
    if (scanning_) return;
    scanning_ = true;
    stopScan_ = false;
    {
        std::lock_guard<std::mutex> l(m_);
        scanFound_.clear();
        scanEnded_ = false;
    }
    resetPlaying();
    addLog("Scanning Band III");
    post([this] {
        if (!live()) {
            scanning_ = false;
            std::lock_guard<std::mutex> l(m_);
            scanEnded_ = true;
            return;
        }
        int found = 0;
        engine_->scan(1500, [&](const dab::Channel &c, const std::string &label) {
            found++;
            std::string lb = trim(label);
            addLog("Found " + c.name + " " + lb);
            std::lock_guard<std::mutex> l(m_);
            scanFound_.push_back({c.name, lb});
        }, [this] { return stopScan_.load(); });
        addLog(fmt("Scan found %d ensemble(s)", found));
        scanning_ = false;
        std::lock_guard<std::mutex> l(m_);
        scanEnded_ = true;
    });
}

std::vector<std::pair<std::string, std::string>> Radio::takeScanFound(bool &ended) {
    std::lock_guard<std::mutex> l(m_);
    auto r = std::move(scanFound_);
    scanFound_.clear();
    ended = scanEnded_;
    scanEnded_ = false;
    return r;
}

void Radio::play(unsigned sid) {
    if (!on()) return;
    playingSid_ = sid;
    {
        std::lock_guard<std::mutex> l(m_);
        snap_.dls.clear();
        snap_.slide.clear();
        song_.reset();
        judge_.reset();
        snap_.frameErrors = snap_.aacErrors = snap_.rsCorrected = snap_.rsUncorrected = 0;
        snap_.lastErrorMs = 0;
        snap_.audioMode.clear();
        snap_.audioRate = 0;
    }
    player_.clear();
    addLog(fmt("Play %04X", sid));
    post([this, sid] {
        if (!engine_->play(sid)) addLog(fmt("Cannot play %04X", sid));
    });
}

void Radio::setGain(int index, bool agc) {
    int tenths = 0;
    {
        std::lock_guard<std::mutex> l(m_);
        if (gainSteps_.empty()) return;
        gainIndex_ = std::min(std::max(index, 0), (int)gainSteps_.size() - 1);
        agc_ = agc;
        tenths = gainSteps_[gainIndex_];
    }
    post([this, tenths, agc] { engine_->setGain(tenths, agc); });
}

std::string Radio::gainText() const {
    std::lock_guard<std::mutex> l(m_);
    if (gainSteps_.empty()) return "-";
    if (agc_) return "auto (tuner AGC)";
    return fmt("%.1f dB", gainSteps_[std::min(std::max(gainIndex_, 0), (int)gainSteps_.size() - 1)] / 10.0);
}

// The service list keeps arriving with the FIC: read it on the worker every 0.7 s.
void Radio::tick() {
    {
        std::lock_guard<std::mutex> l(m_);
        song_.tick(nowMs());
    }
    if (!on() || scanning_ || pollBusy_) return;
    long long now = nowMs();
    if (now < nextPollMs_) return;
    nextPollMs_ = now + 700;
    pollBusy_ = true;
    post([this] {
        std::vector<DabService> list;
        for (const dab::ServiceInfo &s : engine_->services()) {
            DabService v;
            v.sid = s.sid;
            v.label = trim(s.label);
            v.shortLabel = trim(s.shortLabel);
            v.kind = s.audio ? (s.dabPlus ? "DAB+" : "DAB") : "data";
            v.kbps = s.bitrate;
            v.pty = s.pty;
            v.subch = s.subchId;
            v.protection = s.protection;
            list.push_back(v);
        }
        std::sort(list.begin(), list.end(), [](const DabService &a, const DabService &b) {
            std::string x = upper(a.label), y = upper(b.label);
            return x != y ? x < y : a.sid < b.sid;
        });
        std::string ens = trim(engine_->ensembleLabel());
        unsigned eid = engine_->ensembleId();
        {
            std::lock_guard<std::mutex> l(m_);
            if (source_ != NONE) {
                snap_.services = std::move(list);
                snap_.ensemble = ens;
                snap_.eid = eid;
            }
        }
        pollBusy_ = false;
    });
}

// ------------------------------------------------------------------ engine callbacks

void Radio::onSync(bool s) {
    std::lock_guard<std::mutex> l(m_);
    snap_.sync = s;
    if (s) snap_.everSynced = true;
}
void Radio::onSnr(float v) { std::lock_guard<std::mutex> l(m_); snap_.snr = v; }
void Radio::onAudio(const int16_t *pcm, size_t n, int rate, const std::string &mode) {
    {
        std::lock_guard<std::mutex> l(m_);
        snap_.audioMode = mode;
        snap_.audioRate = rate;
    }
    if (closing_ || playingSid_ == 0) return;
    player_.push(pcm, n, rate);
}
void Radio::onDls(const std::string &t) {
    std::lock_guard<std::mutex> l(m_);
    snap_.dls = trim(t);
    song_.onDls(snap_.dls, nowMs());
}
void Radio::onDlPlus(const std::string &artist, const std::string &title, bool running) {
    bool changed;
    {
        std::lock_guard<std::mutex> l(m_);
        changed = song_.onDlPlus(artist, title, running, nowMs());
    }
    if (changed)
        addLog(running && !artist.empty() && !title.empty() ? fmt("DL Plus: %s / %s", artist.c_str(), title.c_str())
                                                            : std::string("DL Plus: no song now"));
}
void Radio::onSlide(const dab::Slide &s) {
    std::string bytes(s.data.begin(), s.data.end());
    unsigned sid = playingSid_;
    std::string ch;
    {
        std::lock_guard<std::mutex> l(m_);
        if (sid == 0) return;
        snap_.slide = bytes;
        snap_.slideGen++;
        judge_.onSlide(bytes, song_.serial(), song_.hasSong());
        ch = channel_;
    }
    slides::save(ch, sid, bytes);
}
void Radio::onErrors(int frame, int aac, bool rsUnc, int rsCor) {
    std::lock_guard<std::mutex> l(m_);
    snap_.frameErrors += frame;
    snap_.aacErrors += aac;
    snap_.rsCorrected += rsCor;
    if (rsUnc) snap_.rsUncorrected++;
    if (frame > 0 || aac > 0 || rsUnc) snap_.lastErrorMs = nowMs();
}
void Radio::onMessage(bool error, const std::string &t) { addLog(error ? "error: " + t : t); }
void Radio::onInputEnded() {
    addLog("The source stopped");
    std::lock_guard<std::mutex> l(m_);
    snap_.inputEnded = true;
    snap_.sync = false;
}

// DAB programme types (ETSI TS 101 756, table 12: the international table, as RDS outside North America).
std::string ptyName(int pty) {
    static const char *names[] = {
        "", "News", "Current Affairs", "Information", "Sport", "Education", "Drama", "Culture",
        "Science", "Varied", "Pop Music", "Rock Music", "Easy Listening", "Light Classical",
        "Serious Classical", "Other Music", "Weather", "Finance", "Children's Programs",
        "Social Affairs", "Religion", "Phone In", "Travel", "Leisure", "Jazz Music",
        "Country Music", "National Music", "Oldies Music", "Folk Music", "Documentary"};
    return pty > 0 && pty < (int)(sizeof names / sizeof names[0]) ? names[pty] : "";
}
