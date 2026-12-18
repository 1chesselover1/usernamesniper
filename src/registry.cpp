// C++20 registry.cpp ICE (Windows x64) - platform table and generic web probe
#include "registry.hpp"

#include "http.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace sniper {
namespace {

constexpr const char* kBrowserUa =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36";

// Fallback routes, probed live: a second way to ask when the first is blocked or down.
const ProbeRoute kGithubFallback[] = {
    {"https://github.com", "GET", "/{name}", nullptr, nullptr,
     ProbeKind::Status, nullptr, nullptr, 200, 404},
};
const ProbeRoute kGitlabFallback[] = {
    // Missing users redirect to sign_in; existing ones answer 200.
    {"https://gitlab.com", "GET", "/{name}", nullptr, nullptr,
     ProbeKind::Status, nullptr, nullptr, 200, 302, false},
};
const ProbeRoute kSteamFallback[] = {
    {"https://steamcommunity.com", "GET", "/id/{name}/?xml=1", nullptr, nullptr,
     ProbeKind::BodyMarker, "specified profile could not be found", nullptr, 200, 404},
};
const ProbeRoute kKickFallback[] = {
    {"https://kick.com", "GET", "/api/v1/channels/{name}", nullptr, "Accept: application/json",
     ProbeKind::Status, nullptr, nullptr, 200, 404},
    {"https://kick.com", "GET", "/{name}", nullptr, nullptr,
     ProbeKind::Status, nullptr, nullptr, 200, 404},
};
const ProbeRoute kSoundcloudFallback[] = {
    {"https://m.soundcloud.com", "GET", "/{name}", nullptr, nullptr,
     ProbeKind::Status, nullptr, nullptr, 200, 404},
};
const ProbeRoute kTwitchFallback[] = {
    {"https://decapi.me", "GET", "/twitch/id/{name}", nullptr, nullptr,
     ProbeKind::Status, nullptr, nullptr, 200, 400},
};
const ProbeRoute kInstagramFallback[] = {
    {"https://www.instagram.com", "GET", "/api/v1/users/web_profile_info/?username={name}", nullptr,
     "x-ig-app-id: 936619743392459|Referer: https://www.instagram.com/|Accept: */*|User-Agent: ",
     ProbeKind::Status, nullptr, nullptr, 200, 404},
};
const ProbeRoute kRedditFallback[] = {
    // Redirects land on a login page here; without follow the 302 reads as blocked.
    {"https://old.reddit.com", "GET", "/user/{name}/about.json", nullptr,
     "Accept: application/json|User-Agent: ",
     ProbeKind::Status, nullptr, nullptr, 200, 404, false},
};

// Rows were measured live with a taken and a free name; the probe keys on the difference.
const PlatformSpec kSpecs[] = {
    {"discord",   "Discord",   "https://discord.com",           "POST", "/api/v9/unique-username/username-attempt-unauthed",
     "{\"username\":\"{name}\"}", "Content-Type: application/json|Accept: application/json",
     ProbeKind::Status, nullptr, nullptr, 200, 404, true,  "claim needs a user token", nullptr, 0},
    {"mojang",    "Minecraft", "https://api.mojang.com",         "GET",  "/users/profiles/minecraft/{name}",
     nullptr, nullptr,
     ProbeKind::Status, nullptr, nullptr, 200, 404, false, "", nullptr, 0},
    {"tiktok",    "TikTok",    "https://www.tiktok.com",         "GET",  "/oembed?url=https://www.tiktok.com/@{name}",
     nullptr, "Accept: application/json|User-Agent: ",
     ProbeKind::Status, nullptr, nullptr, 200, 400, false, "", nullptr, 0},
    {"github",    "GitHub",    "https://api.github.com",         "GET",  "/users/{name}",
     nullptr, "Accept: application/vnd.github+json",
     ProbeKind::Status, nullptr, nullptr, 200, 404, false, "", kGithubFallback, 1},
    {"telegram",  "Telegram",  "https://t.me",                   "GET",  "/{name}",
     nullptr, nullptr,
     ProbeKind::BodyMarker, "Telegram: Contact @", "Telegram: View @", 200, 404, false, "", nullptr, 0},
    {"steam",     "Steam",     "https://steamcommunity.com",     "GET",  "/id/{name}",
     nullptr, nullptr,
     ProbeKind::BodyMarker, "profile could not be found", nullptr, 200, 404, false, "", kSteamFallback, 1},
    {"kick",      "Kick",      "https://kick.com",               "GET",  "/api/v2/channels/{name}",
     nullptr, "Accept: application/json",
     ProbeKind::Status, nullptr, nullptr, 200, 404, false, "", kKickFallback, 2},
    {"soundcloud","SoundCloud","https://soundcloud.com",         "GET",  "/{name}",
     nullptr, nullptr,
     ProbeKind::Status, nullptr, nullptr, 200, 404, false, "", kSoundcloudFallback, 1},
    {"gitlab",    "GitLab",    "https://gitlab.com",             "GET",  "/api/v4/users?username={name}",
     nullptr, "Accept: application/json",
     ProbeKind::JsonArrayEmpty, nullptr, nullptr, 200, 404, false, "", kGitlabFallback, 1},
    {"twitch",    "Twitch",    "https://api.ivr.fi",             "GET",  "/v2/twitch/user?login={name}",
     nullptr, "Accept: application/json",
     ProbeKind::JsonArrayEmpty, nullptr, nullptr, 200, 404, false, "", kTwitchFallback, 1},
    {"roblox",    "Roblox",    "https://users.roblox.com",       "POST", "/v1/usernames/users",
     "{\"usernames\":[\"{name}\"],\"excludeBannedUsers\":true}",
     "Content-Type: application/json|Accept: application/json",
     ProbeKind::JsonArrayEmpty, nullptr, nullptr, 200, 404, false, "", nullptr, 0},
    {"reddit",    "Reddit",    "https://www.reddit.com",         "GET",  "/user/{name}/about.json",
     nullptr, "Accept: application/json|User-Agent: ",
     ProbeKind::Status, nullptr, nullptr, 200, 404, false, "datacenter ips hit a js challenge", kRedditFallback, 1},
    {"instagram", "Instagram", "https://i.instagram.com",        "GET",  "/api/v1/users/web_profile_info/?username={name}",
     nullptr, "x-ig-app-id: 936619743392459|Referer: https://www.instagram.com/|Accept: */*|User-Agent: ",
     ProbeKind::Status, nullptr, nullptr, 200, 404, false, "rate limits without a login", kInstagramFallback, 1},
    {"snapchat",  "Snapchat",  "https://www.snapchat.com",       "GET",  "/add/{name}",
     nullptr, "User-Agent: ",
     ProbeKind::Status, nullptr, nullptr, 200, 404, false, "bot wall", nullptr, 0},
    {"rednote",   "RedNote",   "",                               "",     "",
     nullptr, nullptr,
     ProbeKind::Unsupported, nullptr, nullptr, 0, 0, false, "no public name lookup, accounts use numeric ids", nullptr, 0},
};

// A spec may ask for the browser UA by leaving the header value empty.
std::vector<std::string> build_headers(const char* packed) {
    std::vector<std::string> out;
    if (!packed || !*packed) return out;
    std::string s(packed);
    size_t pos = 0;
    while (pos <= s.size()) {
        const size_t bar = s.find('|', pos);
        std::string one = s.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos);
        if (one.rfind("User-Agent: ", 0) == 0 && one.size() == 12) {
            one += kBrowserUa;
        }
        if (!one.empty()) out.push_back(one);
        if (bar == std::string::npos) break;
        pos = bar + 1;
    }
    return out;
}

std::string substitute(const std::string& tpl, const std::string& name) {
    std::string out;
    out.reserve(tpl.size() + name.size());
    for (size_t i = 0; i < tpl.size(); ++i) {
        if (tpl.compare(i, 6, "{name}") == 0) {
            out += url_encode(name);
            i += 5;
        } else {
            out += tpl[i];
        }
    }
    return out;
}

std::string substitute_raw(const std::string& tpl, const std::string& name) {
    std::string out;
    out.reserve(tpl.size() + name.size());
    for (size_t i = 0; i < tpl.size(); ++i) {
        if (tpl.compare(i, 6, "{name}") == 0) {
            out += name;
            i += 5;
        } else {
            out += tpl[i];
        }
    }
    return out;
}

struct Route {
    std::string base;
    std::string method;
    std::string path;
    std::string body;
    const char* headers = nullptr;
    ProbeKind kind = ProbeKind::Unsupported;
    const char* marker_free = nullptr;
    const char* marker_taken = nullptr;
    int taken_status = 0;
    int free_status = 0;
    bool follow = true;
};

Route route_from(const PlatformSpec& s) {
    Route r;
    r.base = s.base ? s.base : "";
    r.method = s.method ? s.method : "GET";
    r.path = s.path ? s.path : "";
    r.body = s.body ? s.body : "";
    r.headers = s.headers;
    r.kind = s.kind;
    r.marker_free = s.marker_free;
    r.marker_taken = s.marker_taken;
    r.taken_status = s.taken_status;
    r.free_status = s.free_status;
    return r;
}

Route route_from(const ProbeRoute& s) {
    Route r;
    r.base = s.base ? s.base : "";
    r.method = s.method ? s.method : "GET";
    r.path = s.path ? s.path : "";
    r.body = s.body ? s.body : "";
    r.headers = s.headers;
    r.kind = s.kind;
    r.marker_free = s.marker_free;
    r.marker_taken = s.marker_taken;
    r.taken_status = s.taken_status;
    r.free_status = s.free_status;
    r.follow = s.follow;
    return r;
}

class WebPlatform final : public IPlatform {
public:
    WebPlatform(const Config& cfg, const PlatformSpec& spec) : cfg_(cfg), spec_(spec) {
        routes_.push_back(route_from(spec));
        for (int i = 0; i < spec.fallback_count && spec.fallbacks; ++i) {
            routes_.push_back(route_from(spec.fallbacks[i]));
        }
        for (const auto& r : routes_) {
            http_.push_back(std::make_unique<HttpClient>(r.base, r.follow));
            auto gate = std::make_unique<RateGate>();
            gate->set_floor_per_sec(0.5);
            gates_.push_back(std::move(gate));
        }
    }

    std::string id() const override { return spec_.id; }
    bool can_claim() const override { return spec_.can_claim; }

    bool init(std::string* err) override {
        const Route& r = routes_.front();
        std::string path = r.path;
        const size_t q = path.find('?');
        if (q != std::string::npos) path.resize(q);
        const size_t brace = path.find('{');
        if (brace != std::string::npos) path.resize(brace);
        if (path.empty()) path = "/";
        return http_.front()->warmup(path, cfg_.probe_timeout_ms, err);
    }

    void warm() override {
        std::string ignored;
        init(&ignored);
    }

    Availability probe(const std::string& name, std::string* err) override {
        bool blocked = false;
        std::string last_err;
        for (size_t i = 0; i < routes_.size(); ++i) {
            std::string e;
            const Availability a = probe_route(i, name, &e);
            if (a == Availability::Free || a == Availability::Taken) {
                if (err) err->clear();
                return a;
            }
            if (a == Availability::Blocked) blocked = true;
            if (last_err.empty() || a == Availability::Blocked) last_err = e;
        }
        if (err) *err = last_err;
        return blocked ? Availability::Blocked : Availability::Unknown;
    }

    bool claim(const std::string& name, std::string* err) override {
        (void)name;
        if (err) *err = std::string(spec_.label) + " has no automated claim path";
        return false;
    }

private:
    Availability probe_route(size_t idx, const std::string& name, std::string* err) {
        Route& rt = routes_[idx];
        RateGate& gate = *gates_[idx];
        HttpClient& http = *http_[idx];

        gate.acquire();
        std::vector<std::string> headers = build_headers(rt.headers);
        for (const auto& h : cfg_.extra_headers) headers.push_back(h);

        const std::string path = substitute(rt.path, name);
        const std::string body = rt.body.empty() ? std::string() : substitute_raw(rt.body, name);
        Response r = http.request(rt.method, path, body, headers, cfg_.probe_timeout_ms);
        gate.observe(r);

        // A short retry-after is worth waiting out once before falling back.
        if (r.status == 429) {
            double wait_s = parse_rate_limit(r).retry_after_s;
            if (wait_s > 0.0 && wait_s <= 2.5) {
                std::this_thread::sleep_for(std::chrono::milliseconds(int(wait_s * 1000.0) + 100));
                r = http.request(rt.method, path, body, headers, cfg_.probe_timeout_ms);
                gate.observe(r);
            }
        }

        if (!r.err.empty()) {
            if (err) *err = r.err;
            return Availability::Unknown;
        }

        // 403/429 is a bot wall or a rate limit, not "taken".
        if (r.status == 403 || r.status == 429) {
            if (err) *err = "blocked by the platform (http " + std::to_string(r.status) + ")";
            return Availability::Blocked;
        }

        switch (rt.kind) {
            case ProbeKind::Status:
                if (r.status == rt.taken_status) return Availability::Taken;
                if (r.status == rt.free_status) return Availability::Free;
                if (r.status == 0) {
                    if (err) *err = "no response";
                    return Availability::Unknown;
                }
                if (err) *err = "unexpected http " + std::to_string(r.status);
                return Availability::Unknown;

            case ProbeKind::BodyMarker: {
                if (r.status != 200 && r.status != rt.taken_status) {
                    if (err) *err = "http " + std::to_string(r.status);
                    return Availability::Unknown;
                }
                const bool hit_free = rt.marker_free && r.body.find(rt.marker_free) != std::string::npos;
                if (hit_free) return Availability::Free;
                const bool hit_taken = rt.marker_taken && r.body.find(rt.marker_taken) != std::string::npos;
                if (hit_taken) return Availability::Taken;
                // Only a free marker declared: its absence means the name exists.
                if (rt.marker_free && !rt.marker_taken) return Availability::Taken;
                // t.me sends an invalid username to telegram.org, which carries neither marker.
                if (r.body.find("Telegram Messenger") != std::string::npos) {
                    if (err) *err = "not a valid name on this platform";
                    return Availability::Unknown;
                }
                if (err) *err = "page had no marker";
                return Availability::Unknown;
            }

            case ProbeKind::JsonArrayEmpty: {
                if (r.status != 200) {
                    if (err) *err = "http " + std::to_string(r.status);
                    return Availability::Unknown;
                }
                // Whitespace-free copy: find("[]") would match an empty roles array in a taken profile.
                std::string compact;
                compact.reserve(r.body.size());
                for (char c : r.body) {
                    if (c != ' ' && c != '\n' && c != '\r' && c != '\t') compact += c;
                }
                const bool empty = compact == "[]" || compact == "{}" ||
                                   compact.find("\"data\":[]") != std::string::npos ||
                                   compact.find("\"data\":null") != std::string::npos;
                return empty ? Availability::Free : Availability::Taken;
            }

            case ProbeKind::Unsupported:
                break;
        }
        if (err) *err = "no probe for this platform";
        return Availability::Unknown;
    }

    Config cfg_;
    PlatformSpec spec_;
    std::vector<Route> routes_;
    std::vector<std::unique_ptr<HttpClient>> http_;
    std::vector<std::unique_ptr<RateGate>> gates_;
};

} // namespace

const PlatformSpec* all_platforms(size_t* count) {
    if (count) *count = sizeof(kSpecs) / sizeof(kSpecs[0]);
    return kSpecs;
}

const PlatformSpec* find_platform(const std::string& id) {
    for (const auto& s : kSpecs) {
        if (id == s.id) return &s;
    }
    return nullptr;
}

std::unique_ptr<IPlatform> make_web_platform(const Config& cfg, const PlatformSpec& spec) {
    if (spec.kind == ProbeKind::Unsupported) return nullptr;
    if (std::strcmp(spec.id, "mojang") == 0) return make_mojang(cfg);
    if (std::strcmp(spec.id, "discord") == 0) return make_discord(cfg);
    return std::make_unique<WebPlatform>(cfg, spec);
}

std::unique_ptr<IPlatform> make_platform(const Config& cfg, const std::string& platform_id) {
    const PlatformSpec* spec = find_platform(platform_id);
    if (!spec) return nullptr;
    return make_web_platform(cfg, *spec);
}

std::vector<std::string> resolve_platforms(const Config& cfg) {
    std::vector<std::string> out;
    for (const auto& id : cfg.platforms) {
        const PlatformSpec* spec = find_platform(id);
        if (!spec || spec->kind == ProbeKind::Unsupported) continue;
        if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    }
    return out;
}

} // namespace sniper
