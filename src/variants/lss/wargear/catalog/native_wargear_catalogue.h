#pragma once

#include "../../runtime/game_image/native_read_failure.h"

namespace lss::ui {

struct NativeHeroCatalogueView;

bool ResolveNativeWargearFilenameGetter(unsigned* getterOut, unsigned* moduleBaseOut,
                                         const char** refusalOut);
int NativeCurrentHeroBlueprint(unsigned pbg, const char** refusalOut = nullptr);
bool NativeDefaultLastStandContext();
bool NativeDefaultPreflight(unsigned hero, NativeHeroCatalogueView* out, const char** refusalOut = nullptr);
bool NativeDefaultCurrentHero(unsigned hero, unsigned* pbgOut, const char** refusalOut = 0);

bool NativeCustomLoadoutValid(unsigned heroIndex, unsigned level,
                              const unsigned* gear, unsigned gearCount, const char** why,
                              const unsigned* gearCells = nullptr);

bool NativeHostLoadoutValid(unsigned hero, unsigned level, const unsigned* gear, unsigned count,
                            const char** why, const unsigned* cells);
bool StandalonePrestigeLoadoutAllowed(unsigned hero, const unsigned* gear, unsigned count,
                                     bool localHost, unsigned* earnedRank);

inline constexpr unsigned kNativeWargearPropertyTag = 0x01301A8Cu;

struct NativeHeroCatalogueView {
    unsigned sim, impl, heroPbg, tuning, leveling, heroLeveling, catalogue, factory;
};

// Read-only access to the native manager's property bags and catalogue vectors.
class NativeWargearCatalogue {
public:
    using ResolveAddress = unsigned (*)(unsigned);
    using CheckRange = bool (*)(unsigned, unsigned);

    constexpr NativeWargearCatalogue(ResolveAddress resolveAddress, CheckRange readable, CheckRange executable)
        : resolveAddress_(resolveAddress), readable_(readable), executable_(executable) {}

    bool ReadVector(unsigned header, unsigned stride, unsigned limit,
                    unsigned* beginOut, unsigned* countOut, unsigned capacityOffset = 8u,
                    NativeReadFailure* failure = nullptr) const;
    bool ReadProperty(unsigned pbg, unsigned type, unsigned key, unsigned* out,
                      NativeReadFailure* failure = nullptr) const;
    bool FindOwnedGroup(unsigned impl, unsigned type, unsigned id, unsigned* out,
                        NativeReadFailure* failure = nullptr) const;
    bool HasExpectedShape(unsigned catalogue, unsigned ordinalCount) const;
    bool HasWargearDefinition(unsigned item, NativeReadFailure* failure = nullptr) const;
    bool ReadHeroView(NativeHeroCatalogueView& env, unsigned ordinalCount, const char** refusalOut) const;

private:
    bool ValidHeroFactoryEntry(unsigned entry) const;

    ResolveAddress resolveAddress_;
    CheckRange readable_;
    CheckRange executable_;
};

extern const NativeWargearCatalogue kNativeWargearCatalogue;

}  // namespace lss::ui
