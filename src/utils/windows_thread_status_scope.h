#pragma once

#include <errno.h>
#include <windows.h>

namespace lss::ui {

struct WindowsThreadStatusScope {
    DWORD error;
    int savedErrno;
    WindowsThreadStatusScope() : error(GetLastError()), savedErrno(errno) {}
    ~WindowsThreadStatusScope() { errno = savedErrno; SetLastError(error); }
};

} // namespace lss::ui
