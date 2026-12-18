// C++20 clock.hpp ICE (Windows x64) - monotonic wall clock + SNTP
#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace sniper {

int64_t steady_ns();
void sleep_ns(int64_t ns);

class Clock {
public:
    Clock();

    int64_t offset_ns() const { return offset_ns_; }
    void set_offset_ns(int64_t ns) { offset_ns_ = ns; }

    // Unix ns, anchored on steady_clock so a wall-clock step cannot rewind it.
    int64_t now_unix_ns() const;

    // Sleeps until the target unix ns; the last `spin_us` spin past timer granularity.
    void sleep_until_unix(int64_t target_ns, int spin_us = 2000);

private:
    std::chrono::steady_clock::time_point steady_epoch_;
    int64_t base_unix_ns_ = 0;
    int64_t offset_ns_ = 0;
};

// RFC 4330 SNTP over UDP. Returns the local-clock correction in ns, 0 on failure.
int64_t sntp_offset_ns(const std::string& host, int timeout_ms, std::string* err);

} // namespace sniper
