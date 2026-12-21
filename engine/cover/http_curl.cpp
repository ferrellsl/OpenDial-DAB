// httpGet() for cover art online (coverart.hpp) on Linux: libcurl, short timeouts,
// no redirects followed (the shared code follows them itself, https only).
#include "coverart.hpp"
#include <curl/curl.h>
#include <mutex>

namespace {
struct Sink {
    std::string *body;
    size_t limit;
    bool tooBig = false;
};
size_t onData(char *p, size_t size, size_t n, void *user) {
    Sink *s = (Sink *)user;
    size_t len = size * n;
    if (s->body->size() + len > s->limit) { s->tooBig = true; return 0; }   // stops the transfer
    s->body->append(p, len);
    return len;
}
}  // namespace

void httpGet(const std::string &url, const std::string &userAgent, size_t limit, HttpResult &out) {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    out = HttpResult();
    CURL *c = curl_easy_init();
    if (!c) return;
    Sink sink{&out.body, limit};
    curl_slist *headers = curl_slist_append(nullptr, "Accept: application/json, image/*");
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, userAgent.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 15000L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);           // threads: no SIGALRM for DNS timeouts
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    if (rc == CURLE_OK && code > 0) {
        out.code = (int)code;
        if (code >= 300 && code < 400) {
            char *loc = nullptr;
            curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &loc);
            if (loc) out.location = loc;
        }
    } else {
        out.code = -1;
        out.body.clear();
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(c);
}
