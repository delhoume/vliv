#include "http.hpp"

#include <curl/curl.h>

#include <limits>
#include <memory>
#include <stdexcept>

bool is_http_url(const std::string& path) {
    return path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0;
}

namespace {
struct Download {
    std::vector<uint8_t> bytes;
    size_t limit;
    bool failed = false;
};

size_t receive(char *data, size_t size, size_t count, void *arg) {
    auto& result = *static_cast<Download *>(arg);
    if (size && count > std::numeric_limits<size_t>::max() / size) {
        result.failed = true;
        return 0;
    }
    size_t length = size * count;
    if (length > result.limit - result.bytes.size()) {
        result.failed = true;
        return 0;
    }
    try {
        result.bytes.insert(result.bytes.end(), data, data + length);
    } catch (const std::bad_alloc&) {
        result.failed = true;
        return 0;
    }
    return length;
}
}

std::vector<uint8_t> download_http(const std::string& url, size_t limit, std::string *effective) {
    if (!is_http_url(url))
        throw std::runtime_error("Only HTTP(S) URLs are supported: " + url);
    static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK)
        throw std::runtime_error("Cannot initialize HTTP library");
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), &curl_easy_cleanup);
    if (!curl)
        throw std::runtime_error("Cannot allocate HTTP request");
    Download result{{}, limit};
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &result);
    CURLcode code = curl_easy_perform(curl.get());
    if (code != CURLE_OK)
        throw std::runtime_error("HTTP download failed for " + url + ": " +
                                 std::string(result.failed ? "file exceeds size limit or allocation failed"
                                                           : curl_easy_strerror(code)));
    if (effective) {
        char *resolved = nullptr;
        if (curl_easy_getinfo(curl.get(), CURLINFO_EFFECTIVE_URL, &resolved) != CURLE_OK || !resolved)
            throw std::runtime_error("Cannot determine the effective HTTP URL");
        *effective = resolved;
    }
    return std::move(result.bytes);
}
