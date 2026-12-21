#pragma once

namespace lss { struct HeroGear; }
namespace lss::dow2 { struct NativeLastStandInventoryRecord; }

namespace lss::ui {

bool BuildNativeStarterGear(unsigned heroIndex, unsigned level, lss::HeroGear* starterOut,
                            lss::dow2::NativeLastStandInventoryRecord* defaultsRecordOut = nullptr,
                            const char** why = nullptr);

bool BuildNativeProjectedInventoryRecord(unsigned heroIndex, unsigned level, const lss::HeroGear& gear,
                                         lss::dow2::NativeLastStandInventoryRecord* out,
                                         const char** why = nullptr, bool localHost = false);

bool ValidateNativeDetachedHostLoadout(const void*, unsigned heroIndex, unsigned level,
                                       const lss::HeroGear& candidate);

bool ValidateNativeDetachedLoadout(const void*, unsigned heroIndex, unsigned level,
                                   const lss::HeroGear& candidate);

bool EnsureNativeHeroGearCells(unsigned heroIndex, unsigned heroPbg, unsigned level, lss::HeroGear* gear);

}  // namespace lss::ui
