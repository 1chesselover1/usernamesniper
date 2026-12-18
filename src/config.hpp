// C++20 config.hpp ICE (Windows x64) - config schema
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sniper {

// One combo spec describes a brute-force name space: every string
// `prefix + <charset of length L> + suffix` for len_min <= L <= len_max,
// walked in length-major then lexicographic order. limit == 0 means the
// whole space (effectively infinite for a human sitting at the keyboard).
struct ComboSpec {
    bool enabled = false;
    int len_min = 3;
    int len_max = 4;
    std::string charset = "abcdefghijklmnopqrstuvwxyz0123456789_";
    std::string prefix;
    std::string suffix;
    uint64_t limit = 0;   // 0 = no cap, walk the whole space
    uint64_t offset = 0;  // resume cursor, in names already walked
};

struct Config {
    // Platform ids from the registry, in the order they were picked.
    std::vector<std::string> platforms = {"discord"};
    std::vector<std::string> names;

    ComboSpec combo;

    std::string token;
    std::string webhook_url;

    int probe_timeout_ms = 4000;
    int claim_attempts = 8;
    int claim_retry_ms = 200;
    bool claim_on_free = true;

    // Poll floor for watch-only platforms, so a run burns a fraction of the bucket.
    int watch_interval_ms = 60000;

    bool ntp = true;
    std::string ntp_host = "pool.ntp.org";

    int64_t scheduled_unix_ns = 0;

    std::vector<std::string> extra_headers;

    bool wants(const std::string& platform_id) const {
        for (const auto& p : platforms) {
            if (p == platform_id) return true;
        }
        return false;
    }
};

bool load_config(const std::string& path, Config* cfg, std::string* err);
bool save_config(const std::string& path, const Config& cfg, std::string* err);

} // namespace sniper
