// See dabsong.hpp.
#include "dabsong.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <vector>

namespace dabsong {

namespace {
const long long PLAIN_WAIT_MS = 2000;
const long long PLAIN_EXPIRE_MS = 8 * 60 * 1000;
const size_t SEEN_MAX = 300;
const size_t BLOCK_MAX = 500;

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

// "Now playing:" and friends at the start
const std::regex &prefixes() {
    static const std::regex re(
        "^\\s*(now\\s+playing|now\\s+on\\s+air|on\\s+air\\s+now|on\\s+air|currently\\s+playing|playing\\s+now|"
        "playing|now|np|you'?re\\s+listening\\s+to|listening\\s+to)\\s*[:\\-\xE2\x80\x93\xE2\x80\x94|>]*\\s*",
        std::regex::icase);
    return re;
}
const std::regex &notASong() {
    static const std::regex re(
        "(https?://|www\\.|\\.(com|net|org|co\\.uk|uk|de|fr|nl|ie|au|eu|fm|radio)\\b|@|"
        "\\d[\\d \\-()./]{5,}\\d)",                         // a phone number (7+ digits with separators)
        std::regex::icase);
    return re;
}
bool plausible(const std::string &s) {
    if (s.empty() || s.size() > 80) return false;
    bool letter = false;
    for (unsigned char c : s)
        if (std::isalpha(c) || c >= 0x80) { letter = true; break; }
    return letter;
}
}  // namespace

bool parseDls(const std::string &dlsIn, Song &out) {
    std::string s = trim(dlsIn);
    if (s.empty() || s.size() > 100) return false;
    if (std::regex_search(s, notASong())) return false;
    s = trim(std::regex_replace(s, prefixes(), "", std::regex_constants::format_first_only));
    // strip a leading music note (U+266A / U+266B)
    while (s.size() >= 3 && (unsigned char)s[0] == 0xE2 && (unsigned char)s[1] == 0x99 &&
           ((unsigned char)s[2] == 0xAA || (unsigned char)s[2] == 0xAB))
        s = trim(s.substr(3));

    static const char *dashes[] = {" - ", " \xE2\x80\x93 ", " \xE2\x80\x94 "};
    for (const char *d : dashes) {
        size_t p = s.find(d);
        if (p == std::string::npos) continue;
        std::string a = trim(s.substr(0, p)), t = trim(s.substr(p + std::string(d).size()));
        if (!plausible(a) || !plausible(t)) return false;
        out = {a, t};
        return true;
    }
    // "Title by Artist" (the last " by ")
    std::string low = s;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    size_t p = low.rfind(" by ");
    if (p != std::string::npos) {
        std::string t = trim(s.substr(0, p)), a = trim(s.substr(p + 4));
        if (plausible(a) && plausible(t)) { out = {a, t}; return true; }
    }
    return false;
}

// ------------------------------------------------------------------ Tracker

void Tracker::reset() { *this = Tracker(); }

bool Tracker::set(bool has, const Song &s) {
    if (has == has_ && (!has || s == song_)) return false;
    has_ = has;
    song_ = has ? s : Song();
    serial_++;
    return true;
}

bool Tracker::onDls(const std::string &text, long long nowMs) {
    if (dlPlus_) return false;              // the tags say it all
    Song s;
    if (!parseDls(text, s)) return false;   // a promo: the song (if any) stays
    if (has_ && s == song_) { lastSeenMs_ = nowMs; pending_ = false; return false; }
    if (!pending_ || pendingSong_ != s) { pending_ = true; pendingSong_ = s; pendingAt_ = nowMs; }
    return false;
}

bool Tracker::onDlPlus(const std::string &artist, const std::string &title, bool running, long long nowMs) {
    dlPlus_ = true;
    pending_ = false;
    lastSeenMs_ = nowMs;
    bool has = running && !trim(artist).empty() && !trim(title).empty();
    return set(has, Song{trim(artist), trim(title)});
}

bool Tracker::tick(long long nowMs) {
    if (dlPlus_) return false;
    if (pending_ && nowMs - pendingAt_ >= PLAIN_WAIT_MS) {
        pending_ = false;
        lastSeenMs_ = nowMs;
        return set(true, pendingSong_);
    }
    if (has_ && nowMs - lastSeenMs_ > PLAIN_EXPIRE_MS) return set(false, Song());
    return false;
}

// ------------------------------------------------------------------ SlideJudge

void SlideJudge::reset() { *this = SlideJudge(); }

void SlideJudge::onSlide(const std::string &data, int serial, bool hasSong) {
    if (data.empty()) return;
    uint64_t h = hashBytes(data);
    if (!haveFirst_) { haveFirst_ = true; firstSlide_ = h; }
    auto it = seen_.find(h);
    if (it == seen_.end()) {
        seen_[h] = Seen{serial, !hasSong};
        order_.push_back(h);
        if (order_.size() > SEEN_MAX) { seen_.erase(order_.front()); order_.pop_front(); }
    } else if (it->second.serial != serial || !hasSong) {
        it->second.elsewhere = true;
    }
}

bool SlideJudge::isSongArt(const std::string &data, int serial, bool hasSong) const {
    if (data.empty() || !hasSong) return false;
    uint64_t h = hashBytes(data);
    if (haveFirst_ && h == firstSlide_) return false;
    auto it = seen_.find(h);
    return it != seen_.end() && it->second.serial == serial && !it->second.elsewhere;
}

// ------------------------------------------------------------------ BlockList

uint64_t hashBytes(const std::string &data) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : data) { h ^= c; h *= 1099511628211ULL; }
    return h;
}

void BlockList::load(const std::string &file) {
    file_ = file;
    hashes_.clear();
    order_.clear();
#ifdef _WIN32
    // the path is UTF-8; MinGW's ifstream takes a wide path through std::filesystem
    std::ifstream f(std::filesystem::u8path(file));
#else
    std::ifstream f(file);
#endif
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.size() != 16) continue;
        uint64_t h = std::strtoull(line.c_str(), nullptr, 16);
        if (hashes_.insert(h).second) order_.push_back(h);
    }
}

bool BlockList::isBlocked(const std::string &data) const { return !data.empty() && hashes_.count(hashBytes(data)); }

void BlockList::block(const std::string &data) {
    if (data.empty()) return;
    uint64_t h = hashBytes(data);
    if (!hashes_.insert(h).second) return;
    order_.push_back(h);
    while (order_.size() > BLOCK_MAX) { hashes_.erase(order_.front()); order_.pop_front(); }
    save();
}

void BlockList::clear() {
    hashes_.clear();
    order_.clear();
    save();
}

void BlockList::save() const {
    if (file_.empty()) return;
#ifdef _WIN32
    std::ofstream f(std::filesystem::u8path(file_), std::ios::trunc);
#else
    std::ofstream f(file_, std::ios::trunc);
#endif
    char buf[24];
    for (uint64_t h : order_) {
        std::snprintf(buf, sizeof buf, "%016llx\n", (unsigned long long)h);
        f << buf;
    }
}

// ------------------------------------------------------------------ the choice

bool wantCover(bool coverOn, bool hasSong, bool slideIsSongArt, const BlockList &b, const std::string &slide) {
    if (!coverOn || !hasSong) return false;
    bool slideOk = !slide.empty() && !b.isBlocked(slide);
    return !(slideOk && slideIsSongArt);
}

Shown choose(bool coverOn, bool hasSong, bool slideIsSongArt, const BlockList &b, const std::string &slide,
             const std::string &cover) {
    bool slideOk = !slide.empty() && !b.isBlocked(slide);
    if (wantCover(coverOn, hasSong, slideIsSongArt, b, slide) && !cover.empty() && !b.isBlocked(cover)) return Shown::Cover;
    return slideOk ? Shown::Slide : Shown::None;
}

bool wantCover(bool coverOn, const Tracker &t, const SlideJudge &j, const BlockList &b, const std::string &slide) {
    return wantCover(coverOn, t.hasSong(), j.isSongArt(slide, t.serial(), t.hasSong()), b, slide);
}

Shown choose(bool coverOn, const Tracker &t, const SlideJudge &j, const BlockList &b, const std::string &slide,
             const std::string &cover) {
    return choose(coverOn, t.hasSong(), j.isSongArt(slide, t.serial(), t.hasSong()), b, slide, cover);
}

}  // namespace dabsong
