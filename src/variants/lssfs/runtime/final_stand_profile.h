#ifndef LSS_FINAL_STAND_PROFILE_H
#define LSS_FINAL_STAND_PROFILE_H

#include <windows.h>

namespace lss {
namespace final_stand {

constexpr wchar_t kModuleName[] = L"LSSFS";
constexpr wchar_t kProfilerPath[] = L"Profiler.dll";
constexpr wchar_t kLastStandPatchPath[] = L"LSSFS\\fsmods\\LastStandPatch.dll";
constexpr wchar_t kRuntimePath[] = L"LSSFS\\fsmods\\LSSFS.dll";

enum class HostStatus : DWORD {
    DifferentExecutable,
    DifferentMod,
    UnexpectedRuntimeLocation,
    NativeModulesUnavailable,
    AddOnArchiveUnavailable,
    FinalStandHostObserved,
    AddOnDescriptorInactive,
    IncompatibleNativeBuild,
    AddOnConfigInactive,
    AddOnPatchUnavailable,
};

enum class FinalStandCompatibility {
    UnsupportedGame,
    NotInstalled,
    Verified,
    UpdatedVersion,
};

bool IsValidPe32DllFile(HANDLE file, unsigned* byte_count_out = nullptr);
bool FilesMatchByContent(const wchar_t* first_path, const wchar_t* second_path, bool require_pe32_dll = false);
FinalStandCompatibility InspectFinalStandInstallation(const wchar_t* executable,
                                                      char (*verifiedImageSha256)[65] = nullptr);
bool IsSupportedFinalStandBuild(const wchar_t* executable, char (*verifiedImageSha256)[65] = nullptr);
HostStatus CheckFinalStandMount(const wchar_t* executable);
bool HasLocalFinalStandMission(const wchar_t* executable);
const char* FindLocalScenarioKey(const char* lobbyMapKey);
const char* ResolveLocalScenario(const wchar_t* executable, const char* lobbyMapKey);
bool ReadFinalStandDescriptorVersion(const wchar_t* executable, char (&versionOut)[16]);

} // namespace final_stand
} // namespace lss
#endif
