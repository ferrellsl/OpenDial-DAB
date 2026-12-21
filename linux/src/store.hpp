// What the app keeps between runs: settings, favorites and the channels a scan found, in
// ~/.config/opendial-dab/settings.txt (the same format as the Windows app's); each service's last
// slide in ~/.local/share/opendial-dab/slides.
#pragma once
#include <string>
#include <utility>
#include <vector>

struct Preset {
    std::string channel;      // "12B"; "" = a recording
    unsigned sid = 0;
    std::string label, shortLabel;
};

struct Settings {
    std::string channel = "12B";
    std::vector<std::pair<std::string, std::string>> found;   // channel, ensemble label (Band III order)
    std::vector<Preset> presets;
    int volume = 100;                 // percent
    int gainIndex = -1;               // -1 = not set yet (about 2/3 of the steps)
    bool agc = false;
    int device = 0;                   // which RTL-SDR (index)
    bool detailsOpen = true;
    std::string lastFile;             // the last recording opened
    std::string tcpHost;              // the last rtl_tcp server ("host:port"), "" = none yet
    std::string lastSource = "usb";   // what Start radio opens: usb, tcp or file
    int winW = 1280, winH = 820;
    bool winMax = false;
    bool coverArt = false;            // look up missing cover art online (off by default)
    int coverArtMb = 50;              // cache size limit
    int coverArtDays = 30;            // keep a cover this long, then look it up again

    void load();
    void save() const;
    bool isFound(const std::string &ch) const;
    std::string foundLabel(const std::string &ch) const;
};

namespace slides {
std::string load(const std::string &channel, unsigned sid);
void save(const std::string &channel, unsigned sid, const std::string &bytes);
int version();                        // goes up when one is saved
}
