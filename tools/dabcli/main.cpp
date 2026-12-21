// opendial-dab-cli - decode a DAB/DAB+ service through the OpenDial-DAB engine
// (OpenDial iq::Source -> IqSourceInput -> welle.io).
//
//   opendial-dab-cli <recording.iq> [--format u8|s8] [--realtime] [--loop]
//                    [--service NAME|0xSID] [--wav out.wav] [--slides DIR] [--timeout SECONDS]
//   opendial-dab-cli --rtltcp HOST[:PORT] (--channel 5C | --scan [--scan-only])
//                    [--gain TENTHS | --gain-db DB | --agc] [--dwell-ms MS] [--play]
//                    [--service NAME|0xSID] [--wav out.wav] [--slides DIR] [--timeout SECONDS]
//
// File mode (milestone 1): prints the ensemble and its services, plays one service (the named
// one, else the first audio service) to the end of the recording, writes its audio to a WAV
// file, the MOT slides to DIR, and prints each DLS text. Exit code 0 if audio was decoded.
//
// Live mode (milestone 2, docs/PLAN.md): the samples come from an rtl_tcp server (an RTL-SDR
// dongle on another machine, `rtl_tcp -a 0.0.0.0` there) instead of a USB dongle or a file.
// --channel tunes one Band III channel; --scan dwells on each Band III channel and plays the
// first ensemble found (--scan-only just lists them). --play sends the decoded audio to aplay
// (Linux); without it, use --wav to record while listening to the DLS/slides on the terminal.
// --timeout 0 means: run until Ctrl-C or the rtl_tcp connection drops.
#if defined(_WIN32)
#define OPENDIAL_DAB_HAVE_TCP 0
#else
#define OPENDIAL_DAB_HAVE_TCP 1
#endif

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
#if OPENDIAL_DAB_HAVE_TCP
#include <csignal>
#include "iqsource_tcp.hpp"
#endif

namespace {

std::atomic<bool> g_interrupted{false};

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
#if OPENDIAL_DAB_HAVE_TCP
    ~Cli() { closePlayer(); }
#endif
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

    // --play (live mode, Linux): pipe the decoded PCM to aplay, started at the service's rate.
    bool wantPlay = false;
#if OPENDIAL_DAB_HAVE_TCP
    std::FILE *player = nullptr;
    bool playerTried = false, playerFailed = false;
    void closePlayer() {
        if (player) { ::pclose(player); player = nullptr; }
    }
    void playPcm(const int16_t *pcm, size_t n, int r) {
        if (!wantPlay || playerFailed) return;
        if (!player) {
            if (playerTried) return;
            playerTried = true;
            char cmd[128];
            std::snprintf(cmd, sizeof cmd,
                          "aplay -q -f S16_LE -r %d -c 2", r);
            player = ::popen(cmd, "w");
            if (!player) {
                std::fprintf(stderr, "warning: --play needs aplay on the PATH (could not start it)\n");
                playerFailed = true;
                return;
            }
            std::fprintf(stderr, "playing audio via aplay (%d Hz, stereo)...\n", r);
        }
        if (std::fwrite(pcm, 2, n, player) != n) {
            std::fprintf(stderr, "warning: --play: aplay ended (audio device?); continuing without sound\n");
            closePlayer();
            playerFailed = true;
        }
    }
#endif

    void onSync(bool s) override { std::fprintf(stderr, "sync: %s\n", s ? "yes" : "lost"); }
    void onSnr(float s) override { snr = s; }
    void onEnsemble(uint16_t eid, const std::string &label) override {
        std::fprintf(stderr, "ensemble 0x%04X \"%s\"\n", eid, label.c_str());
    }
    void onAudio(const int16_t *pcm, size_t n, int r, const std::string &md) override {
        std::lock_guard<std::mutex> g(m);
        if (r != rate || md != mode) { std::fprintf(stderr, "audio: %d Hz, %s\n", r, md.c_str()); rate = r; mode = md; }
        wav.write(pcm, n, r);
#if OPENDIAL_DAB_HAVE_TCP
        playPcm(pcm, n, r);
#endif
        audioSamples += n / 2;
    }
    void onDlPlus(const std::string &artist, const std::string &title, bool running) override {
        std::printf("DL Plus: artist \"%s\", title \"%s\"%s\n", artist.c_str(), title.c_str(),
                    running ? "" : " (item not running)");
        std::fflush(stdout);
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
        "       opendial-dab-cli --rtltcp HOST[:PORT] (--channel 5C | --scan [--scan-only])\n"
        "                        [--gain TENTHS | --gain-db DB | --agc] [--dwell-ms MS] [--play]\n"
        "                        [--service NAME|0xSID] [--wav out.wav] [--slides DIR] [--timeout SECONDS]\n"
        "The recording is raw I/Q at 2.048 MS/s. --rtltcp: an rtl_tcp server (default port 1234);\n"
        "--gain is in tenths of a dB (300 = 30.0 dB), --timeout 0 = until Ctrl-C (live mode).\n");
}

#if OPENDIAL_DAB_HAVE_TCP
void onSignal(int) { g_interrupted = true; }

// "host:port" -> host, port (default 1234). Accepts [ipv6]:port too. False: bad address.
bool parseRtlTcpAddress(const std::string &addr, std::string &host, int &port) {
    host = addr;
    port = 1234;
    std::string portText;
    if (!addr.empty() && addr[0] == '[') {
        size_t close = addr.find(']');
        if (close == std::string::npos) return false;
        host = addr.substr(1, close - 1);
        if (close + 1 < addr.size()) {
            if (addr[close + 1] != ':' || close + 2 >= addr.size()) return false;
            portText = addr.substr(close + 2);
        }
    } else {
        size_t colon = addr.rfind(':');
        size_t first = addr.find(':');
        if (colon != std::string::npos && colon == first) {   // one colon: host:port
            host = addr.substr(0, colon);
            portText = addr.substr(colon + 1);
            if (portText.empty()) return false;
        }
        // zero colons: bare host name/address; more than one: a bare IPv6 address, default port
    }
    if (!portText.empty()) {
        char *end = nullptr;
        long p = std::strtol(portText.c_str(), &end, 10);
        if (!end || *end != '\0' || p < 1 || p > 65535) return false;
        port = int(p);
    }
    return !host.empty();
}
#endif

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 2; }
    std::string file, service, format = "u8", rtlTcp, channel;
    bool realtime = false, loop = false, scan = false, scanOnly = false, agc = false, gainGiven = false;
    int timeout = 120, dwellMs = 2000, gainTenths = 0;
    Cli cli;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { usage(); std::exit(2); } return argv[++i]; };
        if (a == "--format") format = next();
        else if (a == "--realtime") realtime = true;
        else if (a == "--loop") loop = true;
        else if (a == "--service") service = next();
        else if (a == "--wav") cli.wav.path = next();
        else if (a == "--slides") cli.slideDir = next();
        else if (a == "--timeout") timeout = std::atoi(next().c_str());
        else if (a == "--rtltcp") rtlTcp = next();
        else if (a == "--channel") channel = next();
        else if (a == "--scan") scan = true;
        else if (a == "--scan-only") { scan = true; scanOnly = true; }
        else if (a == "--gain") { gainTenths = std::atoi(next().c_str()); gainGiven = true; }
        else if (a == "--gain-db") { gainTenths = int(std::atof(next().c_str()) * 10.0); gainGiven = true; }
        else if (a == "--agc") agc = true;
        else if (a == "--dwell-ms") dwellMs = std::atoi(next().c_str());
        else if (a == "--play") cli.wantPlay = true;
        else if (!a.empty() && a[0] != '-' && file.empty()) file = a;   // positional recording
        else { usage(); return 2; }
    }

    const bool live = !rtlTcp.empty();
    if (!live && file.empty()) { usage(); return 2; }
    if (live && !file.empty()) {
        std::fprintf(stderr, "error: give either a recording or --rtltcp, not both\n");
        return 2;
    }
    if (live && !scan && channel.empty()) {
        std::fprintf(stderr, "error: --rtltcp needs --channel <5A..13F> or --scan\n");
        return 2;
    }
    if (live && (realtime || loop)) {
        std::fprintf(stderr, "warning: --realtime/--loop only apply to recordings, ignoring them\n");
        realtime = loop = false;
    }
    if (scan && !live) {
        std::fprintf(stderr, "error: --scan/--channel only apply with --rtltcp\n");
        return 2;
    }
#if OPENDIAL_DAB_HAVE_TCP
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGPIPE, SIG_IGN);   // a dead aplay pipe must not kill the decoder either
#endif

    auto t0 = std::chrono::steady_clock::now();
    auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    auto pastTimeout = [&] { return timeout > 0 && elapsed() > timeout; };

    std::unique_ptr<iq::Source> src;
    if (live) {
#if OPENDIAL_DAB_HAVE_TCP
        std::string host;
        int port = 1234;
        if (!parseRtlTcpAddress(rtlTcp, host, port)) {
            std::fprintf(stderr, "error: bad --rtltcp address \"%s\" (want HOST[:PORT])\n", rtlTcp.c_str());
            return 2;
        }
        std::string report;
        auto tcp = iq::TcpSource::open(host, port, &report);
        if (!tcp) { std::fprintf(stderr, "error: %s\n", report.c_str()); return 1; }
        std::fprintf(stderr, "%s\n", report.c_str());
        // Gain: explicit --gain/--agc wins; else the middle of the tuner's known steps, else AGC.
        auto steps = tcp->gainSteps();
        if (gainGiven && !agc) {
            tcp->setGainMode(true);
            tcp->setGain(gainTenths);
            std::fprintf(stderr, "gain: %.1f dB (manual)\n", gainTenths / 10.0);
        } else if (agc) {
            tcp->setGainMode(false);
            std::fprintf(stderr, "gain: tuner AGC\n");
        } else if (!steps.empty()) {
            int mid = steps[steps.size() / 2];
            tcp->setGainMode(true);
            tcp->setGain(mid);
            std::fprintf(stderr, "gain: %.1f dB (manual, middle step; --gain or --agc to change)\n", mid / 10.0);
        } else {
            tcp->setGainMode(false);
            std::fprintf(stderr, "gain: tuner AGC (gain steps unknown)\n");
        }
        src = std::move(tcp);
#else
        std::fprintf(stderr, "error: --rtltcp is not available in this build (POSIX only)\n");
        return 2;
#endif
    } else {
        auto fileSrc = std::make_unique<iq::FileSource>(file,
            format == "s8" ? iq::FileSource::Format::S8 : iq::FileSource::Format::U8, realtime, loop);
        if (!fileSrc->ok()) { std::fprintf(stderr, "cannot open %s\n", file.c_str()); return 1; }
        src = std::move(fileSrc);
    }

    dab::Engine engine(cli);
    engine.open(std::move(src), !live && !realtime);   // a live source drops samples instead of waiting

    auto fileStopped = [&] { return pastTimeout() || cli.ended || g_interrupted.load(); };
    auto liveStopped = [&] { return pastTimeout() || cli.ended || g_interrupted.load() || engine.inputEnded(); };
    std::function<bool()> stopped = [&] { return live ? liveStopped() : fileStopped(); };

    std::string tunedChannel;
    if (live) {
        if (scan) {
            std::vector<dab::Channel> foundChannels;
            std::printf("Scanning Band III (%d ms per channel)...\n", dwellMs);
            std::fflush(stdout);
            engine.scan(dwellMs,
                        [&](const dab::Channel &c, const std::string &label) {
                            std::printf("found %s (%d Hz): \"%s\"\n", c.name.c_str(), c.hz, label.c_str());
                            std::fflush(stdout);
                            foundChannels.push_back(c);
                        },
                        [&] { return liveStopped(); });
            if (foundChannels.empty()) {
                std::fprintf(stderr, "no ensemble found (antenna? gain with --gain-db? server on the air?)\n");
                return 1;
            }
            if (scanOnly) {
                std::printf("Scan done: %zu ensemble(s) found. Re-run with --channel <name> (or without\n"
                            "--scan-only) to listen.\n", foundChannels.size());
                return 0;
            }
            tunedChannel = channel.empty() ? foundChannels[0].name : channel;
        } else {
            tunedChannel = channel;
        }
        if (!engine.tune(tunedChannel)) {
            std::fprintf(stderr, "error: unknown channel \"%s\" (Band III: 5A..13F)\n", tunedChannel.c_str());
            return 2;
        }
        std::fprintf(stderr, "tuned to %s\n", tunedChannel.c_str());
    } else {
        engine.start();
    }

    engine.waitForEnsemble(stopped);
    auto list = engine.services();
    if (list.empty()) {
        std::fprintf(stderr, "no ensemble found%s\n",
                     live ? " (no sync on this channel? try --scan, or --gain-db/--agc)" : "");
        return 1;
    }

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
    if (!live && !realtime) {
        // Read as fast as the decoder goes, the recording is mostly used up while the ensemble
        // list settles (welle.io waits for it in wall-clock time). Play it again from the start
        // and tune the service as soon as the FIC places it: a few frames after sync.
        auto again = std::make_unique<iq::FileSource>(file,
            format == "s8" ? iq::FileSource::Format::S8 : iq::FileSource::Format::U8, false, loop);
        cli.ended = false;
        engine.open(std::move(again), true);
        engine.start();
        if (!engine.waitForService(sid, fileStopped)) { std::fprintf(stderr, "service lost\n"); return 1; }
    } else if (live) {
        if (!engine.waitForService(sid, liveStopped)) { std::fprintf(stderr, "service lost\n"); return 1; }
    }
    if (!engine.play(sid)) { std::fprintf(stderr, "play failed\n"); return 1; }

    while (!stopped()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const bool sourceEnded = engine.inputEnded();   // before close() takes the input away
    engine.close();
#if OPENDIAL_DAB_HAVE_TCP
    cli.closePlayer();
#endif
    cli.wav.close();

    double secs = cli.rate ? double(cli.audioSamples) / cli.rate : 0;
    std::printf("Done in %.1f s: %.1f s of audio (%s, %d Hz), %d slides, SNR %.1f dB, "
                "frame errors %d, AAC errors %d, RS corrected %d, RS uncorrectable %d\n",
                elapsed(), secs, cli.mode.c_str(), cli.rate, int(cli.slides), cli.snr,
                int(cli.frameErrors), int(cli.aacErrors), int(cli.rsCorrected), int(cli.rsUncorrected));
    if (live && sourceEnded) std::printf("rtl_tcp connection ended.\n");
    return cli.audioSamples > 0 ? 0 : 1;
}
