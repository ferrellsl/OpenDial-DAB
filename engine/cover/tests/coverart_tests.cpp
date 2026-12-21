// Unit tests for cover art online (coverart.hpp, dabsong.hpp), Windows and Linux. The text, JSON
// and cache cases are OpenDial's; the DAB ones cover the DLS rules, DL Plus, the slide rule and
// the block list. "coverart_tests --live" also looks up real songs.
#include "coverart.hpp"
#include "dabsong.hpp"
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

static long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
static long long wallMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}
static std::string fmt(const char *f, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}
static std::string tempDir(const char *name) {
    auto s = (std::filesystem::temp_directory_path() / name).u8string();
    return std::string(s.begin(), s.end());
}

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define EQ(a, b) do { std::string x_ = (a), y_ = (b); if (x_ == y_) g_pass++; else { g_fail++; \
    std::printf("FAIL %s:%d  \"%s\" != \"%s\"\n", __FILE__, __LINE__, x_.c_str(), y_.c_str()); } } while (0)

static covertext::Query Q(const char *a, const char *t) {
    covertext::Query q;
    if (!covertext::clean(a, t, q)) q.artist = q.title = "<none>";
    return q;
}
static bool none(const char *a, const char *t) { covertext::Query q; return !covertext::clean(a, t, q); }

static void textTests() {
    EQ(Q("Bruno Mars", "Leave the Door Open (Radio Edit)").title, "Leave the Door Open");
    EQ(Q("Calvin Harris", "One Kiss [Clean]").title, "One Kiss");
    EQ(Q("The Killers", "Mr. Brightside - Radio Edit").title, "Mr. Brightside");
    EQ(Q("The Beatles", "Here Comes the Sun - Remastered 2009").title, "Here Comes the Sun");
    EQ(Q("Dua Lipa", "Levitating (feat. DaBaby) [Explicit]").title, "Levitating");
    EQ(Q("The Kid LAROI", "Stay (with Justin Bieber)").title, "Stay");
    EQ(Q("Eagles", "Hotel California (Live) (2013 Remaster)").title, "Hotel California");
    EQ(Q("Someone", "Song \xE2\x80\x93 2011 Remaster").title, "Song");
    // song names in brackets stay
    EQ(Q("The Rolling Stones", "(I Can't Get No) Satisfaction").title, "(I Can't Get No) Satisfaction");
    EQ(Q("Somebody", "Love (Is All Around)").title, "Love (Is All Around)");
    // featuring
    EQ(Q("Calvin Harris feat. Dua Lipa", "One Kiss").artist, "Calvin Harris");
    EQ(Q("Post Malone ft Swae Lee", "Sunflower").artist, "Post Malone");
    EQ(Q("Post Malone", "Sunflower featuring Swae Lee").title, "Sunflower");
    EQ(Q("Someone", "Ft. Lauderdale").title, "Ft. Lauderdale");
    EQ(Q("Simon & Garfunkel", "The Boxer").artist, "Simon & Garfunkel");
    // ALL CAPS
    EQ(Q("BRUNO MARS", "LEAVE THE DOOR OPEN (RADIO EDIT)").artist, "Bruno Mars");
    EQ(Q("BRUNO MARS", "LEAVE THE DOOR OPEN (RADIO EDIT)").title, "Leave The Door Open");
    EQ(covertext::fixCaps("DON'T STOP BELIEVIN'"), "Don't Stop Believin'");
    EQ(covertext::fixCaps("deadmau5"), "deadmau5");
    // HTML, spaces, curly quotes
    EQ(Q("  Florence  &amp; the Machine ", "Dog Days Are Over").artist, "Florence & the Machine");
    EQ(Q("Dua Lipa", "Don\xE2\x80\x99t Start Now").title, "Don't Start Now");
    // "Title by Artist"
    EQ(Q("", "Hotel California by Eagles").artist, "Eagles");
    EQ(Q("", "Hotel California by Eagles").title, "Hotel California");
    // not songs
    CHECK(none("", "Hotel California"));
    CHECK(none("Bruno Mars", ""));
    CHECK(none("KDKB", "Advertisement"));
    CHECK(none("KDKB", "KDKB"));
    CHECK(none("Unknown", "Track 1"));
    // keys
    EQ(Q("BRUNO MARS", "LEAVE THE DOOR OPEN").key(), Q("Bruno Mars", "Leave the Door Open (Radio Edit)").key());
    EQ(Q("The Beatles", "Help!").key(), Q("Beatles", "Help").key());
    EQ(covertext::loose("Beyonce"), covertext::loose("Beyonc\xC3\xA9"));
    EQ(covertext::loose("Mot\xC3\xB6rhead"), "motorhead");
    // matching
    CHECK(covertext::sameArtist("Eagles", "The Eagles"));
    CHECK(covertext::sameArtist("Calvin Harris", "Calvin Harris & Dua Lipa"));
    CHECK(!covertext::sameArtist("Eagles", "Beatles"));
    CHECK(covertext::sameTitle("Mr. Brightside", "Mr Brightside (Radio Edit)"));
    CHECK(covertext::sameTitle("Leave The Door Open", "Leave the Door Open"));
    CHECK(!covertext::sameTitle("Stay", "Stayin' Alive"));
    CHECK(!covertext::sameArtist("Bruno Mars", "Karaoke Hits Band"));
}

static void jsonTests() {
    json::Value v;
    CHECK(json::parse("{\"a\":[1,2,{\"b\":\"x\\u00e9\\ud83d\\ude00\"}],\"t\":true,\"n\":null,\"f\":-1.5e2}", v));
    CHECK(v["a"].size() == 3);
    EQ(v["a"][2]["b"].s(), "x\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(v["t"].b && v["f"].num == -150);
    CHECK(v["missing"]["deeper"].type == json::Value::Null);
    CHECK(!json::parse("{\"a\":", v));
}

static covercache::Entry pic(const char *name, long long mb, long long foundDaysAgo, long long shownDaysAgo, long long now) {
    covercache::Entry e;
    e.name = name;
    e.bytes = mb * covercache::MB;
    e.foundS = now - foundDaysAgo * covercache::DAY_S;
    e.shownS = now - shownDaysAgo * covercache::DAY_S;
    return e;
}

static void cacheTests() {
    using namespace covercache;
    const long long now = 1000 * DAY_S, LIM = 50 * MB, AGE = 30 * DAY_S;
    CHECK(plan({pic("a", 10, 1, 1, now), pic("b", 10, 2, 0, now)}, LIM, AGE, now).empty());
    // 70 MB over 50: the two shown longest ago go (c, then a)
    CHECK((plan({pic("a", 10, 5, 4, now), pic("b", 20, 9, 1, now), pic("c", 15, 1, 6, now), pic("d", 25, 3, 0, now)}, LIM, AGE, now) ==
           std::set<std::string>{"a", "c"}));
    // age counts from found, not shown
    CHECK((plan({pic("a", 1, 40, 0, now), pic("b", 1, 29, 29, now)}, LIM, AGE, now) == std::set<std::string>{"a"}));
    // age, then size
    CHECK((plan({pic("old", 30, 31, 0, now), pic("x", 30, 1, 2, now), pic("y", 30, 1, 1, now)}, LIM, AGE, now) ==
           std::set<std::string>{"old", "x"}));
    // misses expire after a week
    Entry m1 = pic("m1", 0, 8, 0, now), m2 = pic("m2", 0, 6, 0, now);
    m1.miss = m2.miss = true;
    CHECK((plan({m1, m2}, LIM, AGE, now) == std::set<std::string>{"m1"}));
    CHECK((plan({m1, m2}, LIM, 5 * DAY_S, now) == std::set<std::string>{"m1", "m2"}));

    // real files
    Cache c(tempDir("opendial_dab_cover_art_test"));
    c.clear();
    long long t0 = wallMs() / 1000;
    std::string a(600 * 1024, '\1'), b(600 * 1024, '\2'), got;
    c.put("a|x", &a, t0 - 3);
    c.put("b|y", &b, t0 - 2);
    c.put("m|z", nullptr, t0 - 1);
    CHECK(c.get("a|x", AGE, t0, got) == Cache::Picture && got == a);          // "a" shown now
    CHECK(c.get("m|z", AGE, t0, got) == Cache::Miss);
    CHECK(c.get("never|seen", AGE, t0, got) == Cache::None);
    CHECK(c.count() == 2);
    CHECK(c.sizeBytes() == 1200 * 1024);
    c.trim(1 * MB, AGE, t0);                                                   // "b" (shown less recently) goes
    CHECK(c.count() == 1);
    CHECK(c.get("a|x", AGE, t0, got) == Cache::Picture);
    CHECK(c.get("b|y", AGE, t0, got) == Cache::None);
    CHECK(c.get("a|x", AGE, t0 + 31 * DAY_S, got) == Cache::None);            // too old: asked again
    c.clear();
    CHECK(c.sizeBytes() == 0);
}

static void liveTests() {
    const char *pairs[][2] = {
        {"BRUNO MARS", "LEAVE THE DOOR OPEN (RADIO EDIT)"}, {"Calvin Harris feat. Dua Lipa", "One Kiss [Clean]"},
        {"The Killers", "Mr. Brightside"}, {"Eagles", "Hotel California - 2013 Remaster"}, {"Morgan Wallen", "Last Night"},
        {"Tame Impala", "The Less I Know The Better"}, {"Fleetwood Mac", "Dreams"}, {"Linkin Park", "In The End"},
        {"Bad Bunny", "Tit\xC3\xAD Me Pregunt\xC3\xB3"}, {"Glass Animals", "Heat Waves"}, {"Nirvana", "Smells Like Teen Spirit"},
        {"ZZ TOP", "LA GRANGE"}};
    const char *ua = "OpenDial-DAB-test/0.5 ( https://github.com/ferrellsl/OpenDial-DAB )";
    int found = 0, failed = 0;
    for (auto &p : pairs) {
        covertext::Query q;
        covertext::clean(p[0], p[1], q);
        coverlookup::Lookup lookup(ua);
        coverlookup::Found f;
        long long t = nowMs();
        bool ok = lookup.find(q, f);
        std::printf("  %s / %s: %s (%lld ms)\n", q.artist.c_str(), q.title.c_str(),
                    ok ? fmt("%s %d KB", f.source.c_str(), (int)(f.picture.size() / 1024)).c_str()
                       : lookup.failed ? "FAILED (network/busy)" : "not found", nowMs() - t);
        found += ok;
        failed += !ok && lookup.failed;
    }
    for (auto &p : {std::make_pair("Fleetwood Mac", "Dreams"), std::make_pair("Tame Impala", "The Less I Know The Better")}) {
        covertext::Query q;
        covertext::clean(p.first, p.second, q);
        coverlookup::Lookup lookup(ua);
        coverlookup::Found f;
        bool ok = lookup.musicBrainz(q, f);
        std::printf("  MusicBrainz only, %s / %s: %s\n", p.first, p.second,
                    ok ? fmt("%d KB", (int)(f.picture.size() / 1024)).c_str() : lookup.failed ? "FAILED (network/busy)" : "not found");
    }
    std::printf("live: %d of 12 found, %d failed (network/busy)\n", found, failed);
    CHECK(found + failed >= 10);
}


// ------------------------------------------------------------------ DAB

static std::string S(const char *dls) {
    dabsong::Song s;
    return dabsong::parseDls(dls, s) ? s.artist + " | " + s.title : "<none>";
}

static void dlsTests() {
    EQ(S("Green Day - Longview"), "Green Day | Longview");
    EQ(S("Now playing: Lola Young - Messy"), "Lola Young | Messy");
    EQ(S("NOW PLAYING Dua Lipa \xE2\x80\x93 Levitating"), "Dua Lipa | Levitating");
    EQ(S("On Air: Coldplay \xE2\x80\x94 Yellow"), "Coldplay | Yellow");
    EQ(S("\xE2\x99\xAA Fleetwood Mac - Dreams"), "Fleetwood Mac | Dreams");
    EQ(S("You're listening to Heat Waves by Glass Animals"), "Glass Animals | Heat Waves");
    EQ(S("Stand By Me by Ben E. King"), "Ben E. King | Stand By Me");
    EQ(S("Blink-182 - All the Small Things"), "Blink-182 | All the Small Things");
    EQ(S("Prince - 1999"), "<none>");                       // a title with no letters: not trusted
    EQ(S("Win tickets! Call 555-0123 or visit www.example.com"), "<none>");
    EQ(S("Text us on 07700 900123"), "<none>");
    EQ(S("BBC Radio 2 - the best music"), "BBC Radio 2 | the best music");   // looks like one: the lookup won't match it
    EQ(S("news@example.co.uk - tell us"), "<none>");
    EQ(S("Thanks for listening"), "<none>");
    EQ(S(""), "<none>");
    EQ(S(std::string(120, 'a').append(" - b").c_str()), "<none>");
}

static void trackerTests() {
    dabsong::Tracker t;
    long long ms = 1000;
    // plain text: waits 2 s, survives promos, then changes
    CHECK(!t.onDls("Green Day - Longview", ms));
    CHECK(!t.tick(ms + 1000) && !t.hasSong());
    CHECK(t.tick(ms + 2100) && t.hasSong() && t.song().artist == "Green Day");
    int s1 = t.serial();
    CHECK(!t.onDls("Win tickets! Call 555-0123", ms + 5000) && !t.tick(ms + 9000) && t.hasSong());
    CHECK(!t.onDls("Green Day - Longview", ms + 10000) && !t.tick(ms + 13000) && t.serial() == s1);
    t.onDls("Lola Young - Messy", ms + 20000);
    CHECK(t.tick(ms + 22100) && t.song().title == "Messy" && t.serial() == s1 + 1);
    // 8 minutes without the line: no song
    CHECK(t.tick(ms + 22100 + 8 * 60 * 1000 + 1000) && !t.hasSong());

    // DL Plus wins, and plain text is ignored after it
    dabsong::Tracker d;
    d.onDls("Now playing: Someone - Something", 0);
    CHECK(d.onDlPlus("Green Day", "Longview", true, 500));
    CHECK(!d.tick(5000) && d.song().artist == "Green Day");   // the pending plain-text song was dropped
    CHECK(!d.onDls("Other Artist - Other Title", 6000) && !d.tick(9000) && d.song().title == "Longview");
    CHECK(!d.onDlPlus("Green Day", "Longview", true, 9500));  // same: no change
    CHECK(d.onDlPlus("", "", false, 10000) && !d.hasSong()); // item not running: no song
    CHECK(d.dlPlus());
    d.reset();
    CHECK(!d.dlPlus() && !d.hasSong());
}

static void slideTests() {
    using dabsong::SlideJudge;
    dabsong::Tracker t;
    SlideJudge j;
    std::string logo = "LOGO-bytes", art = "ART-bytes", ad = "AD-bytes";
    t.onDlPlus("Green Day", "Longview", true, 0);
    j.onSlide(logo, t.serial(), t.hasSong());
    CHECK(!j.isSongArt(logo, t.serial(), true));              // the first slide after tuning: never
    t.onDlPlus("Lola Young", "Messy", true, 1000);
    CHECK(!j.isSongArt(logo, t.serial(), true));              // from the last song
    j.onSlide(logo, t.serial(), true);
    CHECK(!j.isSongArt(logo, t.serial(), true));
    t.onDlPlus("Tame Impala", "The Less I Know the Better", true, 2000);
    j.onSlide(art, t.serial(), true);
    CHECK(j.isSongArt(art, t.serial(), true));                 // new during this song: the song's own
    j.onSlide(logo, t.serial(), true);
    CHECK(j.isSongArt(art, t.serial(), true));                 // still, while the song lasts
    t.onDlPlus("", "", false, 3000);
    CHECK(!j.isSongArt(art, t.serial(), t.hasSong()));
    j.onSlide(ad, t.serial(), t.hasSong());                   // seen between songs
    t.onDlPlus("Fleetwood Mac", "Dreams", true, 4000);
    j.onSlide(ad, t.serial(), true);
    CHECK(!j.isSongArt(ad, t.serial(), true));
    j.onSlide(art, t.serial(), true);                         // the same picture with another song
    CHECK(!j.isSongArt(art, t.serial(), true));

    // the choice
    dabsong::BlockList b;
    t.reset();
    j.reset();
    t.onDlPlus("A", "B", true, 0);
    j.onSlide(logo, t.serial(), true);
    using dabsong::Shown;
    CHECK(dabsong::wantCover(true, t, j, b, logo));
    CHECK(!dabsong::wantCover(false, t, j, b, logo));
    CHECK(dabsong::choose(true, t, j, b, logo, "COVER") == Shown::Cover);
    CHECK(dabsong::choose(true, t, j, b, logo, "") == Shown::Slide);      // still looking up
    CHECK(dabsong::choose(false, t, j, b, logo, "COVER") == Shown::Slide);
    t.onDlPlus("C", "D", true, 1000);
    j.onSlide(art, t.serial(), true);
    CHECK(!dabsong::wantCover(true, t, j, b, art));
    CHECK(dabsong::choose(true, t, j, b, art, "COVER") == Shown::Slide);  // the station's own wins
    b.block(art);
    CHECK(dabsong::wantCover(true, t, j, b, art));                         // blocked: look it up
    CHECK(dabsong::choose(true, t, j, b, art, "COVER") == Shown::Cover);
    CHECK(dabsong::choose(true, t, j, b, art, "") == Shown::None);
    b.block("COVER");
    CHECK(dabsong::choose(true, t, j, b, art, "COVER") == Shown::None);
    t.onDlPlus("", "", false, 2000);
    CHECK(dabsong::choose(true, t, j, b, logo, "COVER") == Shown::Slide); // no song: the slide
}

static void blockTests() {
    std::string file = tempDir("opendial_dab_blocked_test.txt");
    std::filesystem::remove(std::filesystem::u8path(file));
    dabsong::BlockList b;
    b.load(file);
    CHECK(b.count() == 0);
    b.block("one");
    b.block("two");
    b.block("one");
    CHECK(b.count() == 2 && b.isBlocked("one") && !b.isBlocked("three") && !b.isBlocked(""));
    dabsong::BlockList c;
    c.load(file);
    CHECK(c.count() == 2 && c.isBlocked("two"));
    c.clear();
    dabsong::BlockList d;
    d.load(file);
    CHECK(d.count() == 0);
    std::filesystem::remove(std::filesystem::u8path(file));
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
    bool live = argc > 1 && std::wstring(argv[1]) == L"--live";
#else
int main(int argc, char **argv) {
    bool live = argc > 1 && std::strcmp(argv[1], "--live") == 0;
#endif
    textTests();
    jsonTests();
    cacheTests();
    dlsTests();
    trackerTests();
    slideTests();
    blockTests();
    if (live) liveTests();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
