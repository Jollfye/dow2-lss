#include "final_stand_host.h"
#include "../match/host/final_stand_native_map_stage.h"
#include "../wargear/final_stand_party_wargear.h"
#include "../../../adapters/dow2/runtime/game_image/verified_game_image.h"

#include <shellapi.h>
#include <wchar.h>

namespace lss {
namespace final_stand {

bool IsFinalStandLaunch(int count, const wchar_t* const* arguments) {
    bool found = false;
    for (int index = 1; index < count; ++index) {
        if (_wcsicmp(arguments[index], L"-modname") != 0) continue;
        if (found || index + 1 == count || _wcsicmp(arguments[index + 1], kModuleName) != 0)
            return false;
        found = true;
        ++index;
    }
    return found;
}

bool IsInGameDirectory(const wchar_t* executable, const wchar_t* file, const wchar_t* relative) {
    const wchar_t* separator = wcsrchr(executable, L'\\');
    if (!separator) return false;
    const size_t directoryLength = separator - executable + 1;
    return wcslen(file) > directoryLength && _wcsnicmp(executable, file, directoryLength) == 0 &&
           _wcsicmp(file + directoryLength, relative) == 0;
}

namespace {

HMODULE runtimeImage = nullptr;
INIT_ONCE nativeBuildCheck = INIT_ONCE_STATIC_INIT;
bool supportedNativeBuild = false;
runtime::VerifiedGameImage verifiedGameImage = {};
volatile LONG mountProofReady = 0;

bool ModuleFileName(HMODULE module, wchar_t (&path)[MAX_PATH]) {
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    return length > 0 && length < MAX_PATH;
}

bool NativeModuleAt(HMODULE module, const wchar_t* game, const wchar_t* relative) {
    wchar_t path[MAX_PATH];
    return module && ModuleFileName(module, path) && IsInGameDirectory(game, path, relative);
}

BOOL CALLBACK CheckNativeBuildOnce(PINIT_ONCE, PVOID executable, PVOID*) {
    HMODULE game = GetModuleHandleW(nullptr);
    supportedNativeBuild = game && IsSupportedFinalStandBuild(
        static_cast<const wchar_t*>(executable), &verifiedGameImage.sha256);
    if (supportedNativeBuild) {
        verifiedGameImage.module = game;
        verifiedGameImage.image_base = reinterpret_cast<ULONG_PTR>(game);
    }
    return TRUE;
}

HostStatus InspectHost() {
    wchar_t game[MAX_PATH];
    if (!ModuleFileName(nullptr, game)) return HostStatus::DifferentExecutable;
    wchar_t* basename = wcsrchr(game, L'\\');
    if (!basename || _wcsicmp(basename + 1, L"DOW2.exe") != 0) return HostStatus::DifferentExecutable;

    int argumentCount = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (!arguments) return HostStatus::DifferentMod;
    const bool finalStand = IsFinalStandLaunch(argumentCount, arguments);
    LocalFree(arguments);
    if (!finalStand) return HostStatus::DifferentMod;

    if (!NativeModuleAt(runtimeImage, game, kRuntimePath))
        return HostStatus::UnexpectedRuntimeLocation;
    if (!NativeModuleAt(GetModuleHandleW(kProfilerPath), game, kProfilerPath) ||
        !NativeModuleAt(GetModuleHandleW(L"LastStandPatch.dll"), game, kLastStandPatchPath))
        return HostStatus::NativeModulesUnavailable;

    // The first fully loaded native host establishes a build identity for this
    // process, including the pinned upstream data. The mounted descriptor and
    // add-on archive are checked separately on each query.
    if (!InitOnceExecuteOnce(&nativeBuildCheck, CheckNativeBuildOnce, game, nullptr) || !supportedNativeBuild)
        return HostStatus::IncompatibleNativeBuild;
    const HostStatus status = CheckFinalStandMount(game);
    InterlockedExchange(&mountProofReady, status == HostStatus::FinalStandHostObserved ? 1 : 0);
    return status;
}

} // namespace

HMODULE RuntimeModule() {
    return runtimeImage;
}

bool FinalStandHostActive() {
    if (InterlockedCompareExchange(&mountProofReady, 0, 0) != 0 &&
        verifiedGameImage.module != nullptr &&
        GetModuleHandleW(nullptr) == verifiedGameImage.module) {
        return true;
    }
    return InspectHost() == HostStatus::FinalStandHostObserved;
}

} // namespace final_stand
} // namespace lss

bool lss::runtime::GetVerifiedGameImage(VerifiedGameImage* out) {
    if (!out) return false;
    *out = {};
    if (InterlockedCompareExchange(&final_stand::mountProofReady, 0, 0) != 0 &&
        final_stand::verifiedGameImage.module != nullptr &&
        GetModuleHandleW(nullptr) == final_stand::verifiedGameImage.module) {
        *out = final_stand::verifiedGameImage;
        return true;
    }
    if (!final_stand::FinalStandHostActive()) return false;
    *out = final_stand::verifiedGameImage;
    return true;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE image, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        lss::final_stand::runtimeImage = image;
        DisableThreadLibraryCalls(image);
        lss::final_stand::StartHostWargearPresentation();
    } else if (reason == DLL_PROCESS_DETACH) {
        lss::final_stand::CleanupStagedNativeFinalStandMapOnProcessDetach(reserved != nullptr);
    }
    return TRUE;
}

extern "C" __declspec(dllexport) DWORD WINAPI LssFsQueryHostStatusV1() {
    return static_cast<DWORD>(lss::final_stand::InspectHost());
}
