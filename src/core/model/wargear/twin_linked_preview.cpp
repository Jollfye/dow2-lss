#include "twin_linked_preview.h"

#include "../heroes/blueprint_identity.h"

namespace lss {
namespace {

constexpr const char kStockNwiOffhand[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/networked_weapon_interface";
constexpr const char kFinalStandNwiOffhand[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/networked_weapon_interface";

enum class OffhandEdition { None, Stock, FinalStand };

struct SecondaryMapping {
    const char* mainhand;
    const char* stockSecondary;
    const char* finalStandSecondary;
};

constexpr const char kStockFlamerSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer_secondary";
constexpr const char kFsFlamerSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/flamer_secondary";

constexpr const char kStockAirburstSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/airbursting_frag_secondary";
constexpr const char kFsAirburstSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/airbursting_frag_secondary";

constexpr const char kStockBurstSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon_secondary";
constexpr const char kFsBurstSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/burst_cannon_secondary";

constexpr const char kStockFusionSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster_secondary";
constexpr const char kFsFusionSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/fusion_blaster_secondary";

constexpr const char kStockPlasmaX02Secondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02_secondary";
constexpr const char kFsPlasmaX02Secondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_x02_secondary";

constexpr const char kStockPlasmaDefaultSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default_secondary";
constexpr const char kFsPlasmaDefaultSecondary[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_default_secondary";

constexpr SecondaryMapping kSecondaryMappings[] = {
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/flamer",
     kStockFlamerSecondary, kFsFlamerSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/flamer",
     kStockFlamerSecondary, kFsFlamerSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/flamer_heavy",
     kStockFlamerSecondary, kFsFlamerSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/flamer",
     kStockFlamerSecondary, kFsFlamerSecondary},

    {"wargear/wargear/core/race_tau/weapon_ranged/survive/airbursting_frag",
     kStockAirburstSecondary, kFsAirburstSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/airbursting_frag",
     kStockAirburstSecondary, kFsAirburstSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/airbursting_frag",
     kStockAirburstSecondary, kFsAirburstSecondary},

    {"wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon",
     kStockBurstSecondary, kFsBurstSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/burst_cannon",
     kStockBurstSecondary, kFsBurstSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/burst_cannon",
     kStockBurstSecondary, kFsBurstSecondary},

    {"wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster",
     kStockFusionSecondary, kFsFusionSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/fusion_blaster",
     kStockFusionSecondary, kFsFusionSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/fusion_blaster_cannon",
     kStockFusionSecondary, kFsFusionSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/fusion_blaster",
     kStockFusionSecondary, kFsFusionSecondary},

    {"wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02",
     kStockPlasmaX02Secondary, kFsPlasmaX02Secondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/plasma_rifle_x02",
     kStockPlasmaX02Secondary, kFsPlasmaX02Secondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/plasma_rifle_x03",
     kStockPlasmaX02Secondary, kFsPlasmaX02Secondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/plasma_rifle_x02",
     kStockPlasmaX02Secondary, kFsPlasmaX02Secondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/plasma_rifle_x03",
     kStockPlasmaX02Secondary, kFsPlasmaX02Secondary},

    {"wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default",
     kStockPlasmaDefaultSecondary, kFsPlasmaDefaultSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/plasma_rifle_default",
     kStockPlasmaDefaultSecondary, kFsPlasmaDefaultSecondary},
    {"wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/plasma_rifle_default",
     kStockPlasmaDefaultSecondary, kFsPlasmaDefaultSecondary},
};

OffhandEdition ClassifyOffhand(const char* blueprint) {
    if (!blueprint || !*blueprint) return OffhandEdition::None;
    if (SameBlueprint(blueprint, kStockNwiOffhand)) return OffhandEdition::Stock;
    if (SameBlueprint(blueprint, kFinalStandNwiOffhand)) return OffhandEdition::FinalStand;
    return OffhandEdition::None;
}

const SecondaryMapping* FindSecondaryMapping(const char* primaryBlueprint) {
    if (!primaryBlueprint || !*primaryBlueprint) return nullptr;
    for (size_t i = 0u; i < sizeof(kSecondaryMappings) / sizeof(kSecondaryMappings[0]); ++i) {
        if (SameBlueprint(primaryBlueprint, kSecondaryMappings[i].mainhand)) return &kSecondaryMappings[i];
    }
    return nullptr;
}

} // namespace

bool IsTwinLinkedOffhandBlueprint(const char* blueprint) {
    return ClassifyOffhand(blueprint) != OffhandEdition::None;
}

bool ResolveTwinLinkedPreviewSecondary(const char* primaryBlueprint,
                                       const char* offhandBlueprint,
                                       TwinLinkedPreviewCandidate* out) {
    if (!out) return false;
    *out = {};
    const OffhandEdition edition = ClassifyOffhand(offhandBlueprint);
    if (edition == OffhandEdition::None) return false;
    const SecondaryMapping* mapping = FindSecondaryMapping(primaryBlueprint);
    if (!mapping) return false;
    if (edition == OffhandEdition::FinalStand) {
        out->primary = mapping->finalStandSecondary;
        out->fallback = mapping->stockSecondary;
    } else {
        out->primary = mapping->stockSecondary;
        out->fallback = nullptr;
    }
    return true;
}

bool ResolveTwinLinkedPreviewSecondaryFromLoadout(const char* const* equippedBlueprints,
                                                  size_t count,
                                                  TwinLinkedPreviewCandidate* out) {
    if (!out) return false;
    *out = {};
    if (!equippedBlueprints || count == 0u) return false;
    const char* offhand = nullptr;
    const char* primary = nullptr;
    for (size_t i = 0u; i < count; ++i) {
        const char* item = equippedBlueprints[i];
        if (!item || !*item) continue;
        if (!offhand && IsTwinLinkedOffhandBlueprint(item)) offhand = item;
        else if (!primary && FindSecondaryMapping(item)) primary = item;
    }
    if (!offhand || !primary) return false;
    return ResolveTwinLinkedPreviewSecondary(primary, offhand, out);
}

} // namespace lss
