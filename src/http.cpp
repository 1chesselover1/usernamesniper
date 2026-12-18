// C++20 http.cpp ICE (Windows x64) - keep-alive HTTP/2 client + rate gate
#include "http.hpp"

#include "brand.hpp"

#include "clock.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace sniper {
namespace {

struct CurlGlobal {
    CurlGlobal() { curl_global_init(CURL_GLOBAL_DEFAULT); }
    ~CurlGlobal() { curl_global_cleanup(); }
};

CurlGlobal& curl_global() {
    static CurlGlobal g;
    return g;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

} // namespace

std::string Response::header(const std::string& k) const {
    auto it = headers.find(lower(k));
    return it == headers.end() ? std::string() : it->second;
}

RateLimit parse_rate_limit(const Response& r) {
    RateLimit rl;
    const std::string rem = r.header("x-ratelimit-remaining");
    if (!rem.empty()) {
        rl.present = true;
        rl.remaining = std::atoi(rem.c_str());
        const std::string lim = r.header("x-ratelimit-limit");
        rl.limit = lim.empty() ? 0 : std::atoi(lim.c_str());
        const std::string ra = r.header("x-ratelimit-reset-after");
        rl.reset_after_s = ra.empty() ? 0.0 : std::atof(ra.c_str());
    }
    rl.global = (r.header("x-ratelimit-global") == "true");
    if (r.status == 429) {
        const std::string t = r.header("retry-after");
        if (!t.empty()) rl.retry_after_s = std::atof(t.c_str());
    }
    return rl;
}

HttpClient::HttpClient(std::string base_url, bool follow) : base_url_(std::move(base_url)) {
    curl_global();
    curl_ = curl_easy_init();
    if (!curl_) throw std::runtime_error("curl_easy_init failed");

    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, &HttpClient::write_cb);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, this);
    curl_easy_setopt(curl_, CURLOPT_HEADERFUNCTION, &HttpClient::header_cb);
    curl_easy_setopt(curl_, CURLOPT_HEADERDATA, this);
    curl_easy_setopt(curl_, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_2TLS));
    // gzip/deflate only: br or zstd would arrive as a body this build cannot decode.
    curl_easy_setopt(curl_, CURLOPT_ACCEPT_ENCODING, "gzip, deflate");
    curl_easy_setopt(curl_, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    // Profile pages answer 301/308 to the canonical url, so follow by default.
    curl_easy_setopt(curl_, CURLOPT_FOLLOWLOCATION, follow ? 1L : 0L);
    curl_easy_setopt(curl_, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl_, CURLOPT_FORBID_REUSE, 0L);
}

HttpClient::~HttpClient() {
    if (curl_) curl_easy_cleanup(curl_);
}

size_t HttpClient::write_cb(char* p, size_t sz, size_t n, void* ud) {
    auto* self = static_cast<HttpClient*>(ud);
    const size_t len = sz * n;
    self->buf_.append(p, len);
    return len;
}

size_t HttpClient::header_cb(char* p, size_t sz, size_t n, void* ud) {
    auto* self = static_cast<HttpClient*>(ud);
    const size_t len = sz * n;
    std::string line(p, len);
    if (line.rfind("HTTP/", 0) == 0) return len;
    const size_t colon = line.find(':');
    if (colon == std::string::npos) return len;
    std::string key = lower(trim(line.substr(0, colon)));
    if (key.empty()) return len;
    self->hdrs_[key] = trim(line.substr(colon + 1));
    return len;
}

bool HttpClient::warmup(const std::string& path, int timeout_ms, std::string* err) {
    const Response r = request("GET", path, "", {}, timeout_ms);
    if (!r.err.empty()) {
        if (err) *err = r.err;
        return false;
    }
    return true;
}

Response HttpClient::request(const std::string& method,
                             const std::string& path,
                             const std::string& body,
                             const std::vector<std::string>& extra_headers,
                             int timeout_ms) {
    Response r;
    buf_.clear();
    hdrs_.clear();

    const bool absolute = path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0;
    const std::string url = absolute ? path : base_url_ + path;

    curl_slist* slist = nullptr;
    slist = curl_slist_append(slist, ("User-Agent: " + std::string(ice::kName) + "/" + ice::kVersion).c_str());
    for (const auto& h : extra_headers) slist = curl_slist_append(slist, h.c_str());

    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, slist);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT_MS, static_cast<long>(timeout_ms));
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT_MS,
                     static_cast<long>(std::min(timeout_ms, 3000)));

    // A reused handle keeps the last CUSTOMREQUEST; clear it before every call.
    curl_easy_setopt(curl_, CURLOPT_CUSTOMREQUEST, static_cast<char*>(nullptr));

    // Body first: POSTFIELDS flips the method to POST, so set the method after it.
    if (method == "GET") {
        curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, static_cast<char*>(nullptr));
        curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE, 0L);
        curl_easy_setopt(curl_, CURLOPT_HTTPGET, 1L);
    } else {
        curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
        if (method == "POST") {
            curl_easy_setopt(curl_, CURLOPT_POST, 1L);
        } else {
            curl_easy_setopt(curl_, CURLOPT_CUSTOMREQUEST, method.c_str());
        }
    }

    const CURLcode rc = curl_easy_perform(curl_);
    if (rc != CURLE_OK) {
        r.err = curl_easy_strerror(rc);
    } else {
        curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &r.status);
        double t = 0.0;
        curl_easy_getinfo(curl_, CURLINFO_TOTAL_TIME, &t);
        r.total_ms = t * 1000.0;
    }

    r.body.swap(buf_);
    r.headers.swap(hdrs_);
    curl_slist_free_all(slist);
    return r;
}

void RateGate::set_floor_per_sec(double rps) {
    std::lock_guard<std::mutex> lk(m_);
    min_interval_ns_ = rps > 0.0 ? static_cast<int64_t>(1e9 / rps) : 0;
}

void RateGate::acquire() {
    for (;;) {
        int64_t wait_ns = 0;
        {
            std::lock_guard<std::mutex> lk(m_);
            const int64_t now = steady_ns();
            if (remaining_ <= 0) {
                const int64_t t = std::max(reset_at_ns_, blocked_until_ns_);
                if (t > now) wait_ns = t - now;
            }
            if (wait_ns == 0 && min_interval_ns_ > 0) {
                const int64_t earliest = last_req_ns_ + min_interval_ns_;
                if (earliest > now) wait_ns = earliest - now;
            }
            if (wait_ns == 0) {
                last_req_ns_ = now;
                if (remaining_ > 0) --remaining_;
                return;
            }
        }
        sleep_ns(wait_ns);
    }
}

void RateGate::observe(const Response& r) {
    const RateLimit rl = parse_rate_limit(r);
    std::lock_guard<std::mutex> lk(m_);
    const int64_t now = steady_ns();
    if (rl.present) {
        remaining_ = rl.remaining;
        reset_at_ns_ = now + static_cast<int64_t>(rl.reset_after_s * 1e9);
    }
    if (r.status == 429) {
        double s = rl.retry_after_s;
        if (s <= 0.0) s = rl.reset_after_s;
        if (s <= 0.0) s = 1.0;
        blocked_until_ns_ = now + static_cast<int64_t>(s * 1e9);
        remaining_ = 0;
        reset_at_ns_ = blocked_until_ns_;
    }
}

std::string url_encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

} // namespace sniper
