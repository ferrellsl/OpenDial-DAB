// opendial-dab-cli - milestone 1: decode a DAB/DAB+ service from an IQ recording through the
// OpenDial-DAB engine (OpenDial iq::Source -> IqSourceInput -> welle.io).
//
//   opendial-dab-cli <recording.iq> [--format u8|s8] [--realtime] [--service NAME|0xSID]
//                    [--wav out.wav] [--slides DIR] [--timeout SECONDS]
//
// Prints the ensemble and its services, plays one service (the named one, else the first audio
// service) to the end of the recording, writes its audio to a WAV file, the MOT slides to DIR,
// and prints each DLS text. Exit code 0 if audio was decoded.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#include "dab_engine.hpp"
#include "iqsource_file.hpp"

namespace {

class Wav {
public:
    ~Wav() { close(); }
    void write(const int16_t *pcm, size_t n, int rate) {
        if (path.empty()) return;
        if (!f) {
            f = std::fopen(path.c_str(), "wb");
            if (!f) return;
            this->rate = rate;
            uint8_t hdr[44] = {};
            std::fwrite(hdr, 1, 44, f);
        }
        std::fwrite(pcm, 2, n, f);
        bytes += uint32_t(n * 2);
    }
    void close() {
        if (!f) return;
        auto le32 = [](uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = uint8_t(v >> (8 * i)); };
        auto le16 = [](uint8_t *p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); };
        uint8_t h[44];
        std::memcpy(h, "RIFF", 4); le32(h + 4, 36 + bytes); std::memcpy(h + 8, "WAVEfmt ", 8);
        le32(h + 16, 16); le16(h + 20, 1); le16(h + 22, 2); le32(h + 24, rate);
        le32(h + 28, rate * 4); le16(h + 32, 4); le16(h + 34, 16);
        std::memcpy(h + 36, "data", 4); le32(h + 40, bytes);
        std::fseek(f, 0, SEEK_SET);
        std::fwrite(h, 1, 44, f);
        std::fclose(f);
        f = nullptr;
    }
    std::string path;
    uint32_t bytes = 0;
    int rate = 48000;
private:
    std::FILE *f = nullptr;
};

struct Cli : dab::Listener {
    std::mutex m;
    Wav wav;
    std::string slideDir;
    std::string lastDls;
    std::atomic<uint64_t> audioSamples{0};
    std::atomic<int> slides{0}, rsUncorrected{0}, rsCorrected{0}, frameErrors{0}, aacErrors{0};
    std::atomic<bool> ended{false};
    std::string mode;
    int rate = 0;
    float snr = 0;

    void onSync(bool s) override { std::fprintf(stderr, "sync: %s\n", s ? "yes" : "lost"); }
    void onSnr(float s) override { snr = s; }
    void onEnsemble(uint16_t eid, const std::string &label) override {
        std::fprintf(stderr, "ensemble 0x%04X \"%s\"\n", eid, label.c_str());
    }
    void onAudio(const int16_t *pcm, size_t n, int r, const std::string &md) override {
        std::lock_guard<std::mutex> g(m);
        if (r != rate || md != mode) { std::fprintf(stderr, "audio: %d Hz, %s\n", r, md.c_str()); rate = r; mode = md; }
        wav.write(pcm, n, r);
        audioSamples += n / 2;
    }
    void onDls(const std::string &t) override {
        std::lock_guard<std::mutex> g(m);
        if (t != lastDls) { std::printf("DLS: %s\n", t.c_str()); std::fflush(stdout); lastDls = t; }
    }
    void onSlide(const dab::Slide &s) override {
        int n = ++slides;
        std::printf("slide %d: \"%s\" %s, %zu bytes\n", n, s.name.c_str(), s.mime.c_str(), s.data.size());
        std::fflush(stdout);
        if (slideDir.empty()) return;
        std::filesystem::create_directories(slideDir);
        char name[64];
        std::snprintf(name, sizeof name, "slide%02d.%s", n, s.mime == "image/png" ? "png" : "jpg");
        std::ofstream(std::filesystem::path(slideDir) / name, std::ios::binary)
            .write(reinterpret_cast<const char *>(s.data.data()), std::streamsize(s.data.size()));
    }
    void onErrors(int fe, int aac, bool rsU, int rsC) override {
        frameErrors = fe; aacErrors = aac;
        if (rsU) rsUncorrected++;
        rsCorrected += rsC;
    }
    void onMessage(bool err, const std::string &t) override { std::fprintf(stderr, "%s: %s\n", err ? "error" : "info", t.c_str()); }
    void onInputEnded() override { ended = true; }
};

void usage() {
    std::fprintf(stderr,
        "usage: opendial-dab-cli <recording.iq> [--format u8|s8] [--realtime] [--loop]\n"
        "                        [--service NAME|0xSID] [--wav out.wav] [--slides DIR] [--timeout SECONDS]\n"
        "The recording is raw I/Q at 2.048 MS/s.\n");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 2; }
    std::string file = argv[1], service, format = "u8";
    bool realtime = false, loop = false;
    int timeout = 120;
    Cli cli;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { usage(); std::exit(2); } return argv[++i]; };
        if (a == "--format") format = next();
        else if (a == "--realtime") realtime = true;
        else if (a == "--loop") loop = true;
        else if (a == "--service") service = next();
        else if (a == "--wav") cli.wav.path = next();
        else if (a == "--slides") cli.slideDir = next();
        else if (a == "--timeout") timeout = std::atoi(next().c_str());
        else { usage(); return 2; }
    }

    auto src = std::make_unique<iq::FileSource>(file,
        format == "s8" ? iq::FileSource::Format::S8 : iq::FileSource::Format::U8, realtime, loop);
    if (!src->ok()) { std::fprintf(stderr, "cannot open %s\n", file.c_str()); return 1; }

    auto t0 = std::chrono::steady_clock::now();
    auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    auto timedOut = [&] { return elapsed() > timeout || cli.ended; };

    dab::Engine engine(cli);
    engine.open(std::move(src), !realtime);
    engine.start();

    engine.waitForEnsemble(timedOut);
    auto list = engine.services();
    if (list.empty()) { std::fprintf(stderr, "no ensemble found\n"); return 1; }

    std::printf("Ensemble 0x%04X \"%s\", %zu services:\n", engine.ensembleId(), engine.ensembleLabel().c_str(), list.size());
    const dab::ServiceInfo *pick = nullptr;
    for (const auto &s : list) {
        std::printf("  0x%04X  %-16s  %s", s.sid, s.label.c_str(), s.audio ? (s.dabPlus ? "DAB+" : "DAB ") : "data");
        if (s.audio) std::printf("  %3d kbps  subch %d  %s", s.bitrate, s.subchId, s.protection.c_str());
        std::printf("\n");
        bool match = service.empty() ? (s.audio && !pick)
                                     : (s.label.find(service) != std::string::npos ||
                                        std::strtoul(service.c_str(), nullptr, 0) == s.sid);
        if (match && !pick) pick = &s;
    }
    std::fflush(stdout);
    if (!pick) { std::fprintf(stderr, "service not found\n"); return 1; }
    const uint32_t sid = pick->sid;
    std::printf("Playing 0x%04X \"%s\"\n", sid, pick->label.c_str());
    std::fflush(stdout);
    if (!realtime) {
        // Read as fast as the decoder goes, the recording is mostly used up while the ensemble
        // list settles (welle.io waits for it in wall-clock time). Play it again from the start
        // and tune the service as soon as the FIC places it: a few frames after sync.
        auto again = std::make_unique<iq::FileSource>(file,
            format == "s8" ? iq::FileSource::Format::S8 : iq::FileSource::Format::U8, false, loop);
        cli.ended = false;
        engine.open(std::move(again), true);
        engine.start();
        if (!engine.waitForService(sid, timedOut)) { std::fprintf(stderr, "service lost\n"); return 1; }
    }
    if (!engine.play(sid)) { std::fprintf(stderr, "play failed\n"); return 1; }

    while (!timedOut()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    engine.close();
    cli.wav.close();

    double secs = cli.rate ? double(cli.audioSamples) / cli.rate : 0;
    std::printf("Done in %.1f s: %.1f s of audio (%s, %d Hz), %d slides, SNR %.1f dB, "
                "frame errors %d, AAC errors %d, RS corrected %d, RS uncorrectable %d\n",
                elapsed(), secs, cli.mode.c_str(), cli.rate, int(cli.slides), cli.snr,
                int(cli.frameErrors), int(cli.aacErrors), int(cli.rsCorrected), int(cli.rsUncorrected));
    return cli.audioSamples > 0 ? 0 : 1;
}
