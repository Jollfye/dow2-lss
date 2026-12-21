#pragma once

#include <climits>
#include <cstdint>

namespace lss::dow2 {

// Storage for Localizer.dll's PE32 LocString.
struct NativeLocString { std::uint32_t words[2]; };
static_assert(sizeof(NativeLocString) == 8u);

struct NativeLocalizer {
    using Construct = void (__thiscall *)(void*);
    using Destroy = void (__thiscall *)(void*);
    using Text = const wchar_t* (__thiscall *)(const void*);
    using Lookup = bool (__stdcall *)(int, void*);
    using FormatNumber = bool (__stdcall *)(wchar_t*, unsigned, int);
    using Readable = bool (*)(unsigned, unsigned);

    static constexpr const char* kConstructExport = "??0LocString@@QAE@XZ";
    static constexpr const char* kDestroyExport = "??1LocString@@UAE@XZ";
    static constexpr const char* kTextExport = "?c_str@LocString@@QBEPB_WXZ";
    static constexpr const char* kLookupExport = "?GetString@Localizer@@SG_NHAAVLocString@@@Z";
    static constexpr const char* kNumberFormatExport = "?ConvertNumber2Localized@Localizer@@SG_NPA_WIH@Z";

    Construct construct;
    Destroy destroy;
    Text cstr;
    Lookup lookup;
    Readable readable;

    bool Copy(unsigned id, wchar_t* out, unsigned capacity) const {
        if (!out || capacity == 0u) return false;
        out[0] = L'\0';
        if (sizeof(wchar_t) != 2u || capacity < 2u || capacity > UINT_MAX / 2u ||
            !id || !construct || !destroy || !cstr || !lookup || !readable) return false;

        NativeLocString text = {};
        construct(&text);
        const auto address = lookup(static_cast<int>(id), &text)
            ? reinterpret_cast<std::uintptr_t>(cstr(&text)) : 0u;
        bool valid = false;
        if (address && address <= UINT_MAX - capacity * 2u) {
            unsigned units = 0u;
            bool surrogatePending = false;
            while (units < capacity) {
                const auto unit = address + units * 2u;
                if (!readable(static_cast<unsigned>(unit), 2u)) break;
                const wchar_t character = *reinterpret_cast<const wchar_t*>(unit);
                if (character == L'\0') {
                    valid = units != 0u && !surrogatePending;
                    break;
                }
                const auto code = static_cast<std::uint16_t>(character);
                if (surrogatePending) {
                    if (code < 0xDC00u || code > 0xDFFFu) break;
                    surrogatePending = false;
                } else if (code >= 0xD800u && code <= 0xDBFFu) {
                    surrogatePending = true;
                } else if (code >= 0xDC00u && code <= 0xDFFFu) {
                    break;
                }
                out[units++] = character;
            }
            if (valid) out[units] = L'\0';
        }
        destroy(&text);
        if (!valid) out[0] = L'\0';
        return valid;
    }
};

}  // namespace lss::dow2
