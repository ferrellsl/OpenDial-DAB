// dab_engine.cpp - see dab_engine.hpp.
#include "dab_engine.hpp"

#include <atomic>
#include <chrono>
#include <thread>

#include "ensemble_wait.h"
#include "iq_input.hpp"
#include "radio-receiver.h"
#include "channels.h"

namespace dab {

static std::string trimmed(std::string s) {   // DAB labels are padded to 16 characters with spaces
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::vector<Channel> bandIII() {
    static const char *names[] = {"5A", "5B", "5C", "5D", "6A", "6B", "6C", "6D", "7A", "7B", "7C", "7D",
                                  "8A", "8B", "8C", "8D", "9A", "9B", "9C", "9D", "10A", "10N", "10B",
                                  "10C", "10D", "11A", "11N", "11B", "11C", "11D", "12A", "12N", "12B",
                                  "12C", "12D", "13A", "13B", "13C", "13D", "13E", "13F"};
    Channels ch;
    std::vector<Channel> out;
    for (const char *n : names) {
        int hz = ch.getFrequency(n);
        if (hz > 0) out.push_back({n, hz});
    }
    return out;
}

// DL Plus comes from our patched pad_decoder.cpp through a plain global hook (welle.io has no
// callback for it). One engine is live at a time in all our apps, so the newest one gets it.
}   // namespace dab
extern void (*opendial_dlplus_hook)(const std::string &artist, const std::string &title, bool running);
namespace dab {
static std::atomic<Engine *> g_dlplusEngine{nullptr};
static void dlplusForward(const std::string &artist, const std::string &title, bool running) {
    if (Engine *e = g_dlplusEngine.load()) e->forwardDlPlus(artist, title, running);
}

Engine::Engine(Listener &listener) : l_(listener) {
    g_dlplusEngine = this;
    opendial_dlplus_hook = dlplusForward;
}
Engine::~Engine() {
    close();
    Engine *me = this;
    g_dlplusEngine.compare_exchange_strong(me, nullptr);
}
void Engine::forwardDlPlus(const std::string &artist, const std::string &title, bool running) {
    l_.onDlPlus(artist, title, running);
}

bool Engine::open(std::unique_ptr<iq::Source> src, bool lossless) {
    close();
    if (!src) return false;
    input_ = std::make_unique<IqSourceInput>(std::move(src), lossless);
    RadioReceiverOptions rro;   // welle.io's defaults
    rx_ = std::make_unique<RadioReceiver>(*this, *input_, rro);
    return true;
}

void Engine::close() {
    if (rx_) rx_->stop();
    rx_.reset();
    if (input_) input_->stop();
    input_.reset();
    synced_ = false;
}

bool Engine::tune(const std::string &channel) {
    if (!rx_) return false;
    Channels ch;
    int hz = ch.getFrequency(channel);
    if (hz <= 0) return false;
    synced_ = false;
    input_->setFrequency(hz);
    rx_->restart(false);
    return true;
}

void Engine::start() {
    if (!rx_) return;
    synced_ = false;
    rx_->restart(false);
}

bool Engine::inputEnded() const { return !input_ || input_->ended(); }

std::string Engine::ensembleLabel() const { return rx_ ? trimmed(rx_->getEnsembleLabel().utf8_label()) : std::string(); }
uint16_t Engine::ensembleId() const { return rx_ ? rx_->getEnsembleId() : 0; }

std::vector<ServiceInfo> Engine::services() const {
    std::vector<ServiceInfo> out;
    if (!rx_) return out;
    for (const auto &s : rx_->getServiceList()) {
        ServiceInfo si;
        si.sid = s.serviceId;
        si.label = trimmed(s.serviceLabel.utf8_label());
        si.shortLabel = trimmed(s.serviceLabel.fig1_shortlabel_utf8());
        si.pty = s.programType;
        for (const auto &sc : rx_->getComponents(s)) {
            if (sc.transportMode() != TransportMode::Audio) continue;
            si.audio = true;
            si.dabPlus = sc.audioType() == AudioServiceComponentType::DABPlus;
            auto sub = rx_->getSubchannel(sc);
            si.subchId = sub.subChId;
            si.bitrate = sub.bitrate();
            si.protection = sub.protection();
            break;
        }
        out.push_back(si);
    }
    return out;
}

void Engine::waitForEnsemble(const std::function<bool()> &stop) {
    if (!rx_) return;
    while (rx_->getServiceList().empty()) {
        if (stop && stop()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    wait_for_complete_ensemble(*rx_, stop);
}

bool Engine::waitForService(uint32_t sid, const std::function<bool()> &stop) {
    while (rx_) {
        Service s = rx_->getService(sid);
        if (s.serviceId == sid && rx_->serviceHasAudioComponent(s)) {
            for (const auto &sc : rx_->getComponents(s))
                if (sc.transportMode() == TransportMode::Audio && rx_->getSubchannel(sc).subChId >= 0) return true;
        }
        if (stop && stop()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

bool Engine::play(uint32_t sid) {
    if (!rx_) return false;
    Service s = rx_->getService(sid);
    if (s.serviceId == 0) return false;
    frameErrors_ = aacErrors_ = 0;
    return rx_->playSingleProgramme(*this, std::string(), s);
}

void Engine::scan(int dwellMs, const std::function<void(const Channel &, const std::string &)> &found,
                  const std::function<bool()> &stop) {
    if (!rx_) return;
    for (const auto &c : bandIII()) {
        if (stop && stop()) return;
        synced_ = false;
        input_->setFrequency(c.hz);
        rx_->restart(true);
        auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(dwellMs);
        while (!synced_ && std::chrono::steady_clock::now() < until && !(stop && stop()))
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!synced_) continue;
        // Synced: give the FIC a few seconds for the ensemble label.
        auto labelUntil = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (rx_->getEnsembleLabel().utf8_label().empty() && std::chrono::steady_clock::now() < labelUntil)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        found(c, rx_->getEnsembleLabel().utf8_label());
    }
}

// ---- welle.io receiver callbacks ----
void Engine::onSNR(float snr) { l_.onSnr(snr); }
void Engine::onSyncChange(char isSync) { synced_ = isSync != 0; l_.onSync(synced_); }
void Engine::onServiceDetected(uint32_t sId) { l_.onServiceFound(sId); }
void Engine::onSetEnsembleLabel(DabLabel &label) { l_.onEnsemble(eid_, trimmed(label.utf8_label())); }
void Engine::onMessage(message_level_t level, const std::string &text, const std::string &text2) {
    l_.onMessage(level == message_level_t::Error, text + text2);
}
void Engine::onInputFailure() { l_.onInputEnded(); }

void Engine::onFrameErrors(int e) { frameErrors_ = e; l_.onErrors(e, aacErrors_, false, 0); }
void Engine::onNewAudio(std::vector<int16_t> &&pcm, int rate, const std::string &mode) {
    l_.onAudio(pcm.data(), pcm.size(), rate, mode);
}
void Engine::onRsErrors(bool uncorrected, int corrected) {
    if (uncorrected || corrected) l_.onErrors(frameErrors_, aacErrors_, uncorrected, corrected);
}
void Engine::onAacErrors(int e) { aacErrors_ = e; if (e) l_.onErrors(frameErrors_, e, false, 0); }
void Engine::onNewDynamicLabel(const std::string &label) { l_.onDls(label); }
void Engine::onMOT(const mot_file_t &f) {
    Slide s;
    s.name = f.content_name;
    s.mime = f.content_sub_type == 0x03 ? "image/png" : "image/jpeg";   // MOT image subtypes: 1 JPEG, 3 PNG
    s.data = f.data;
    l_.onSlide(s);
}

}  // namespace dab

namespace dab {

std::vector<int> Engine::gainSteps() const { return input_ ? input_->source().gainSteps() : std::vector<int>(); }

void Engine::setGain(int tenths, bool agc) {
    if (!input_) return;
    auto &src = input_->source();
    if (agc) { src.setGainMode(false); return; }
    src.setGainMode(true);
    src.setGain(tenths);
}

std::string Engine::sourceDescription() const { return input_ ? input_->getDescription() : std::string(); }

}  // namespace dab
