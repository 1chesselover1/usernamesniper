// C++20 hardening.hpp ICE (Windows x64) - string encryption, anti-debug, anti-VM
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace ice::harden {

// Compile-time string XOR. Only the ciphertext reaches the binary; the key varies per use.
template <size_t N, uint8_t K>
struct Enc {
    uint8_t data[N]{};

    constexpr Enc(const char (&s)[N]) {
        for (size_t i = 0; i < N; ++i) {
            data[i] = uint8_t(uint8_t(s[i]) ^ uint8_t(K + i * 31 + (i >> 3)));
        }
    }

    std::string str() const {
        // volatile keeps the optimizer from folding the literal back into .rdata
        volatile uint8_t k = K;
        std::string out(N ? N - 1 : 0, '\0');
        for (size_t i = 0; i + 1 < N; ++i) {
            out[i] = char(uint8_t(data[i] ^ uint8_t(k + i * 31 + (i >> 3))));
        }
        return out;
    }
};

template <size_t N, uint8_t K>
constexpr std::string open_enc(const char (&s)[N]) {
    Enc<N, K> e(s);
    return e.str();
}

// Startup checks. A debugger exits immediately; a VM prints one notice and continues.
bool run_startup_checks();

// Re-checks periodically (called from the UI loop); exits on a debugger.
void check_debugger();

// Diagnostics for the test harness: what was detected.
struct ProbeReport {
    bool debugger = false;
    bool vm = false;
    std::string vm_reason;
};
ProbeReport probe_environment();

} // namespace ice::harden

// ICE_OBF("literal") -> std::string, decrypted at runtime, ciphertext in binary.
#define ICE_OBF_CAT2(a, b) a##b
#define ICE_OBF_CAT(a, b) ICE_OBF_CAT2(a, b)
#define ICE_OBF(lit)                                                              \
    ([]() {                                                                        \
        constexpr size_t ice_n = sizeof(lit);                                       \
        constexpr uint8_t ice_k = uint8_t((__COUNTER__ * 53 + 17) & 0xFF);          \
        constexpr ice::harden::Enc<ice_n, ice_k> ice_e(lit);                        \
        return ice_e.str();                                                         \
    }())
