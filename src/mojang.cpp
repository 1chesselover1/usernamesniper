// C++20 mojang.cpp ICE (Windows x64) - Mojang profile-name adapter
#include "platform.hpp"

namespace sniper {
namespace {

constexpr const char* kBase = "https://api.mojang.com";
constexpr const char* kProfilePath = "/users/profiles/minecraft/";
// Second official host for the same lookup, used when the first is limited.
constexpr const char* kAltBase = "https://api.minecraftservices.com";
constexpr const char* kAltPath = "/minecraft/profile/lookup/name/";

// Roughly 600 requests per 10 minutes per IP. This floor stays inside it.
constexpr double kFloorRps = 0.9;

} // namespace

class MojangPlatform final : public IPlatform {
public:
    explicit MojangPlatform(const Config& cfg)
        : http_(kBase), alt_(kAltBase), cfg_(cfg) {
        gate_.set_floor_per_sec(kFloorRps);
        alt_gate_.set_floor_per_sec(kFloorRps);
    }

    std::string id() const override { return "mojang"; }

    // Signing up needs a captcha and a purchase path, so this is watch only.
    bool can_claim() const override { return false; }

    bool init(std::string* err) override { return http_.warmup("/", cfg_.probe_timeout_ms, err); }

    void warm() override {
        std::string ignored;
        http_.warmup("/", cfg_.probe_timeout_ms, &ignored);
    }

    Availability probe(const std::string& name, std::string* err) override {
        const std::string enc = url_encode(name);
        std::string e1;
        const Availability a =
            ask(http_, gate_, std::string(kProfilePath) + enc, cfg_.probe_timeout_ms, &e1);
        if (a != Availability::Unknown) {
            if (err) err->clear();
            return a;
        }

        std::string e2;
        const Availability b =
            ask(alt_, alt_gate_, std::string(kAltPath) + enc, cfg_.probe_timeout_ms, &e2);
        if (b != Availability::Unknown) {
            if (err) err->clear();
            return b;
        }
        if (err) *err = e2.empty() ? e1 : e2;
        return Availability::Unknown;
    }

    bool claim(const std::string& name, std::string* err) override {
        (void)name;
        if (err) *err = "mojang has no automated claim path";
        return false;
    }

private:
    static Availability ask(HttpClient& http, RateGate& gate, const std::string& path,
                            int timeout_ms, std::string* err) {
        gate.acquire();
        const Response r = http.request("GET", path, "", {}, timeout_ms);
        gate.observe(r);
        if (r.status == 200) return Availability::Taken;
        if (r.status == 204 || r.status == 404) return Availability::Free;
        if (!r.err.empty()) {
            if (err) *err = r.err;
            return Availability::Unknown;
        }
        if (r.status == 403 || r.status == 429) {
            if (err) *err = "rate limited";
            return Availability::Unknown;
        }
        if (err) *err = "probe status " + std::to_string(r.status);
        return Availability::Unknown;
    }

    HttpClient http_;
    HttpClient alt_;
    RateGate gate_;
    RateGate alt_gate_;
    Config cfg_;
};

std::unique_ptr<IPlatform> make_mojang(const Config& cfg) {
    return std::make_unique<MojangPlatform>(cfg);
}

} // namespace sniper
