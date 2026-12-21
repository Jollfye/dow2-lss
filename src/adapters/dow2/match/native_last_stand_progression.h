#ifndef LSS_NATIVE_LAST_STAND_PROGRESSION_H
#define LSS_NATIVE_LAST_STAND_PROGRESSION_H

namespace lss::dow2 {

using OwnsNativeLocalLastStandMatch = bool (*)(unsigned image);

enum class NativeLastStandProgressionScope {
    EventsAndDebrief,
    EntireLocalMatch
};

// Install from the owning Start thread before the debrief can execute.
// A profile save may belong to the completed local match after its world is gone.
bool PrepareNativeLocalLastStandProgression(
    unsigned image, OwnsNativeLocalLastStandMatch ownsMatch,
    NativeLastStandProgressionScope scope = NativeLastStandProgressionScope::EventsAndDebrief,
    OwnsNativeLocalLastStandMatch ownsProfileSave = nullptr);
bool NativeLocalLastStandProgressionReady(
    unsigned image, OwnsNativeLocalLastStandMatch ownsMatch,
    NativeLastStandProgressionScope scope = NativeLastStandProgressionScope::EventsAndDebrief,
    OwnsNativeLocalLastStandMatch ownsProfileSave = nullptr);

} // namespace lss::dow2

#endif
