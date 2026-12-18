// C++20 platform.hpp ICE (Windows x64) - adapter interface
#pragma once

#include "config.hpp"
#include "http.hpp"

#include <memory>
#include <string>

namespace sniper {

enum class Availability {
    Unknown,
    Taken,
    Free,
    // Bot wall (403/429): the name may be free, we were not allowed to ask.
    Blocked,
};

class IPlatform {
public:
    virtual ~IPlatform() = default;

    virtual std::string id() const = 0;

    // False when there is no automated claim path (captcha signup, purchase).
    virtual bool can_claim() const = 0;

    virtual bool init(std::string* err) = 0;

    // Establishes the transport ahead of time so the first probe is cheap.
    virtual void warm() {}

    virtual Availability probe(const std::string& name, std::string* err) = 0;

    virtual bool claim(const std::string& name, std::string* err) = 0;
};

std::unique_ptr<IPlatform> make_discord(const Config& cfg);
std::unique_ptr<IPlatform> make_mojang(const Config& cfg);

// Returns nullptr for an unknown id or a platform with no public endpoint.
std::unique_ptr<IPlatform> make_platform(const Config& cfg, const std::string& platform_id);

// Ids listed in cfg.platforms, in order, with unknown ids dropped.
std::vector<std::string> resolve_platforms(const Config& cfg);

} // namespace sniper
