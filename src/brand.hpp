// C++20 brand.hpp ICE (Windows x64) - brand strings
#pragma once

namespace ice {

inline constexpr const char* kName = "ICE";
// The separator is a real bullet (U+2022, bytes E2 80 A2), not the word dot.
inline constexpr const char* kTagline = "ice reborn sniper \xE2\x80\xA2 discord.gg/icereborn";
inline constexpr const char* kShort = "ice reborn sniper";
inline constexpr const char* kDiscord = "discord.gg/icereborn";
inline constexpr const char* kLink = "https://discord.gg/7UVQMNPBvq";
inline constexpr const char* kVersion = "1.0.0";

// Invite text plus destination, printed together so a copied line still leads somewhere.
inline constexpr const char* kInvitePair = "discord.gg/icereborn  https://discord.gg/7UVQMNPBvq";

} // namespace ice
