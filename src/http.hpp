// C++20 http.hpp ICE (Windows x64) - keep-alive HTTP/2 client + rate gate
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

typedef void CURL;

namespace sniper {

struct Response {
    long status = 0;
    std::string body;
    std::unordered_map<std::string, std::string> headers; // keys lowercased
    std::string err;
    double total_ms = 0.0;

    std::string header(const std::string& k) const;
};

struct RateLimit {
    bool present = false;
    int limit = 0;
    int remaining = 0;
    double reset_after_s = 0.0;
    bool global = false;
    double retry_after_s = 0.0;
};

RateLimit parse_rate_limit(const Response& r);

// One easy handle kept alive, so TCP + TLS + HTTP/2 stay up between requests. One per worker.
class HttpClient {
public:
    explicit HttpClient(std::string base_url, bool follow = true);
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    bool warmup(const std::string& path, int timeout_ms, std::string* err);

    Response request(const std::string& method,
                     const std::string& path,
                     const std::string& body,
                     const std::vector<std::string>& extra_headers,
                     int timeout_ms);

private:
    static size_t write_cb(char* p, size_t sz, size_t n, void* ud);
    static size_t header_cb(char* p, size_t sz, size_t n, void* ud);

    std::string base_url_;
    CURL* curl_ = nullptr;
    std::string buf_;
    std::unordered_map<std::string, std::string> hdrs_;
};

// Schedules from X-RateLimit-* headers: bursts while the bucket has budget, sleeps to the reset.
class RateGate {
public:
    void set_floor_per_sec(double rps);
    void acquire();
    void observe(const Response& r);

private:
    std::mutex m_;
    int remaining_ = -1;
    int64_t reset_at_ns_ = 0;
    int64_t blocked_until_ns_ = 0;
    int64_t min_interval_ns_ = 0;
    int64_t last_req_ns_ = 0;
};

std::string url_encode(const std::string& s);

} // namespace sniper
