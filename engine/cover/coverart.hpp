// Cover art online (off by default): when a station sends no slide of the song itself (none, or
// only its logo or ads), the cover is looked up by artist + title and kept in a cache folder.
// Ported from OpenDial (HD Radio), whose Windows/Linux/Android versions have the same feature;
// shared here by OpenDial-DAB for Windows and Linux (only httpGet() differs: WinHTTP in
// http_win.cpp, libcurl in http_curl.cpp). The Android app has the Kotlin twin.
#pragma once
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

// ------------------------------------------------------------------ the metadata, cleaned
namespace covertext {
struct Query {
    std::string artist, title;
    std::string key() const;              // names the song in the cache: loose(artist) "|" loose(title)
};
// false when the two can't name a song (empty, "Advertisement", the station's name twice...)
bool clean(const std::string &artist, const std::string &title, Query &out);
std::string cleanArtist(const std::string &artist);
std::string cleanTitle(const std::string &title);
std::string tidy(const std::string &s);   // HTML leftovers, curly quotes, spaces
std::string fixCaps(const std::string &s);   // "LEAVE THE DOOR OPEN" -> "Leave The Door Open"
std::string loose(const std::string &s);  // for comparing: lowercase, no accents/punctuation, & = and, no "the "
bool sameTitle(const std::string &wanted, const std::string &found);
bool sameArtist(const std::string &wanted, const std::string &found);
}  // namespace covertext

// ------------------------------------------------------------------ a small JSON reader
namespace json {
struct Value {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;
    const Value &operator[](const char *key) const;      // a Null value when missing
    const Value &operator[](size_t i) const;
    size_t size() const { return type == Array ? arr.size() : 0; }
    std::string s() const { return type == String ? str : std::string(); }
    int i() const { return type == Number ? (int)num : 0; }
};
bool parse(const std::string &text, Value &out);
}  // namespace json

// ------------------------------------------------------------------ HTTP (one per platform)
struct HttpResult {
    int code = -1;                        // -1 = no answer (no network, timeout)
    std::string body;
    std::string location;                 // the Location header of a redirect
};
// A blocking GET with short timeouts that follows NO redirects; at most [limit] bytes of body
// (more: code = -1). Implemented in http_win.cpp (WinHTTP) and linux/src/http_curl.cpp (libcurl).
void httpGet(const std::string &url, const std::string &userAgent, size_t limit, HttpResult &out);

// ------------------------------------------------------------------ the catalogs
namespace coverlookup {
struct Found { std::string picture, source; };
// iTunes Search API first (600x600), then MusicBrainz + the Cover Art Archive. Blocks.
class Lookup {
public:
    explicit Lookup(std::string userAgent) : ua_(std::move(userAgent)) {}
    bool find(const covertext::Query &q, Found &out);
    bool itunes(const covertext::Query &q, Found &out);
    bool musicBrainz(const covertext::Query &q, Found &out);
    // true when a request failed (no network, timeout, server error) rather than finding
    // nothing: then "not found" isn't remembered and the song is asked again next time.
    bool failed = false;
private:
    bool get(const std::string &url, size_t limit, std::string &body, int redirects = 4);
    bool getPicture(const std::string &url, std::string &out);
    bool musicBrainzGet(const std::string &url, std::string &body);
    std::string ua_;
    int lastCode_ = -1;
};
std::string urlEncode(const std::string &s);
}  // namespace coverlookup

// ------------------------------------------------------------------ the cache folder
// One file per song, everything in its name:
//     <hash>.<found s>.<shown s>.<bytes>.img     a picture
//     <hash>.<found s>.<shown s>.0.miss          looked up, nothing found
// Showing a picture renames it (new "shown" time), so trimming to the size limit drops the ones
// shown least recently; the age limit counts from "found", so old pictures get looked up again.
namespace covercache {
const long long MB = 1024LL * 1024;
const long long DAY_S = 24LL * 3600;
const long long MISS_MAX_AGE_S = 7 * DAY_S;  // "not found" is asked again after a week at most
struct Entry {
    std::string name;
    long long bytes = 0, foundS = 0, shownS = 0;
    bool miss = false;
};
bool parseName(const std::string &name, std::string &hash, Entry &out);
// Which names to delete: too old (misses: older than a week too), then least recently shown
// until the rest fits in maxBytes. Pure, for the unit tests.
std::set<std::string> plan(const std::vector<Entry> &entries, long long maxBytes, long long maxAgeS, long long nowS);
std::string hashKey(const std::string &key);

class Cache {
public:
    explicit Cache(std::string dirUtf8) : dir_(std::move(dirUtf8)) {}
    enum Hit { None, Picture, Miss };
    Hit get(const std::string &key, long long maxAgeS, long long nowS, std::string &picture);
    void put(const std::string &key, const std::string *picture, long long nowS);
    void trim(long long maxBytes, long long maxAgeS, long long nowS);
    long long sizeBytes();
    int count();                          // pictures (not "not found" marks)
    void clear();
private:
    std::vector<std::string> names();
    std::string dir_;
};
}  // namespace covercache

// ------------------------------------------------------------------ the app's part
namespace coverart {
// Where the pictures go (UTF-8 path; the app's data folder + "cover_art"). Call before configure().
void setCacheDir(const std::string &dirUtf8);
// Where the one-line reports go ("Artist / Title: iTunes, 88 KB, 578 ms"); default: nowhere.
void setLogger(void (*log)(const char *line));
// From the settings; call at start and after changes.
void configure(bool on, int cacheMb, int maxDays);
void setAppVersion(const std::string &version);   // for the User-Agent MusicBrainz asks for
bool enabled();
// The online cover for artist / title, or "" (off, not a song, not found, or still being looked
// up). Never waits: a song never looked up starts ONE lookup on the cover-art thread; when it
// finds something, version() goes up and the window asks again. Any thread.
std::string picture(const std::string &artist, const std::string &title);
int version();
std::pair<long long, int> usage();        // bytes, pictures
void clear();
void trimSoon();                          // after the limits changed
void shutdown();                          // stop the thread (at exit)
}  // namespace coverart
