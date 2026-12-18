// C++20 notify.cpp ICE (Windows x64) - webhook alerts and test message
#include "notify.hpp"

#include "brand.hpp"
#include "http.hpp"
#include "registry.hpp"

#include <nlohmann/json.hpp>

#include <ctime>
#include <mutex>

namespace sniper {
namespace {

std::mutex g_notify_mutex;

std::string trim_copy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// ISO 8601 in UTC. Discord renders this as a relative time on the embed.
std::string iso_now() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string platform_label(const std::string& id) {
    size_t n = 0;
    const PlatformSpec* specs = all_platforms(&n);
    for (size_t i = 0; i < n; ++i) {
        if (id == specs[i].id) return specs[i].label;
    }
    return id;
}

std::string embed_body(const std::string& kind, const std::string& name,
                       const std::string& platform, bool test) {
    const bool claimed = kind == "claimed";
    const std::string at = "@" + name;

    nlohmann::json embed;
    // Discord prints masked links literally inside embeds, so the invite rides
    // on the author line as text; the link button repeats the destination.
    embed["author"] = {{"name", ice::kDiscord}, {"url", ice::kLink}};
    embed["title"] = claimed ? ("Username Claimed - " + at) : ("Username Available - " + at);
    embed["color"] = claimed ? 0x00E5FF : 0x2ECC71;

    std::string desc = "The monitored username **" + name + "** is now " +
                       (claimed ? "claimed" : "available") + " on " + platform_label(platform) + ".";
    if (test) desc = "Test alert. " + desc;
    embed["description"] = desc;

    nlohmann::json fields = nlohmann::json::array();
    fields.push_back({{"name", "Platform"}, {"value", platform_label(platform)}, {"inline", true}});
    fields.push_back({{"name", "Username"}, {"value", at}, {"inline", true}});
    fields.push_back({{"name", "Status"}, {"value", claimed ? "Claimed" : "Available"}, {"inline", true}});
    embed["fields"] = fields;
    embed["footer"] = {{"text", std::string("ICE Reborn \xE2\x80\xA2 Username Sniper")}};
    embed["timestamp"] = iso_now();

    nlohmann::json button;
    button["type"] = 2;
    button["style"] = 5; // link button: no interaction endpoint needed
    button["label"] = "Join ICE Reborn";
    button["url"] = ice::kLink;

    nlohmann::json body;
    body["username"] = ice::kName;
    body["allowed_mentions"] = {{"parse", nlohmann::json::array()}};
    body["embeds"] = nlohmann::json::array({embed});
    body["components"] = nlohmann::json::array(
        {nlohmann::json{{"type", 1}, {"components", nlohmann::json::array({button})}}});
    return body.dump();
}

// Old clients and some proxies reject components; the embed alone still works.
std::string embed_body_plain(const std::string& kind, const std::string& name,
                             const std::string& platform, bool test) {
    auto body = nlohmann::json::parse(embed_body(kind, name, platform, test));
    body.erase("components");
    return body.dump();
}

Response post_alert(const std::string& url, const std::string& body) {
    HttpClient http("");
    return http.request("POST", url, body, {"Content-Type: application/json"}, 6000);
}

} // namespace

std::string build_alert(const std::string& kind, const std::string& name,
                        const std::string& platform, bool test) {
    return embed_body(kind, name, platform, test);
}

std::string normalize_webhook(std::string url) {
    url = trim_copy(url);
    static const char* kHosts[] = {
        "discord.com/", "discordapp.com/", "canary.discord.com/", "ptb.discord.com/",
    };
    for (const char* h : kHosts) {
        if (url.rfind(h, 0) == 0) return "https://" + url;
    }
    return url;
}

bool webhook_url_valid(const std::string& url) {
    // Loopback http allowed for local testing.
    if (url.rfind("http://127.0.0.1", 0) == 0 || url.rfind("http://localhost", 0) == 0) {
        return url.size() > 22;
    }
    if (url.rfind("https://", 0) != 0) return false;
    const size_t p = url.find("/api/webhooks/");
    if (p == std::string::npos) return false;
    const std::string rest = url.substr(p + 14);
    const size_t slash = rest.find('/');
    if (slash == std::string::npos) return false;
    return slash >= 5 && rest.size() - slash - 1 >= 10;
}

WebhookResult notify_test(const std::string& url) {
    WebhookResult out;

    Response r = post_alert(url, embed_body("free", "frost", "discord", true));
    if (r.err.empty() && r.status == 400) {
        r = post_alert(url, embed_body_plain("free", "frost", "discord", true));
    }
    out.status = r.status;
    if (!r.err.empty()) {
        out.error = r.err;
        return out;
    }
    if (r.status == 200 || r.status == 204) {
        out.ok = true;
        return out;
    }

    // Discord explains rejections in a short json message.
    std::string msg;
    try {
        const auto j = nlohmann::json::parse(r.body);
        if (j.contains("message") && j["message"].is_string()) msg = j["message"].get<std::string>();
    } catch (...) {
    }
    if (r.status == 429) out.error = "rate limited, try again in a minute";
    else if (r.status == 401 || r.status == 403 || r.status == 404) {
        out.error = msg.empty() ? "webhook rejected" : msg;
    } else {
        out.error = msg.empty() ? ("http " + std::to_string(r.status)) : msg;
    }
    return out;
}

void notify(const Config& cfg, const std::string& kind, const std::string& name,
            const std::string& detail) {
    if (cfg.webhook_url.empty()) return;

    std::lock_guard<std::mutex> lk(g_notify_mutex);

    Response r = post_alert(cfg.webhook_url, embed_body(kind, name, detail, false));
    if (r.err.empty() && r.status == 400) {
        post_alert(cfg.webhook_url, embed_body_plain(kind, name, detail, false));
    }
}

} // namespace sniper
