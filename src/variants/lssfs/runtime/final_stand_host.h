#ifndef LSS_FINAL_STAND_HOST_H
#define LSS_FINAL_STAND_HOST_H

#include "final_stand_profile.h"

namespace lss {
namespace final_stand {

bool IsFinalStandLaunch(int count, const wchar_t* const* arguments);
bool IsInGameDirectory(const wchar_t* executable, const wchar_t* file, const wchar_t* relative);

} // namespace final_stand
} // namespace lss

extern "C" DWORD WINAPI LssFsQueryHostStatusV1();

namespace lss::final_stand {

HMODULE RuntimeModule();
bool FinalStandHostActive();

} // namespace lss::final_stand

#endif
