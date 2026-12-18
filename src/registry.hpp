// C++20 registry.hpp ICE (Windows x64) - platform table and generic web probe
#pragma once

#include "config.hpp"
#include "platform.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace sniper {

enum class ProbeKind {
    Status,         // taken_status / free_status decide
    BodyMarker,     // marker_free / marker_taken in the body
    JsonArrayEmpty, // 200 with an empty json array means free
    Unsupported,    // no public endpoint; never probed
};

// One way to ask a platform about a name.
struct ProbeRoute {
    const char* base;
    const char* method;
    const char* path;       // may contain {name}
    const char* body;       // may contain {name}, or nullptr
    const char* headers;    // "K: V|K: V" or nullptr
    ProbeKind kind;
    const char* marker_free;
    const char* marker_taken;
    int taken_status;
    int free_status;
    // False on routes where a redirect lands on a login page: following it
    // would turn "not found" into a 200 and read a free name as taken.
    bool follow = true;
};

struct PlatformSpec {
    const char* id;
    const char* label;      // what the UI shows
    const char* base;       // primary route, scheme://host
    const char* method;
    const char* path;
    const char* body;
    const char* headers;
    ProbeKind kind;
    const char* marker_free;
    const char* marker_taken;
    int taken_status;
    int free_status;
    bool can_claim;
    const char* note;       // one short line for the UI, may be empty
    const ProbeRoute* fallbacks; // tried in order when the primary is blocked or errors
    int fallback_count;
};

const PlatformSpec* all_platforms(size_t* count);
const PlatformSpec* find_platform(const std::string& id);

// Returns nullptr for Unsupported.
std::unique_ptr<IPlatform> make_web_platform(const Config& cfg, const PlatformSpec& spec);

} // namespace sniper
