#include "store.hpp"
#include "util.hpp"
#include <atomic>
#include <cstdlib>

static std::wstring settingsPath() { return roamingDir() + L"\\settings.txt"; }

// One "key=value" per line; a favorite "preset=channel<TAB>sid<TAB>label<TAB>short",
// a found channel "found=channel<TAB>label".
void Settings::load() {
    std::string text;
    if (!readFile(settingsPath(), text)) return;
    found.clear();
    presets.clear();
    for (const std::string &raw : split(text, '\n')) {
        std::string line = raw;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        int n = atoi(v.c_str());
        if (k == "channel") channel = v;
        else if (k == "volume") volume = n;
        else if (k == "gainIndex") gainIndex = n;
        else if (k == "agc") agc = n != 0;
        else if (k == "device") device = n;
        else if (k == "detailsOpen") detailsOpen = n != 0;
        else if (k == "lastFile") lastFile = widen(v);
        else if (k == "winX") winX = n;
        else if (k == "winY") winY = n;
        else if (k == "winW") winW = n;
        else if (k == "winH") winH = n;
        else if (k == "winMax") winMax = n != 0;
        else if (k == "coverArt") coverArt = n != 0;
        else if (k == "coverArtMb") coverArtMb = n > 0 ? n : 50;
        else if (k == "coverArtDays") coverArtDays = n > 0 ? n : 30;
        else if (k == "found") {
            auto p = split(v, '\t');
            found.push_back({p[0], p.size() > 1 ? p[1] : ""});
        } else if (k == "preset") {
            auto p = split(v, '\t');
            if (p.size() < 4) continue;
            Preset pr;
            pr.channel = p[0];
            pr.sid = (unsigned)strtoul(p[1].c_str(), nullptr, 10);
            pr.label = p[2];
            pr.shortLabel = p[3];
            presets.push_back(pr);
        }
    }
}

void Settings::save() const {
    std::string s;
    s += "channel=" + channel + "\n";
    s += fmt("volume=%d\ngainIndex=%d\nagc=%d\ndevice=%d\ndetailsOpen=%d\n", volume, gainIndex, agc ? 1 : 0, device,
             detailsOpen ? 1 : 0);
    s += "lastFile=" + narrow(lastFile) + "\n";
    s += fmt("winX=%d\nwinY=%d\nwinW=%d\nwinH=%d\nwinMax=%d\n", winX, winY, winW, winH, winMax ? 1 : 0);
    s += fmt("coverArt=%d\ncoverArtMb=%d\ncoverArtDays=%d\n", coverArt ? 1 : 0, coverArtMb, coverArtDays);
    for (auto &f : found) s += "found=" + f.first + "\t" + f.second + "\n";
    for (auto &p : presets) s += fmt("preset=%s\t%u\t%s\t%s\n", p.channel.c_str(), p.sid, p.label.c_str(), p.shortLabel.c_str());
    writeFile(settingsPath(), s);
}

bool Settings::isFound(const std::string &ch) const {
    for (auto &f : found) if (f.first == ch) return true;
    return false;
}
std::string Settings::foundLabel(const std::string &ch) const {
    for (auto &f : found) if (f.first == ch) return f.second;
    return "";
}

namespace slides {
static std::atomic<int> g_version{0};
static std::wstring path(const std::string &channel, unsigned sid) {
    return localDir() + L"\\slides\\" + widen(channel.empty() ? "IQ" : channel) + widen(fmt("_%u.img", sid));
}
std::string load(const std::string &channel, unsigned sid) {
    std::string b;
    readFile(path(channel, sid), b);
    return b;
}
void save(const std::string &channel, unsigned sid, const std::string &bytes) {
    makeDirs(localDir() + L"\\slides");
    if (writeFile(path(channel, sid), bytes)) g_version++;
}
int version() { return g_version; }
}
