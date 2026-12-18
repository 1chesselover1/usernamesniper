// C++20 discord.cpp ICE (Windows x64) - Discord adapter
#include "platform.hpp"

#include <nlohmann/json.hpp>

namespace sniper {
namespace {

constexpr const char* kBase = "https://discord.com";
constexpr const char* kProbePath = "/api/v9/unique-username/username-attempt-unauthed";
constexpr const char* kClaimPath = "/api/v9/users/@me";
constexpr const char* kWarmPath = "/api/v9/gateway";

} // namespace

class DiscordPlatform final : public IPlatform {
public:
    explicit DiscordPlatform(const Config& cfg) : http_(kBase), cfg_(cfg) {
        if (cfg_.token.empty()) {
            const double ms = cfg_.watch_interval_ms > 0 ? double(cfg_.watch_interval_ms) : 3000.0;
            probe_gate_.set_floor_per_sec(1000.0 / ms);
        }
    }

    std::string id() const override { return "discord"; }

    bool can_claim() const override { return !cfg_.token.empty(); }

    bool init(std::string* err) override { return http_.warmup(kWarmPath, cfg_.probe_timeout_ms, err); }

    void warm() override {
        std::string ignored;
        http_.warmup(kWarmPath, cfg_.probe_timeout_ms, &ignored);
    }

    Availability probe(const std::string& name, std::string* err) override {
        probe_gate_.acquire();

        nlohmann::json body = {{"username", name}};
        auto headers = base_headers();
        headers.emplace_back("Content-Type: application/json");

        const Response r =
            http_.request("POST", kProbePath, body.dump(), headers, cfg_.probe_timeout_ms);
        probe_gate_.observe(r);

        if (!r.err.empty()) {
            if (err) *err = r.err;
            return Availability::Unknown;
        }
        if (r.status == 429) {
            if (err) *err = "probe rate limited";
            return Availability::Unknown;
        }
        if (r.status != 200) {
            if (err) *err = "probe status " + std::to_string(r.status) + " " + r.body.substr(0, 160);
            return Availability::Unknown;
        }

        try {
            const auto j = nlohmann::json::parse(r.body);
            auto it = j.find("taken");
            if (it != j.end() && it->is_boolean()) {
                return it->get<bool>() ? Availability::Taken : Availability::Free;
            }
        } catch (...) {
            // fall through
        }
        if (err) *err = "probe body unparsed";
        return Availability::Unknown;
    }

    bool claim(const std::string& name, std::string* err) override {
        if (cfg_.token.empty()) {
            if (err) *err = "no token configured";
            return false;
        }
        claim_gate_.acquire();

        nlohmann::json body = {{"username", name}};
        auto headers = base_headers();
        headers.emplace_back("Content-Type: application/json");
        headers.emplace_back("Authorization: " + cfg_.token);

        const Response r = http_.request("PATCH", kClaimPath, body.dump(), headers,
                                         cfg_.probe_timeout_ms);
        claim_gate_.observe(r);

        if (!r.err.empty()) {
            if (err) *err = r.err;
            return false;
        }
        if (r.status == 200) return true;

        if (err) {
            *err = "claim status " + std::to_string(r.status) + " " + r.body.substr(0, 240);
        }
        return false;
    }

private:
    std::vector<std::string> base_headers() const { return cfg_.extra_headers; }

    HttpClient http_;
    RateGate probe_gate_;
    RateGate claim_gate_;
    Config cfg_;
};

std::unique_ptr<IPlatform> make_discord(const Config& cfg) {
    return std::make_unique<DiscordPlatform>(cfg);
}

} // namespace sniper
