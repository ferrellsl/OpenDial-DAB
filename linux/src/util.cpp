#include "util.hpp"
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

std::string fmt(const char *format, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(buf, sizeof buf, format, ap);
    va_end(ap);
    if (n < 0) return {};
    if (n < (int)sizeof buf) return std::string(buf, n);
    std::string big(n + 1, 0);
    va_start(ap, format);
    vsnprintf(&big[0], n + 1, format, ap);
    va_end(ap);
    big.resize(n);
    return big;
}

std::string exeDir() {
    char p[4096];
    ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    if (n <= 0) return ".";
    std::string s(p, n);
    return s.substr(0, s.find_last_of('/'));
}

// data/ next to the program (the tarball, a build folder), else ../share/opendial-dab (the .deb),
// else the install prefix CMake was given.
std::string dataDir() {
    static std::string d = [] {
        std::string e = exeDir();
        for (std::string c : {e + "/data", e + "/../share/opendial-dab"})
            if (fileExists(c + "/fonts")) return c;
#ifdef OPENDIAL_DATADIR
        return std::string(OPENDIAL_DATADIR);
#else
        return e + "/data";
#endif
    }();
    return d;
}

static std::string home() {
    const char *h = getenv("HOME");
    return h && *h ? h : "/tmp";
}
static std::string xdg(const char *var, const char *fallback) {
    const char *v = getenv(var);
    std::string base = v && *v == '/' ? std::string(v) : home() + fallback;
    return base + "/opendial-dab";
}
std::string configDir() { static std::string d = xdg("XDG_CONFIG_HOME", "/.config"); makeDirs(d); return d; }
std::string stateDir() { static std::string d = xdg("XDG_DATA_HOME", "/.local/share"); makeDirs(d); return d; }

void makeDirs(const std::string &path) {
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
}

bool fileExists(const std::string &path) {
    struct stat st;
    return !path.empty() && stat(path.c_str(), &st) == 0;
}

bool readFile(const std::string &path, std::string &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}
bool writeFile(const std::string &path, const std::string &data) {
    std::string tmp = path + ".tmp";                  // write, then rename: never a half file
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(tmp.c_str()); return false; }
    return rename(tmp.c_str(), path.c_str()) == 0;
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
std::string upper(std::string s) {
    for (auto &c : s) if (c >= 'a' && c <= 'z') c -= 32;
    return s;
}
bool startsWith(const std::string &s, const std::string &p) { return s.compare(0, p.size(), p) == 0; }
bool endsWith(const std::string &s, const std::string &p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
long long wallMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}
