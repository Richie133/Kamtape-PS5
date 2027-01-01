// KamTape PS5 - kt::http::get on the console: PacBrew's libcurl with the
// console stand-ins in console_curl.c (no signals, certificate list,
// non-blocking sockets, DNS). Runs on worker threads.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "kt/http.hpp"
#include "kt/media.hpp"
#include <cstdio>
#include <strings.h>

#include "console_curl.h"
#include "platform/ps5/system.hpp"

#include <curl/curl.h>

namespace hui::kt::http
{

namespace
{

void ensure_global()
{
    static const bool ready = [] {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        return true;
    }();
    (void)ready;
}

struct Sink
{
    std::string *body;
    std::size_t limit;
};

std::size_t on_write(char *data, std::size_t size, std::size_t count, void *user)
{
    Sink *sink = static_cast<Sink *>(user);
    const std::size_t bytes = size * count;
    const std::size_t used = sink->body->size();
    const std::size_t room = sink->limit > used ? sink->limit - used : 0;
    sink->body->append(data, bytes < room ? bytes : room);
    return bytes;
}

} // namespace

Response get(const std::string &url, std::size_t max_bytes)
{
    ensure_global();
    Response response;
    CURL *easy = curl_easy_init();
    if (easy == nullptr)
    {
        response.error = "no network library";
        return response;
    }
    console_curl_setup(easy);
    Sink sink{&response.body, max_bytes};
    char message[CURL_ERROR_SIZE] = {0};
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(easy, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 25L);
    curl_easy_setopt(easy, CURLOPT_USERAGENT, "KamTapePS5/0.5.0 (PlayStation 5 homebrew; github.com/Richie133/Kamtape-PS5)");
    curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, on_write);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, message);
    const CURLcode code = curl_easy_perform(easy);
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &response.status);
    if (code != CURLE_OK)
    {
        response.error = message[0] ? message : curl_easy_strerror(code);
        sys::log("[KT] http %s: %s", url.c_str(), response.error.c_str());
    }
    else if (response.status < 200 || response.status >= 300)
    {
        response.error = "HTTP " + std::to_string(response.status);
    }
    curl_easy_cleanup(easy);
    return response;
}

} // namespace hui::kt::http


namespace hui::kt::http
{
namespace
{
struct Transfer
{
    Range range;
    long long first = -1, last = -1, total = 0;
};

size_t media_header(char *data, size_t size, size_t n, void *opaque)
{
    auto &t = *static_cast<Transfer *>(opaque);
    const size_t len = size * n;
    if (len >= 5 && !strncasecmp(data, "HTTP/", 5))
        t = {};
    if (len >= 14 && !strncasecmp(data, "Content-Range:", 14))
    {
        const std::string field(data + 14, len - 14);
        if (std::sscanf(field.c_str(), " bytes %lld-%lld/%lld", &t.first, &t.last, &t.total) != 3)
            return 0;
    }
    return len;
}

size_t media_write(char *data, size_t size, size_t n, void *opaque)
{
    auto &t = *static_cast<Transfer *>(opaque);
    // Some small files are returned whole even when a range is requested.
    const size_t max = t.first < 0 ? 8 * kChunk : kChunk;
    if (size * n > max - t.range.bytes.size())
        return 0;
    t.range.bytes.append(data, size * n);
    return size * n;
}

int cancelled(void *flag, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return static_cast<const std::atomic<bool> *>(flag)->load() ? 1 : 0;
}
}

Range media_range(const std::string &url, std::int64_t start, const std::atomic<bool> &cancel)
{
    ensure_global();
    CURL *easy = curl_easy_init();
    if (!easy)
        return {};
    console_curl_setup(easy);
    Transfer t;
    const std::string span = std::to_string(start) + "-" + std::to_string(start + kChunk - 1);
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_RANGE, span.c_str());
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(easy, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 25L);
    curl_easy_setopt(easy, CURLOPT_USERAGENT, "KamTapePS5/0.5.0 (PlayStation 5 homebrew)");
    curl_easy_setopt(easy, CURLOPT_REFERER, "https://www.kamtape.com/");
    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, media_header);
    curl_easy_setopt(easy, CURLOPT_HEADERDATA, &t);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, media_write);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &t);
    curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, cancelled);
    curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &cancel);
    curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
    const auto code = curl_easy_perform(easy);
    long status = 0;
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(easy);
    const auto len = static_cast<long long>(t.range.bytes.size());
    if (code != CURLE_OK || len == 0)
        return {};
    if (status == 200 && start == 0)
        t.range.size = len;
    else if (status == 206 && t.first == start && t.last == start + len - 1 &&
             t.total > t.last && t.total <= (1LL << 40))
        t.range.size = t.total;
    else
        return {};
    return std::move(t.range);
}
}
