#pragma once

struct LssSessionStateV1;

namespace lss::ui {

struct LocalMatchMapEvent;

struct NativeLocalMapEnvironment {
    const unsigned& imageBase;
    unsigned preferredImageBase;
    unsigned (*expectedVtable)();
    bool (*readSession)(LssSessionStateV1*);
};

const NativeLocalMapEnvironment& NativeLocalMapBindings();

bool CaptureNativeLocalMapSelection(unsigned form, unsigned generation);
void ApplyNativeLocalMapSelection(const char* trigger);
void TryLocalMapSetter(const char* trigger);
bool SuppressLocalMapReentrantTick();
bool LocalMatchMapSetterPending();

}  // namespace lss::ui
