#ifndef LSS_UTILS_WINDOWS_DISPLAY_H
#define LSS_UTILS_WINDOWS_DISPLAY_H

#include <windows.h>

namespace lss {
namespace win32 {

// Returns the work area (`rcWork`) of the 1-based Windows Settings display number
// (1..16), or the first non-primary monitor when `display_number == 0`.
bool FindDisplayWorkArea(unsigned display_number, RECT* out_work_area);

// Returns the work area of the first non-primary monitor, or false if none exists.
bool FindSecondaryMonitorWorkArea(RECT* out_work_area);

} // namespace win32
} // namespace lss

#endif
