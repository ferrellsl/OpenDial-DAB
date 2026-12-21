// Cover art online: see coverart.hpp. Plain C++17 (std::filesystem for the cache folder).
#include "coverart.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <list>
#include <mutex>
#include <regex>
#include <thread>
#include <unordered_map>

#include <cstdarg>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {
std::atomic<void (*)(const char *)> g_logger{nullptr};
void clog(const char *f, ...) {
    void (*l)(const char *) = g_logger.load();
    if (!l) return;
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    l(buf);
}
std::string fmt(const char *f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}
std::vector<std::string> split(const std::string &s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    while (true) {
        size_t b = s.find(sep, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}
std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
bool startsWith(const std::string &s, const std::string &p) { return s.compare(0, p.size(), p) == 0; }
long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
long long wallMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}
fs::path upath(const std::string &utf8) {
#if defined(__cpp_char8_t)
    return fs::path(reinterpret_cast<const char8_t *>(utf8.c_str()));
#else
    return fs::u8path(utf8);
#endif
}
std::string unpath(const fs::path &p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
bool readFile(const fs::path &p, std::string &out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}
bool writeFile(const fs::path &p, const std::string &data) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), (std::streamsize)data.size());
    return (bool)f;
}
void removeFile(const fs::path &p) {
    std::error_code ec;
    fs::remove(p, ec);
}
bool renameFile(const fs::path &from, const fs::path &to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    return !ec;
}
}  // namespace
#define CLOG(...) clog(__VA_ARGS__)

// ================================================================== covertext

namespace covertext {

static const std::regex &versionWords() {
    static const std::regex re(
        "\\b(radio|edit|clean|explicit|dirty|remaster|remastered|version|mix|remix|live|acoustic|"
        "single|album|extended|instrumental|mono|stereo|demo|edition|deluxe|bonus|"
        "feat|ft|featuring|with|prod|original|re-?recorded|taylor'?s|from|soundtrack|anniversary|\\d{4})\\b",
        std::regex::icase);
    return re;
}
// a bracketed part at the end: "(...)" "[...]" "{...}"
static const std::regex TRAILING_BRACKETS("\\s*[(\\[{][^()\\[\\]{}]*[)\\]}]\\s*$");
// " - Radio Edit", " – 2011 Remaster" (en/em dashes in UTF-8) at the end
static const std::regex TRAILING_DASH("\\s+(-|\xE2\x80\x93|\xE2\x80\x94)\\s+(.+)$");
static const std::regex FEATURING("\\s*[(\\[]?\\s*\\b(feat\\.?|ft\\.?|featuring)\\s.*$", std::regex::icase);
static const std::regex NOT_A_SONG(
    "(advertisement|commercial|commercial break|station id|sweeper|promo|news|weather|traffic|"
    "unknown|untitled|n/?a|none|hd radio|now playing|stay tuned|be right back)",
    std::regex::icase);
static const std::regex BY("(.+?)\\s+by\\s+(.+)", std::regex::icase);

static void replaceAll(std::string &s, const std::string &a, const std::string &b) {
    for (size_t p = 0; (p = s.find(a, p)) != std::string::npos; p += b.size()) s.replace(p, a.size(), b);
}

std::string tidy(const std::string &in) {
    std::string s = in;
    replaceAll(s, "&amp;", "&");
    replaceAll(s, "&quot;", "\"");
    replaceAll(s, "&#39;", "'");
    replaceAll(s, "&apos;", "'");
    replaceAll(s, "\xE2\x80\x99", "'");   // ’
    replaceAll(s, "\xE2\x80\x98", "'");   // ‘
    replaceAll(s, "\xE2\x80\x9C", "\"");  // “
    replaceAll(s, "\xE2\x80\x9D", "\"");  // ”
    std::string out;
    bool space = false;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { space = true; continue; }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

static std::string trimEnd(std::string s, const char *chars) {
    while (true) {
        s = trim(s);
        if (!s.empty() && strchr(chars, s.back())) { s.pop_back(); continue; }
        // a trailing en/em dash
        if (s.size() >= 3 && (s.compare(s.size() - 3, 3, "\xE2\x80\x93") == 0 || s.compare(s.size() - 3, 3, "\xE2\x80\x94") == 0)) {
            s.resize(s.size() - 3);
            continue;
        }
        return s;
    }
}

// cuts "feat. X" and what follows, unless it is the whole name ("Ft. Lauderdale")
static std::string dropFeaturing(const std::string &s) {
    std::smatch m;
    if (std::regex_search(s, m, FEATURING) && m.position(0) > 0) return s.substr(0, (size_t)m.position(0));
    return s;
}

std::string cleanArtist(const std::string &artist) {
    std::string a = dropFeaturing(tidy(artist));
    a = std::regex_replace(a, TRAILING_BRACKETS, "");
    return trimEnd(a, ",&/-");
}

std::string cleanTitle(const std::string &title) {
    std::string t = tidy(title);
    while (true) {
        std::string before = t;
        std::smatch m;
        if (std::regex_search(t, m, TRAILING_BRACKETS)) {
            std::string inner = trim(m.str(0));
            inner = inner.size() >= 2 ? inner.substr(1, inner.size() - 2) : "";
            if (std::regex_search(inner, versionWords()) && m.position(0) > 0) t = t.substr(0, (size_t)m.position(0));
        }
        if (std::regex_search(t, m, TRAILING_DASH)) {
            if (std::regex_search(m.str(2), versionWords()) && m.position(0) > 0) t = t.substr(0, (size_t)m.position(0));
        }
        t = trim(dropFeaturing(t));
        if (t == before) break;
    }
    return trimEnd(t, "-,");
}

std::string fixCaps(const std::string &s) {
    bool anyLetter = false, anyLower = false;
    for (unsigned char c : s) {
        if (isalpha(c)) anyLetter = true;
        if (c >= 'a' && c <= 'z') anyLower = true;
    }
    if (!anyLetter || anyLower) return s;
    std::string out;
    bool start = true;
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') {
            out += start ? (char)c : (char)(c - 'A' + 'a');
            start = false;
        } else if (c >= 0x80 || isdigit(c)) {
            out += (char)c;                       // a UTF-8 byte or a digit: part of the word
            if (c < 0x80 || c >= 0xC0) start = false;
        } else {
            out += (char)c;
            start = c != '\'';                    // "DON'T" -> "Don't"
        }
    }
    return out;
}

// U+00C0..U+00FF and U+0100..U+017F without their accents ('*' = not a letter)
static const char LATIN1[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYTsaaaaaaaceeeeiiiidnooooo*ouuuuyty";
static const char LATIN_A[] =
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
static_assert(sizeof(LATIN1) - 1 == 64, "LATIN1 table");
static_assert(sizeof(LATIN_A) - 1 == 128, "LATIN_A table");

std::string loose(const std::string &in) {
    std::string words;                     // lowercase words, separated by single spaces
    bool gap = true;
    auto letter = [&](const std::string &x) { words += x; gap = false; };
    auto sep = [&]() { if (!gap) words += ' '; gap = true; };
    for (size_t i = 0; i < in.size();) {
        unsigned char c = (unsigned char)in[i];
        unsigned cp = c;
        size_t n = 1;
        if (c >= 0xF0 && i + 3 < in.size()) { cp = ((c & 7u) << 18) | ((in[i + 1] & 0x3Fu) << 12) | ((in[i + 2] & 0x3Fu) << 6) | (in[i + 3] & 0x3Fu); n = 4; }
        else if (c >= 0xE0 && i + 2 < in.size()) { cp = ((c & 15u) << 12) | ((in[i + 1] & 0x3Fu) << 6) | (in[i + 2] & 0x3Fu); n = 3; }
        else if (c >= 0xC0 && i + 1 < in.size()) { cp = ((c & 31u) << 6) | (in[i + 1] & 0x3Fu); n = 2; }
        std::string raw = in.substr(i, n);
        i += n;
        if (cp < 0x80) {
            if (isalnum((int)cp)) letter(std::string(1, (char)tolower((int)cp)));
            else if (cp == '&') { sep(); letter("and"); sep(); }
            else if (cp == '\'') {}                // "don't" = "dont"
            else sep();
        } else if (cp >= 0xC0 && cp <= 0xFF) {
            char m = LATIN1[cp - 0xC0];
            if (m == '*') sep(); else letter(std::string(1, (char)tolower(m)));
        } else if (cp >= 0x100 && cp <= 0x17F) {
            letter(std::string(1, (char)tolower(LATIN_A[cp - 0x100])));
        } else if ((cp >= 0x80 && cp < 0xC0) || (cp >= 0x2000 && cp <= 0x206F) || (cp >= 0x300 && cp <= 0x36F)) {
            if (cp < 0x300 || cp > 0x36F) sep();   // punctuation; combining accents just vanish
        } else {
            letter(raw);                           // other scripts: kept as they are
        }
    }
    std::string w = trim(words);
    if (startsWith(w, "the ")) w = w.substr(4);
    w.erase(std::remove(w.begin(), w.end(), ' '), w.end());
    return w;
}

std::string Query::key() const { return loose(artist) + "|" + loose(title); }

bool clean(const std::string &artist, const std::string &title, Query &out) {
    std::string a = tidy(artist), t = tidy(title);
    if (a.empty()) {
        std::smatch m;
        if (std::regex_match(t, m, BY)) {
            std::string tt = m.str(1), aa = m.str(2);
            t = tt;
            a = aa;
        }
    }
    a = cleanArtist(a);
    t = cleanTitle(t);
    if (a.empty() || t.empty()) return false;
    if (std::regex_match(t, NOT_A_SONG) || std::regex_match(a, NOT_A_SONG)) return false;
    if (loose(a) == loose(t)) return false;
    out.artist = fixCaps(a);
    out.title = fixCaps(t);
    return true;
}

bool sameTitle(const std::string &wanted, const std::string &found) {
    std::string w = loose(cleanTitle(wanted)), f = loose(cleanTitle(found));
    if (w.empty() || f.empty()) return false;
    return w == f || (w.size() >= 6 && startsWith(f, w)) || (f.size() >= 6 && startsWith(w, f));
}

bool sameArtist(const std::string &wanted, const std::string &found) {
    std::string w = loose(cleanArtist(wanted)), f = loose(cleanArtist(found));
    if (w.empty() || f.empty()) return false;
    return w == f || (w.size() >= 4 && f.find(w) != std::string::npos) || (f.size() >= 4 && w.find(f) != std::string::npos);
}

}  // namespace covertext

// ================================================================== json

namespace json {

static const Value NONE;

const Value &Value::operator[](const char *key) const {
    if (type == Object) for (const auto &kv : obj) if (kv.first == key) return kv.second;
    return NONE;
}
const Value &Value::operator[](size_t i) const { return type == Array && i < arr.size() ? arr[i] : NONE; }

namespace {
struct Parser {
    const std::string &t;
    size_t p = 0;
    int depth = 0;
    explicit Parser(const std::string &text) : t(text) {}
    void ws() { while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\n' || t[p] == '\r')) p++; }
    static void utf8(std::string &o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }
    bool hex4(unsigned &v) {
        if (p + 4 > t.size()) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = t[p++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool str(std::string &o) {
        if (p >= t.size() || t[p] != '"') return false;
        p++;
        while (p < t.size()) {
            char c = t[p++];
            if (c == '"') return true;
            if (c != '\\') { o += c; continue; }
            if (p >= t.size()) return false;
            char e = t[p++];
            switch (e) {
            case 'n': o += '\n'; break;
            case 't': o += '\t'; break;
            case 'r': o += '\r'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'u': {
                unsigned cp;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && p + 1 < t.size() && t[p] == '\\' && t[p + 1] == 'u') {
                    p += 2;
                    unsigned lo;
                    if (!hex4(lo)) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(o, cp);
                break;
            }
            default: o += e;
            }
        }
        return false;
    }
    bool value(Value &v) {
        if (++depth > 64) return false;
        ws();
        if (p >= t.size()) return false;
        char c = t[p];
        bool ok = true;
        if (c == '{') {
            v.type = Value::Object;
            p++;
            ws();
            if (p < t.size() && t[p] == '}') p++;
            else while (true) {
                ws();
                std::string k;
                if (!str(k)) { ok = false; break; }
                ws();
                if (p >= t.size() || t[p] != ':') { ok = false; break; }
                p++;
                v.obj.emplace_back(std::move(k), Value());
                if (!value(v.obj.back().second)) { ok = false; break; }
                ws();
                if (p < t.size() && t[p] == ',') { p++; continue; }
                if (p < t.size() && t[p] == '}') { p++; break; }
                ok = false;
                break;
            }
        } else if (c == '[') {
            v.type = Value::Array;
            p++;
            ws();
            if (p < t.size() && t[p] == ']') p++;
            else while (true) {
                v.arr.emplace_back();
                if (!value(v.arr.back())) { ok = false; break; }
                ws();
                if (p < t.size() && t[p] == ',') { p++; continue; }
                if (p < t.size() && t[p] == ']') { p++; break; }
                ok = false;
                break;
            }
        } else if (c == '"') {
            v.type = Value::String;
            ok = str(v.str);
        } else if (t.compare(p, 4, "true") == 0) { v.type = Value::Bool; v.b = true; p += 4; }
        else if (t.compare(p, 5, "false") == 0) { v.type = Value::Bool; p += 5; }
        else if (t.compare(p, 4, "null") == 0) { p += 4; }
        else {
            const char *s = t.c_str() + p;
            char *end = nullptr;
            v.num = strtod(s, &end);
            if (end == s) ok = false;
            else { v.type = Value::Number; p += (size_t)(end - s); }
        }
        depth--;
        return ok;
    }
};
}  // namespace

bool parse(const std::string &text, Value &out) {
    out = Value();
    Parser ps(text);
    return ps.value(out);
}

}  // namespace json

// ================================================================== coverlookup

namespace coverlookup {

static const size_t MAX_JSON = 512 * 1024;
static const size_t MAX_PICTURE = 3 * 1024 * 1024;
static const long long MB_GAP_MS = 1100;               // MusicBrainz: 1 request a second, with room
static const int MAX_COVER_TRIES = 3;
static std::mutex g_mbMutex;
static long long g_lastMbMs = 0;

static const std::regex &poorAlbum() {
    static const std::regex re("karaoke|tribute|made famous|in the style of|cover version|workout|lullaby|8-bit", std::regex::icase);
    return re;
}
static bool contains(const std::string &s, const char *what) {
    std::string a = s, b = what;
    std::transform(a.begin(), a.end(), a.begin(), ::tolower);
    std::transform(b.begin(), b.end(), b.begin(), ::tolower);
    return a.find(b) != std::string::npos;
}

std::string urlEncode(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else o += fmt("%%%02X", c);
    }
    return o;
}

// the absolute address a redirect points to
static std::string resolve(const std::string &base, const std::string &loc) {
    if (startsWith(loc, "https://") || startsWith(loc, "http://")) return loc;
    size_t scheme = base.find("://");
    if (scheme == std::string::npos) return loc;
    size_t hostEnd = base.find('/', scheme + 3);
    std::string origin = hostEnd == std::string::npos ? base : base.substr(0, hostEnd);
    if (startsWith(loc, "/")) return origin + loc;
    size_t slash = base.rfind('/');
    return base.substr(0, slash + 1) + loc;
}

bool Lookup::get(const std::string &url, size_t limit, std::string &body, int redirects) {
    HttpResult r;
    httpGet(url, ua_, limit, r);
    lastCode_ = r.code;
    if (r.code >= 300 && r.code < 400 && redirects > 0 && !r.location.empty()) {
        std::string next = resolve(url, r.location);
        if (!startsWith(next, "https://")) return false;
        return get(next, limit, body, redirects - 1);
    }
    if (r.code != 200) {
        if (r.code != 404) failed = true;      // 404 = the archive has no such cover
        return false;
    }
    body.swap(r.body);
    return true;
}

bool Lookup::getPicture(const std::string &url, std::string &out) {
    std::string b;
    if (!get(url, MAX_PICTURE, b)) return false;
    bool jpeg = b.size() > 3 && (unsigned char)b[0] == 0xFF && (unsigned char)b[1] == 0xD8;
    bool png = b.size() > 8 && (unsigned char)b[0] == 0x89 && b[1] == 'P' && b[2] == 'N';
    if (!jpeg && !png) return false;
    out.swap(b);
    return true;
}

bool Lookup::itunes(const covertext::Query &q, Found &out) {
    std::string text;
    if (!get("https://itunes.apple.com/search?term=" + urlEncode(q.artist + " " + q.title) + "&media=music&entity=song&limit=15",
             MAX_JSON, text))
        return false;
    json::Value root;
    if (!json::parse(text, root)) return false;
    const json::Value &results = root["results"];
    const json::Value *best = nullptr;
    int bestScore = -1;
    for (size_t i = 0; i < results.size(); i++) {
        const json::Value &r = results[i];
        std::string artist = r["artistName"].s(), title = r["trackName"].s(), art = r["artworkUrl100"].s();
        if (art.empty() || !covertext::sameArtist(q.artist, artist) || !covertext::sameTitle(q.title, title)) continue;
        int score = 10;
        if (covertext::loose(artist) == covertext::loose(q.artist)) score += 4;
        if (covertext::loose(covertext::cleanTitle(title)) == covertext::loose(q.title)) score += 4;
        std::string album = r["collectionName"].s();
        if (std::regex_search(album, poorAlbum())) score -= 8;
        if (contains(album, "Greatest Hits") || contains(album, "Best of")) score -= 1;
        if (contains(r["collectionArtistName"].s(), "Various")) score -= 2;
        if (score > bestScore) { best = &r; bestScore = score; }
    }
    if (!best) return false;
    std::string url100 = (*best)["artworkUrl100"].s();
    // ".../source/100x100bb.jpg" -> ".../source/600x600bb.jpg"
    static const std::regex size("/\\d+x\\d+bb\\.");
    std::string url600 = std::regex_replace(url100, size, "/600x600bb.");
    if (!getPicture(url600, out.picture) && !getPicture(url100, out.picture)) return false;
    out.source = "iTunes";
    return true;
}

bool Lookup::musicBrainzGet(const std::string &url, std::string &body) {
    std::lock_guard<std::mutex> lock(g_mbMutex);
    long long wait = g_lastMbMs + MB_GAP_MS - nowMs();
    if (wait > 0) std::this_thread::sleep_for(std::chrono::milliseconds(wait));
    bool ok = get(url, MAX_JSON, body);
    if (!ok && lastCode_ == 503) {
        // "busy" (their global limit, Retry-After: 1): one more try, a little later
        std::this_thread::sleep_for(std::chrono::milliseconds(2 * MB_GAP_MS));
        ok = get(url, MAX_JSON, body);
        if (ok) failed = false;
    }
    g_lastMbMs = nowMs();
    return ok;
}

static std::string lucene(std::string s) {
    for (char &c : s) if (c == '"' || c == '\\') c = ' ';
    return s;
}

bool Lookup::musicBrainz(const covertext::Query &q, Found &out) {
    std::string text;
    std::string query = "recording:\"" + lucene(q.title) + "\" AND artist:\"" + lucene(q.artist) + "\"";
    if (!musicBrainzGet("https://musicbrainz.org/ws/2/recording/?query=" + urlEncode(query) + "&fmt=json&limit=10", text))
        return false;
    json::Value root;
    if (!json::parse(text, root)) return false;
    const json::Value &recs = root["recordings"];
    std::map<std::string, int> score;      // release group -> best score
    for (size_t i = 0; i < recs.size(); i++) {
        const json::Value &rec = recs[i];
        if (rec["score"].i() < 80) continue;
        if (!covertext::sameTitle(q.title, rec["title"].s())) continue;
        std::string artist;
        const json::Value &credit = rec["artist-credit"];
        for (size_t j = 0; j < credit.size(); j++) artist += credit[j]["name"].s() + credit[j]["joinphrase"].s();
        if (!covertext::sameArtist(q.artist, artist)) continue;
        const json::Value &rels = rec["releases"];
        for (size_t j = 0; j < rels.size(); j++) {
            const json::Value &rel = rels[j];
            const json::Value &group = rel["release-group"];
            std::string id = group["id"].s();
            if (id.empty()) continue;
            int s = rec["score"].i();
            std::string type = group["primary-type"].s();
            if (type == "Album") s += 20;
            else if (type == "Single" || type == "EP") s += 15;
            if (group["secondary-types"].size() > 0) s -= 25;      // Compilation, Live, Soundtrack...
            if (rel["status"].s() == "Official") s += 5;
            if (std::regex_search(rel["title"].s(), poorAlbum())) s -= 40;
            auto it = score.find(id);
            if (it == score.end() || s > it->second) score[id] = s;
        }
    }
    std::vector<std::pair<int, std::string>> best;
    for (const auto &kv : score) best.emplace_back(kv.second, kv.first);
    std::stable_sort(best.begin(), best.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (size_t i = 0; i < best.size() && (int)i < MAX_COVER_TRIES; i++) {
        // 500 px is the Cover Art Archive's closest size to 600; it redirects to archive.org
        if (getPicture("https://coverartarchive.org/release-group/" + best[i].second + "/front-500", out.picture)) {
            out.source = "MusicBrainz";
            return true;
        }
    }
    return false;
}

bool Lookup::find(const covertext::Query &q, Found &out) {
    return itunes(q, out) || musicBrainz(q, out);
}

}  // namespace coverlookup

// ================================================================== covercache

namespace covercache {

std::string hashKey(const std::string &key) {
    unsigned long long h = 1469598103934665603ULL;     // FNV-1a, 64 bits
    for (unsigned char c : key) { h ^= c; h *= 1099511628211ULL; }
    return fmt("%016llx", h);
}

bool parseName(const std::string &name, std::string &hash, Entry &out) {
    std::vector<std::string> p = split(name, '.');
    if (p.size() != 5 || p[0].size() != 16) return false;
    if (p[4] == "img") out.miss = false;
    else if (p[4] == "miss") out.miss = true;
    else return false;
    for (int i = 1; i <= 3; i++)
        if (p[i].empty() || p[i].find_first_not_of("0123456789") != std::string::npos) return false;
    hash = p[0];
    out.name = name;
    out.foundS = atoll(p[1].c_str());
    out.shownS = atoll(p[2].c_str());
    out.bytes = atoll(p[3].c_str());
    return true;
}

std::set<std::string> plan(const std::vector<Entry> &entries, long long maxBytes, long long maxAgeS, long long nowS) {
    std::set<std::string> drop;
    std::vector<Entry> keep;
    for (const Entry &e : entries) {
        long long limit = e.miss ? std::min(maxAgeS, MISS_MAX_AGE_S) : maxAgeS;
        if (nowS - e.foundS > limit) drop.insert(e.name);
        else keep.push_back(e);
    }
    long long total = 0;
    for (const Entry &e : keep) total += e.bytes;
    if (total > maxBytes) {
        std::stable_sort(keep.begin(), keep.end(), [](const Entry &a, const Entry &b) { return a.shownS < b.shownS; });
        for (const Entry &e : keep) {
            if (total <= maxBytes) break;
            drop.insert(e.name);
            total -= e.bytes;
        }
    }
    return drop;
}

std::vector<std::string> Cache::names() {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(upath(dir_), ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) out.push_back(unpath(it->path().filename()));
    return out;
}

static std::recursive_mutex g_cacheMutex;

Cache::Hit Cache::get(const std::string &key, long long maxAgeS, long long nowS, std::string &picture) {
    std::lock_guard<std::recursive_mutex> lock(g_cacheMutex);
    std::string h = hashKey(key);
    for (const std::string &n : names()) {
        std::string hash;
        Entry e;
        if (!parseName(n, hash, e) || hash != h) continue;
        long long limit = e.miss ? std::min(maxAgeS, MISS_MAX_AGE_S) : maxAgeS;
        fs::path path = upath(dir_) / upath(n);
        if (nowS - e.foundS > limit) { removeFile(path); return None; }
        if (e.miss) return Miss;
        if (!readFile(path, picture) || picture.empty()) return None;
        // shown now: the new time goes into the name
        std::string renamed = fmt("%s.%lld.%lld.%lld.img", h.c_str(), e.foundS, nowS, (long long)picture.size());
        if (renamed != n) renameFile(path, upath(dir_) / upath(renamed));
        return Picture;
    }
    return None;
}

void Cache::put(const std::string &key, const std::string *picture, long long nowS) {
    std::lock_guard<std::recursive_mutex> lock(g_cacheMutex);
    { std::error_code ec; fs::create_directories(upath(dir_), ec); }
    std::string h = hashKey(key);
    for (const std::string &n : names()) {
        std::string hash;
        Entry e;
        if (parseName(n, hash, e) && hash == h) removeFile(upath(dir_) / upath(n));
    }
    std::string name = picture ? fmt("%s.%lld.%lld.%lld.img", h.c_str(), nowS, nowS, (long long)picture->size())
                               : fmt("%s.%lld.%lld.0.miss", h.c_str(), nowS, nowS);
    fs::path tmp = upath(dir_) / upath(name + ".tmp");
    if (writeFile(tmp, picture ? *picture : std::string())) {
        if (!renameFile(tmp, upath(dir_) / upath(name))) removeFile(tmp);
    }
}

void Cache::trim(long long maxBytes, long long maxAgeS, long long nowS) {
    std::lock_guard<std::recursive_mutex> lock(g_cacheMutex);
    std::vector<Entry> entries;
    for (const std::string &n : names()) {
        std::string hash;
        Entry e;
        if (!parseName(n, hash, e)) { removeFile(upath(dir_) / upath(n)); continue; }   // leftovers
        entries.push_back(e);
    }
    for (const std::string &n : plan(entries, maxBytes, maxAgeS, nowS)) removeFile(upath(dir_) / upath(n));
}

long long Cache::sizeBytes() {
    std::lock_guard<std::recursive_mutex> lock(g_cacheMutex);
    long long total = 0;
    for (const std::string &n : names()) {
        std::string hash;
        Entry e;
        if (parseName(n, hash, e)) total += e.bytes;
    }
    return total;
}

int Cache::count() {
    std::lock_guard<std::recursive_mutex> lock(g_cacheMutex);
    int c = 0;
    for (const std::string &n : names()) {
        std::string hash;
        Entry e;
        if (parseName(n, hash, e) && !e.miss) c++;
    }
    return c;
}

void Cache::clear() {
    std::lock_guard<std::recursive_mutex> lock(g_cacheMutex);
    for (const std::string &n : names()) removeFile(upath(dir_) / upath(n));
}

}  // namespace covercache

// ================================================================== coverart

namespace coverart {

namespace {
std::atomic<bool> g_on{false};
std::atomic<int> g_mb{50};
std::atomic<int> g_days{30};
std::atomic<int> g_version{0};
std::string g_appVersion = "0.5.1";

std::mutex &g_m = *new std::mutex;    // guards everything below (never destroyed: the thread may still wait at exit)
std::condition_variable &g_cv = *new std::condition_variable;
bool g_started = false;              // the thread runs detached: nothing to join at exit
bool g_stop = false;
bool g_hasNext = false;
bool g_trimWanted = true;             // trim once at the first lookup
covertext::Query g_next;
std::string g_lastKey;                // the last answer, so the window asking 5x a second
std::string g_lastPicture;            // doesn't read the folder every time
std::list<std::string> g_askedOrder;  // songs asked for in this run: one lookup per song
std::unordered_map<std::string, std::list<std::string>::iterator> g_asked;

std::string g_cacheDir = "cover_art";
covercache::Cache &cache() {
    static covercache::Cache c(g_cacheDir);     // set by setCacheDir() before the first use
    return c;
}
long long nowS() { return wallMs() / 1000; }
long long maxBytes() { return g_mb.load() * covercache::MB; }
long long maxAgeS() { return g_days.load() * covercache::DAY_S; }

void remember(const std::string &key) {   // under g_m
    if (g_asked.count(key)) return;
    g_askedOrder.push_back(key);
    g_asked[key] = std::prev(g_askedOrder.end());
    if (g_askedOrder.size() > 500) {
        g_asked.erase(g_askedOrder.front());
        g_askedOrder.pop_front();
    }
}
void forget(const std::string &key) {     // under g_m
    auto it = g_asked.find(key);
    if (it == g_asked.end()) return;
    g_askedOrder.erase(it->second);
    g_asked.erase(it);
}

std::string userAgent() { return "OpenDial-DAB/" + g_appVersion + " ( https://github.com/ferrellsl/OpenDial-DAB )"; }

void work() {
    std::unique_lock<std::mutex> lock(g_m);
    while (true) {
        g_cv.wait(lock, [] { return g_stop || g_hasNext || g_trimWanted; });
        if (g_stop) return;
        if (g_trimWanted && !g_hasNext) {      // a trim on its own (the limits changed)
            g_trimWanted = false;
            lock.unlock();
            cache().trim(maxBytes(), maxAgeS(), nowS());
            lock.lock();
            continue;
        }
        covertext::Query q = g_next;
        g_hasNext = false;
        bool trimFirst = g_trimWanted;
        g_trimWanted = false;
        lock.unlock();

        if (trimFirst) cache().trim(maxBytes(), maxAgeS(), nowS());
        long long t0 = nowMs();
        coverlookup::Lookup lookup(userAgent());
        coverlookup::Found found;
        bool ok = lookup.find(q, found);
        long long ms = nowMs() - t0;
        std::string key = q.key();

        lock.lock();
        if (g_stop) return;
        if (!g_on) continue;                    // switched off meanwhile
        if (!ok && lookup.failed) {
            forget(key);                        // no network or server trouble: ask again next time
            CLOG("%s / %s: lookup failed (%lld ms)", q.artist.c_str(), q.title.c_str(), ms);
            continue;
        }
        lock.unlock();
        cache().put(key, ok ? &found.picture : nullptr, nowS());
        if (ok) {
            CLOG("%s / %s: %s, %d KB, %lld ms", q.artist.c_str(), q.title.c_str(), found.source.c_str(),
                 (int)(found.picture.size() / 1024), ms);
            cache().trim(maxBytes(), maxAgeS(), nowS());
        } else {
            CLOG("%s / %s: not found (%lld ms)", q.artist.c_str(), q.title.c_str(), ms);
        }
        lock.lock();
        if (ok) {
            if (g_lastKey == key) g_lastPicture = found.picture;
            g_version++;
        }
    }
}

void startThread() {                      // under g_m
    if (!g_started && !g_stop) {
        g_started = true;
        std::thread(work).detach();
    }
}
}  // namespace

void setCacheDir(const std::string &dir) {
    std::lock_guard<std::mutex> lock(g_m);
    g_cacheDir = dir;
}
void setLogger(void (*log)(const char *)) { g_logger = log; }

void setAppVersion(const std::string &v) {
    std::lock_guard<std::mutex> lock(g_m);
    g_appVersion = v;
}

void configure(bool on, int cacheMb, int maxDays) {
    bool was = g_on.exchange(on);
    g_mb = std::min(std::max(cacheMb, 5), 2000);
    g_days = std::min(std::max(maxDays, 1), 3650);
    if (was != on) {
        std::lock_guard<std::mutex> lock(g_m);
        g_lastKey.clear();
        g_lastPicture.clear();
        g_version++;
    }
}

bool enabled() { return g_on; }
int version() { return g_version; }

std::string picture(const std::string &artist, const std::string &title) {
    if (!g_on) return {};
    covertext::Query q;
    if (!covertext::clean(artist, title, q)) return {};
    std::string key = q.key();
    {
        std::lock_guard<std::mutex> lock(g_m);
        if (key == g_lastKey) return g_lastPicture;
    }
    std::string pic;
    covercache::Cache::Hit hit = cache().get(key, maxAgeS(), nowS(), pic);
    std::lock_guard<std::mutex> lock(g_m);
    g_lastKey = key;
    if (hit != covercache::Cache::None || g_asked.count(key)) {
        g_lastPicture = hit == covercache::Cache::Picture ? pic : std::string();
        return g_lastPicture;
    }
    remember(key);
    g_lastPicture.clear();
    g_next = q;                               // a newer song replaces one still waiting
    g_hasNext = true;
    startThread();
    g_cv.notify_one();
    return {};
}

std::pair<long long, int> usage() { return {cache().sizeBytes(), cache().count()}; }

void clear() {
    cache().clear();
    std::lock_guard<std::mutex> lock(g_m);
    g_asked.clear();
    g_askedOrder.clear();
    g_lastKey.clear();
    g_lastPicture.clear();
    g_version++;
}

void trimSoon() {
    std::lock_guard<std::mutex> lock(g_m);
    g_trimWanted = true;
    startThread();
    g_cv.notify_one();
}

void shutdown() {
    {
        std::lock_guard<std::mutex> lock(g_m);
        g_stop = true;
        g_cv.notify_all();
    }
    // a lookup may be waiting on the network: the exit doesn't wait for it
}

}  // namespace coverart
