#pragma once

struct LssSessionSlotV1;

namespace lss::ui {

bool NativeCustomEffectiveDefaultTuple(unsigned slot, const LssSessionSlotV1* tuple);
bool FillEffectiveNativeCustomDefault(unsigned slot, LssSessionSlotV1* tuple);
bool FillFreshCustomIdentityOnly(unsigned slot, LssSessionSlotV1* tuple);
bool FreshCustomIdentityOnlyTuple(unsigned slot, const LssSessionSlotV1* tuple);
bool NativeCustomSavedLoadoutValid(unsigned slot, unsigned hero, unsigned level,
                                  const unsigned* gear, unsigned gearCount, const char** why);
void RefreshFreshCustomDefaultIdentityValue();
void RefreshNativeCustomDefaultValues(unsigned globalMode, const unsigned kinds[2],
                                      const unsigned levels[2]);

}  // namespace lss::ui
