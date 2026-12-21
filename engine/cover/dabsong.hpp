// Which song is on, from DAB's text, and whether a slide is the song's own picture: the DAB half
// of cover art online (coverart.hpp has the lookup and the cache). Not thread-safe: the apps keep
// one of each per receiver, under the lock that guards their DLS and slide.
//
// The song:
//   * DL Plus first. When the station tags the DLS (ITEM.ARTIST / ITEM.TITLE), that is the song;
//     "item running" off means no song (news, talk, ads). Once a service has sent DL Plus, its
//     plain text is never guessed at again (it may be a promo between tags).
//   * Otherwise the DLS text: "Artist - Title" (also en/em dash) or "Title by Artist", after
//     dropping "Now playing:" and the like. Text with a web address, an e-mail address or a phone
//     number, or longer than 100 characters, is not a song. A plain-text song waits 2 s before it
//     counts (the DL Plus tags for the same label may follow it), and lasts through promo lines
//     until another song comes, or 8 minutes pass without its text coming again.
//
// The slide rule (the station's picture always wins when it is the song's own):
//   A slide counts as the song's picture only if
//     - it first arrived while the current song was on,
//     - it was never seen during another song or between songs, and
//     - it is not the first slide heard after tuning in (that one may be the station's logo, and
//       there is no way to tell yet).
//   Anything else (the logo or an ad the station repeats) leaves room for the online cover.
//   Slides and covers the listener blocked are never shown.
#pragma once
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <unordered_map>

namespace dabsong {

struct Song {
    std::string artist, title;
    bool operator==(const Song &o) const { return artist == o.artist && title == o.title; }
    bool operator!=(const Song &o) const { return !(*this == o); }
};

// Plain-text rules for one DLS: false when it doesn't look like "artist - title".
bool parseDls(const std::string &dls, Song &out);

class Tracker {
public:
    void reset();                        // another service (or nothing) tuned
    // Each returns true when the current song changed (to another song or to none).
    bool onDls(const std::string &text, long long nowMs);
    bool onDlPlus(const std::string &artist, const std::string &title, bool running, long long nowMs);
    bool tick(long long nowMs);          // call a few times a second: the 2 s wait, the 8 min expiry
    bool hasSong() const { return has_; }
    const Song &song() const { return song_; }
    int serial() const { return serial_; }   // goes up at every change
    bool dlPlus() const { return dlPlus_; }
private:
    bool set(bool has, const Song &s);
    bool has_ = false;
    Song song_;
    int serial_ = 0;
    bool dlPlus_ = false;
    bool pending_ = false;
    Song pendingSong_;
    long long pendingAt_ = 0;
    long long lastSeenMs_ = 0;           // when the plain-text song's line last came
};

class SlideJudge {
public:
    void reset();
    // Every slide as it arrives, with the song state at that moment.
    void onSlide(const std::string &data, int songSerial, bool hasSong);
    bool isSongArt(const std::string &data, int songSerial, bool hasSong) const;
private:
    struct Seen { int serial; bool elsewhere; };
    std::unordered_map<uint64_t, Seen> seen_;
    std::deque<uint64_t> order_;
    uint64_t firstSlide_ = 0;
    bool haveFirst_ = false;
};

// Pictures the listener blocked (a wrong cover, an ad slide), by content, kept in a file.
class BlockList {
public:
    void load(const std::string &fileUtf8);
    bool isBlocked(const std::string &data) const;
    void block(const std::string &data);
    void clear();
    int count() const { return (int)hashes_.size(); }
private:
    void save() const;
    std::string file_;
    std::set<uint64_t> hashes_;
    std::deque<uint64_t> order_;
};

uint64_t hashBytes(const std::string &data);   // FNV-1a 64

// What to show. slide: the latest slide ("" = none). cover: the online cover for the song (""
// = none yet; ask coverart::picture() only when wantCover() says so).
enum class Shown { None, Slide, Cover };
// The same, for apps that keep the tracker and judge on another thread and pass on what they said.
bool wantCover(bool coverOn, bool hasSong, bool slideIsSongArt, const BlockList &b, const std::string &slide);
Shown choose(bool coverOn, bool hasSong, bool slideIsSongArt, const BlockList &b, const std::string &slide,
             const std::string &cover);
bool wantCover(bool coverOn, const Tracker &t, const SlideJudge &j, const BlockList &b, const std::string &slide);
Shown choose(bool coverOn, const Tracker &t, const SlideJudge &j, const BlockList &b, const std::string &slide,
             const std::string &cover);

}  // namespace dabsong
