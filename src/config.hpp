// C++20 config.hpp ICE (Windows x64) - config schema
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sniper {

struct Config {
    // Platform ids from the registry, in the order they were picked.
    std::vector<std::string> platforms = {"discord"};
    std::vector<std::string> names;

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
