#include "windows_display.h"

#include <cstring>
#include <cwchar>

namespace lss {
namespace win32 {
namespace {

constexpr unsigned kMaxTrackedDisplays = 16u;
constexpr UINT32 kQdcOnlyActivePaths = 2u;
constexpr UINT32 kDisplayConfigGetSourceName = 1u;
constexpr LONG kErrorInsufficientBuffer = 122L;

struct CcdPathSourceInfo {
    LUID adapterId;
    UINT32 id;
    UINT32 modeInfoIdx;
    UINT32 statusFlags;
};

struct CcdRational {
    UINT32 numerator;
    UINT32 denominator;
};

struct CcdPathTargetInfo {
    LUID adapterId;
    UINT32 id;
    UINT32 modeInfoIdx;
    UINT32 outputTechnology;
    UINT32 rotation;
    UINT32 scaling;
    CcdRational refreshRate;
    UINT32 scanLineOrdering;
    BOOL targetAvailable;
    UINT32 statusFlags;
};

struct CcdPathInfo {
    CcdPathSourceInfo sourceInfo;
    CcdPathTargetInfo targetInfo;
    UINT32 flags;
};
static_assert(sizeof(CcdPathInfo) == 72u, "CcdPathInfo must match DISPLAYCONFIG_PATH_INFO");

struct CcdModeInfo {
    UINT32 infoType;
    UINT32 id;
    LUID adapterId;
    unsigned char payload[48];
};
static_assert(sizeof(CcdModeInfo) == 64u, "CcdModeInfo must match DISPLAYCONFIG_MODE_INFO");

struct CcdDeviceInfoHeader {
    UINT32 type;
    UINT32 size;
    LUID adapterId;
    UINT32 id;
};
static_assert(sizeof(CcdDeviceInfoHeader) == 20u,
              "CcdDeviceInfoHeader must match DISPLAYCONFIG_DEVICE_INFO_HEADER");

struct CcdSourceDeviceName {
    CcdDeviceInfoHeader header;
    wchar_t viewGdiDeviceName[CCHDEVICENAME];
};
static_assert(sizeof(CcdSourceDeviceName) == 84u,
              "CcdSourceDeviceName must match DISPLAYCONFIG_SOURCE_DEVICE_NAME");

using GetDisplayConfigBufferSizesFn = LONG(WINAPI*)(UINT32, UINT32*, UINT32*);
using QueryDisplayConfigFn = LONG(WINAPI*)(UINT32, UINT32*, CcdPathInfo*, UINT32*, CcdModeInfo*, void*);
using DisplayConfigGetDeviceInfoFn = LONG(WINAPI*)(CcdDeviceInfoHeader*);

template <typename FnPtr>
bool LoadProcAddress(HMODULE module, const char* name, FnPtr* out) {
    if (!module || !name || !out) return false;
    const FARPROC proc = GetProcAddress(module, name);
    if (!proc) return false;
    std::memcpy(out, &proc, sizeof(*out));
    return *out != nullptr;
}

bool QueryActiveDisplayDeviceNames(wchar_t outNames[kMaxTrackedDisplays][CCHDEVICENAME], unsigned* outCount) {
    if (!outCount) return false;
    *outCount = 0u;

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    GetDisplayConfigBufferSizesFn getSizes = nullptr;
    QueryDisplayConfigFn queryConfig = nullptr;
    DisplayConfigGetDeviceInfoFn getDeviceInfo = nullptr;
    if (!LoadProcAddress(user32, "GetDisplayConfigBufferSizes", &getSizes) ||
        !LoadProcAddress(user32, "QueryDisplayConfig", &queryConfig) ||
        !LoadProcAddress(user32, "DisplayConfigGetDeviceInfo", &getDeviceInfo)) {
        return false;
    }

    CcdPathInfo* paths = nullptr;
    CcdModeInfo* modes = nullptr;
    UINT32 pathCount = 0u;
    UINT32 modeCount = 0u;
    bool queried = false;
    for (unsigned attempt = 0u; attempt < 3u; ++attempt) {
        pathCount = 0u;
        modeCount = 0u;
        if (getSizes(kQdcOnlyActivePaths, &pathCount, &modeCount) != ERROR_SUCCESS ||
            pathCount == 0u || pathCount > 256u || modeCount > 1024u) {
            return false;
        }
        paths = static_cast<CcdPathInfo*>(
            HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pathCount * sizeof(CcdPathInfo)));
        modes = modeCount > 0u
            ? static_cast<CcdModeInfo*>(
                  HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, modeCount * sizeof(CcdModeInfo)))
            : nullptr;
        if (!paths || (modeCount > 0u && !modes)) {
            if (paths) HeapFree(GetProcessHeap(), 0u, paths);
            if (modes) HeapFree(GetProcessHeap(), 0u, modes);
            return false;
        }
        const LONG rc = queryConfig(kQdcOnlyActivePaths, &pathCount, paths, &modeCount, modes, nullptr);
        if (rc == ERROR_SUCCESS) {
            queried = true;
            break;
        }
        HeapFree(GetProcessHeap(), 0u, paths);
        paths = nullptr;
        if (modes) {
            HeapFree(GetProcessHeap(), 0u, modes);
            modes = nullptr;
        }
        if (rc != kErrorInsufficientBuffer) return false;
    }

    unsigned uniqueCount = 0u;
    if (queried) {
        for (UINT32 i = 0u; i < pathCount; ++i) {
            CcdSourceDeviceName src{};
            src.header.type = kDisplayConfigGetSourceName;
            src.header.size = sizeof(src);
            src.header.adapterId = paths[i].sourceInfo.adapterId;
            src.header.id = paths[i].sourceInfo.id;
            if (getDeviceInfo(&src.header) != ERROR_SUCCESS || src.viewGdiDeviceName[0] == L'\0') continue;
            src.viewGdiDeviceName[CCHDEVICENAME - 1u] = L'\0';

            bool duplicate = false;
            for (unsigned j = 0u; j < uniqueCount; ++j) {
                if (_wcsicmp(outNames[j], src.viewGdiDeviceName) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate && uniqueCount < kMaxTrackedDisplays) {
                std::wcsncpy(outNames[uniqueCount], src.viewGdiDeviceName, CCHDEVICENAME - 1u);
                outNames[uniqueCount][CCHDEVICENAME - 1u] = L'\0';
                ++uniqueCount;
            }
        }
    }

    if (paths) HeapFree(GetProcessHeap(), 0u, paths);
    if (modes) HeapFree(GetProcessHeap(), 0u, modes);
    *outCount = uniqueCount;
    return queried && uniqueCount > 0u;
}

struct MonitorRecord {
    bool primary;
    RECT monitor;
    RECT work;
    wchar_t device[CCHDEVICENAME];
};

struct MonitorList {
    MonitorRecord items[kMaxTrackedDisplays];
    unsigned count;
};

BOOL CALLBACK CollectMonitorRecord(HMONITOR monitor, HDC, LPRECT, LPARAM lparam) {
    auto* const list = reinterpret_cast<MonitorList*>(lparam);
    if (list->count >= kMaxTrackedDisplays) return FALSE;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        MonitorRecord& rec = list->items[list->count++];
        rec.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0u;
        rec.monitor = info.rcMonitor;
        rec.work = info.rcWork;
        std::wcsncpy(rec.device, info.szDevice, CCHDEVICENAME - 1u);
        rec.device[CCHDEVICENAME - 1u] = L'\0';
    }
    return TRUE;
}

void CollectMonitors(MonitorList* outList) {
    *outList = {};
    EnumDisplayMonitors(nullptr, nullptr, &CollectMonitorRecord, reinterpret_cast<LPARAM>(outList));
}

bool FindMonitorInListByDevice(const MonitorList& list, const wchar_t* deviceName,
                               RECT* outWorkArea, bool* outPrimary) {
    for (unsigned i = 0u; i < list.count; ++i) {
        if (_wcsicmp(list.items[i].device, deviceName) == 0) {
            if (outWorkArea) *outWorkArea = list.items[i].work;
            if (outPrimary) *outPrimary = list.items[i].primary;
            return true;
        }
    }
    return false;
}

bool MonitorOrderLess(const MonitorRecord& a, const MonitorRecord& b) {
    if (a.primary != b.primary) return a.primary;
    if (a.monitor.left != b.monitor.left) return a.monitor.left < b.monitor.left;
    return a.monitor.top < b.monitor.top;
}

void SortMonitorsFallback(MonitorList* list) {
    for (unsigned i = 1u; i < list->count; ++i) {
        const MonitorRecord key = list->items[i];
        unsigned j = i;
        while (j > 0u && MonitorOrderLess(key, list->items[j - 1u])) {
            list->items[j] = list->items[j - 1u];
            --j;
        }
        list->items[j] = key;
    }
}

} // namespace

bool FindSecondaryMonitorWorkArea(RECT* out_work_area) {
    if (!out_work_area) return false;
    *out_work_area = {};

    MonitorList list{};
    CollectMonitors(&list);

    wchar_t names[kMaxTrackedDisplays][CCHDEVICENAME] = {};
    unsigned nameCount = 0u;
    if (QueryActiveDisplayDeviceNames(names, &nameCount)) {
        for (unsigned i = 0u; i < nameCount; ++i) {
            RECT work{};
            bool isPrimary = true;
            if (FindMonitorInListByDevice(list, names[i], &work, &isPrimary) && !isPrimary) {
                *out_work_area = work;
                return true;
            }
        }
    }

    for (unsigned i = 0u; i < list.count; ++i) {
        if (!list.items[i].primary) {
            *out_work_area = list.items[i].work;
            return true;
        }
    }
    return false;
}

bool FindDisplayWorkArea(unsigned display_number, RECT* out_work_area) {
    if (!out_work_area) return false;
    *out_work_area = {};
    if (display_number == 0u) return FindSecondaryMonitorWorkArea(out_work_area);
    if (display_number > kMaxTrackedDisplays) return false;

    MonitorList list{};
    CollectMonitors(&list);

    wchar_t names[kMaxTrackedDisplays][CCHDEVICENAME] = {};
    unsigned nameCount = 0u;
    if (QueryActiveDisplayDeviceNames(names, &nameCount)) {
        if (display_number > nameCount) return false;
        return FindMonitorInListByDevice(list, names[display_number - 1u], out_work_area, nullptr);
    }

    SortMonitorsFallback(&list);
    if (display_number <= list.count) {
        *out_work_area = list.items[display_number - 1u].work;
        return true;
    }
    return false;
}

} // namespace win32
} // namespace lss
