// C++20 notify.hpp ICE (Windows x64) - webhook alerts and test message
#pragma once

#include "config.hpp"

#include <string>

namespace sniper {

struct WebhookResult {
    bool ok = false;
    long status = 0;
    std::string error;
};

// kind: "free" | "claimed"; `detail` is the platform id. No-op without a webhook.
void notify(const Config& cfg, const std::string& kind, const std::string& name,
            const std::string& detail);

// The exact JSON body an alert posts, shared by the preview and the live alert.
std::string build_alert(const std::string& kind, const std::string& name,
                        const std::string& platform, bool test);

// Adds https:// when the user pasted the webhook without a scheme.
std::string normalize_webhook(std::string url);

// True for a Discord webhook URL, or a loopback http URL (local testing).
bool webhook_url_valid(const std::string& url);

// Posts the alert format with a sample name; returns Discord's status and error.
WebhookResult notify_test(const std::string& url);

} // namespace sniper
