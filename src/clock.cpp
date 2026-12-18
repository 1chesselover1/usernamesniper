// C++20 clock.cpp ICE (Windows x64) - monotonic wall clock + SNTP
#include "clock.hpp"

#include <cstring>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace sniper {
namespace {

int64_t system_unix_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}

#ifdef _WIN32
void winsock_ensure() {
    static const bool once = [] {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        return true;
    }();
    (void)once;
}
#endif

constexpr int64_t kNtpUnixDelta = 2208988800LL; // 1900-01-01 -> 1970-01-01

int64_t ntp_ts_to_unix_ns(const unsigned char* p) {
    const uint32_t secs = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
                          (uint32_t(p[2]) << 8) | uint32_t(p[3]);
    const uint32_t frac = (uint32_t(p[4]) << 24) | (uint32_t(p[5]) << 16) |
                          (uint32_t(p[6]) << 8) | uint32_t(p[7]);
    if (secs < uint32_t(kNtpUnixDelta)) return 0;
    const int64_t s = int64_t(secs) - kNtpUnixDelta;
    const int64_t ns = int64_t((double(frac) / 4294967296.0) * 1e9);
    return s * 1000000000LL + ns;
}

} // namespace

int64_t steady_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

void sleep_ns(int64_t ns) {
    if (ns <= 0) return;
    std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
}

Clock::Clock()
    : steady_epoch_(std::chrono::steady_clock::now()), base_unix_ns_(system_unix_ns()) {}

int64_t Clock::now_unix_ns() const {
    const int64_t d = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now() - steady_epoch_)
                          .count();
    return base_unix_ns_ + d + offset_ns_;
}

void Clock::sleep_until_unix(int64_t target_ns, int spin_us) {
    const int64_t spin_ns = int64_t(spin_us) * 1000;
    for (;;) {
        const int64_t d = target_ns - now_unix_ns();
        if (d <= 0) return;
        if (d > spin_ns) {
            std::this_thread::sleep_for(std::chrono::nanoseconds(d - spin_ns));
        } else {
            std::this_thread::yield();
        }
    }
}

int64_t sntp_offset_ns(const std::string& host, int timeout_ms, std::string* err) {
#ifdef _WIN32
    winsock_ensure();
#endif

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), "123", &hints, &res) != 0 || !res) {
        if (err) *err = "resolve failed for " + host;
        return 0;
    }

#ifdef _WIN32
    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        freeaddrinfo(res);
        if (err) *err = "socket failed";
        return 0;
    }
    DWORD tv = DWORD(timeout_ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
    int s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s < 0) {
        freeaddrinfo(res);
        if (err) *err = "socket failed";
        return 0;
    }
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

    unsigned char pkt[48] = {0};
    pkt[0] = 0x23; // LI=0, VN=4, Mode=3 (client)

    const int64_t t1 = system_unix_ns();
    if (sendto(s, reinterpret_cast<const char*>(pkt), 48, 0, res->ai_addr,
               int(res->ai_addrlen)) < 0) {
        freeaddrinfo(res);
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        if (err) *err = "sendto failed";
        return 0;
    }

    unsigned char rsp[48] = {0};
    const int n = recv(s, reinterpret_cast<char*>(rsp), 48, 0);
    const int64_t t4 = system_unix_ns();

    freeaddrinfo(res);
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif

    if (n < 48) {
        if (err) *err = "no NTP reply";
        return 0;
    }
    if ((rsp[0] & 0x07) != 4) {
        if (err) *err = "unexpected NTP mode";
        return 0;
    }
    if (rsp[1] == 0) {
        if (err) *err = "NTP kiss-o'-death (stratum 0)";
        return 0;
    }

    const int64_t t2 = ntp_ts_to_unix_ns(rsp + 32); // server receive
    const int64_t t3 = ntp_ts_to_unix_ns(rsp + 40); // server transmit
    if (t2 == 0 || t3 == 0) {
        if (err) *err = "bad NTP timestamps";
        return 0;
    }
    return ((t2 - t1) + (t3 - t4)) / 2;
}

} // namespace sniper
