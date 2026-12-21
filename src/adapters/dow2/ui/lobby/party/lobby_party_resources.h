#ifndef LSS_LOBBY_PARTY_RESOURCES_H
#define LSS_LOBBY_PARTY_RESOURCES_H

namespace lss::lobby {

// The movie loads a texture URI; the party row uses its texture-root-relative path.
inline constexpr char kNeutralHeroPortraitUri[] =
    "img://DATA:UI\\Textures\\generic\\fe\\game_setup\\heroes\\hero_xs_random";
inline constexpr const char* kNeutralHeroPortraitPath =
    kNeutralHeroPortraitUri + (sizeof("img://DATA:UI\\Textures\\") - 1u);
inline constexpr char kNeutralWargearIconUri[] =
    "img://DATA:UI\\Textures\\generic\\fe\\game_load\\mp_status_random";

inline constexpr char kRandomWargearFrameUri[] =
    "img://DATA:UI\\Textures\\generic\\icon_quick_tips\\drop_wargear";
inline constexpr unsigned kRandomWargearGlyphInset = 6u;
inline constexpr unsigned kRandomWargearGlyphSize = 72u;
inline constexpr double kRandomWargearGlyphSourceSize = 140.0;

} // namespace lss::lobby
#endif
