#include "native_message_box.h"

#include "../../runtime/game_image/native_memory_guard.h"
#include "../localization/native_localizer.h"
#include "../localization/native_localizer_import.h"

#include <windows.h>

#include <climits>
#include <cstdint>

namespace lss::dow2 {
namespace {

constexpr unsigned kExpectedImageBase = 0x00400000u;

// Paired k*Va / k*Bytes constants discovered by tests/packaging/test_native_hooks.py.
// Verified in DOW2.exe (SHA-256 4CE6423D...):
//   0x00451E56: FEMessageBoxManager::FEMessageBoxManager vtable writes (12 bytes)
//               Primary (+0x00) = 0x01090B80, BaseSFEManager (+0x0C) = 0x01090B94.
const unsigned kFeMessageBoxCtorVtableVa = 0x00451E56u;
const unsigned char kFeMessageBoxCtorVtableBytes[12] = {
    0xC7, 0x06, 0x80, 0x0B, 0x09, 0x01,  // mov dword ptr [esi], 0x01090B80
    0xC7, 0x07, 0x94, 0x0B, 0x09, 0x01,  // mov dword ptr [edi], 0x01090B94
};

//   0x0045A3CD: ScaleformFrontEnd GetMessageBoxManager (29 bytes)
const unsigned kGetMessageBoxManagerVa = 0x0045A3CDu;
const unsigned char kGetMessageBoxManagerBytes[29] = {
    0x8B, 0x0D, 0x88, 0x50, 0x33, 0x01,  // mov ecx, [0x01335088]
    0x57,                                // push edi
    0x8B, 0x3D, 0xD0, 0xB7, 0x2B, 0x01,  // mov edi, [0x012BB7D0]
    0xE8, 0x41, 0x5D, 0x22, 0x00,        // call 0x00680120
    0x8D, 0x48, 0xF4,                    // lea ecx, [eax-0x0C]
    0xF7, 0xD8,                          // neg eax
    0x1B, 0xC0,                          // sbb eax, eax
    0x23, 0xC1,                          // and eax, ecx
    0x5F,                                // pop edi
    0xC3,                                // ret
};

//   0x00AD5FE0: ScaleformMessageBoxManager::ShowOkMessageBox (52 bytes)
//   Calling convention: esi = mgr, stack args (title*, body*, btn1=0, btn2=3), ret 0x10.
const unsigned kShowOkMessageBoxVa = 0x00AD5FE0u;
const unsigned char kShowOkMessageBoxBytes[52] = {
    0x51,                                // push ecx
    0x83, 0xEC, 0x08,                    // sub esp, 8
    0x8B, 0xC4,                          // mov eax, esp
    0x56,                                // push esi
    0xB9, 0x80, 0xF6, 0x7A, 0x00,        // mov ecx, 0x007AF680 (no-op callback)
    0xE8, 0x0F, 0x75, 0x9F, 0xFF,        // call 0x004CD500
    0x8B, 0x44, 0x24, 0x20,              // mov eax, [esp+0x20] (btn2)
    0x8B, 0x4C, 0x24, 0x1C,              // mov ecx, [esp+0x1C] (btn1)
    0x8B, 0x54, 0x24, 0x18,              // mov edx, [esp+0x18] (body)
    0x83, 0xC4, 0x04,                    // add esp, 4
    0x6A, 0x00,                          // push 0
    0x50,                                // push eax
    0x8B, 0x44, 0x24, 0x18,              // mov eax, [esp+0x18] (title)
    0x51,                                // push ecx
    0x52,                                // push edx
    0x50,                                // push eax
    0x56,                                // push esi
    0xE8, 0x10, 0x00, 0x00, 0x00,        // call 0x00AD6020
    0x59,                                // pop ecx
    0xC2, 0x10, 0x00,                    // ret 0x10
};

constexpr unsigned kFeMessageBoxCtorVtableRva = kFeMessageBoxCtorVtableVa - kExpectedImageBase;
constexpr unsigned kGetMessageBoxManagerRva = kGetMessageBoxManagerVa - kExpectedImageBase;
constexpr unsigned kShowOkMessageBoxRva = kShowOkMessageBoxVa - kExpectedImageBase;
constexpr unsigned kFrontEndRegistryGlobalRva = 0x00F35088u;
constexpr unsigned kMessageBoxMovieKeyRva = 0x00EBB7D0u;
// Front-end message box manager (.?AVFEMessageBoxManager@@) vtables written at 0x00451E56.
// Note: 0x0111A014 / 0x0111A02C belong to BindingInGameMessageBoxManager (in-match only).
constexpr unsigned kFeMessageBoxPrimaryVtableRva = 0x00C90B80u;
constexpr unsigned kFeMessageBoxSubobjectVtableRva = 0x00C90B94u;
constexpr unsigned kLocalizerConstructWideImportRva = 0x00B874A0u;
constexpr unsigned kLocalizerDestroyImportRva = 0x00B87510u;
constexpr const char* kLocalizerConstructWideExport = "??0LocString@@QAE@PB_W@Z";

bool BytesMatchAt(unsigned va, const unsigned char* expected, unsigned len) {
    if (!va || !expected || !len || !native_memory::RangeReadable(va, len)) return false;
    const auto* actual = reinterpret_cast<const unsigned char*>(va);
    for (unsigned i = 0u; i < len; ++i) {
        if (actual[i] != expected[i]) return false;
    }
    return true;
}

} // namespace

bool NativeOkMessageBoxPinsOk(unsigned imageBase) {
    if (imageBase != kExpectedImageBase) return false;
    const unsigned ctorPinVa = imageBase + kFeMessageBoxCtorVtableRva;
    const unsigned getMgrVa = imageBase + kGetMessageBoxManagerRva;
    const unsigned showVa = imageBase + kShowOkMessageBoxRva;
    return native_memory::PageExecutableInImage(ctorPinVa, imageBase) &&
           native_memory::PageExecutableInImage(getMgrVa, imageBase) &&
           native_memory::PageExecutableInImage(showVa, imageBase) &&
           BytesMatchAt(ctorPinVa, kFeMessageBoxCtorVtableBytes, sizeof(kFeMessageBoxCtorVtableBytes)) &&
           BytesMatchAt(getMgrVa, kGetMessageBoxManagerBytes, sizeof(kGetMessageBoxManagerBytes)) &&
           BytesMatchAt(showVa, kShowOkMessageBoxBytes, sizeof(kShowOkMessageBoxBytes));
}

bool IsValidFrontEndMessageBoxManagerVtables(unsigned imageBase,
                                             unsigned primaryVtable,
                                             unsigned subobjectVtable,
                                             unsigned queueSentinel) {
    if (!imageBase || !queueSentinel) return false;
    if (imageBase > UINT_MAX - kFeMessageBoxSubobjectVtableRva) return false;
    return primaryVtable == imageBase + kFeMessageBoxPrimaryVtableRva &&
           subobjectVtable == imageBase + kFeMessageBoxSubobjectVtableRva;
}

bool ShowNativeOkMessageBox(unsigned imageBase, const wchar_t* title, const wchar_t* body) {
    if (!title || title[0] == L'\0' || !body || body[0] == L'\0') return false;
    if (!NativeOkMessageBoxPinsOk(imageBase)) return false;

    unsigned frontEndRegistry = 0u;
    unsigned movieKey = 0u;
    if (!native_memory::ReadNativeWord(imageBase + kFrontEndRegistryGlobalRva, &frontEndRegistry) ||
        !frontEndRegistry ||
        !native_memory::ReadNativeWord(imageBase + kMessageBoxMovieKeyRva, &movieKey) ||
        static_cast<int>(movieKey) < 0) {
        return false;
    }

    const HMODULE localizer = GetModuleHandleW(L"Localizer.dll");
    using ConstructWideFn = void (__thiscall *)(void*, const wchar_t*);
    const auto constructWide = reinterpret_cast<ConstructWideFn>(ReadNativeLocalizerImport(
        imageBase, kLocalizerConstructWideImportRva, localizer, kLocalizerConstructWideExport));
    const auto destroy = reinterpret_cast<NativeLocalizer::Destroy>(ReadNativeLocalizerImport(
        imageBase, kLocalizerDestroyImportRva, localizer, NativeLocalizer::kDestroyExport));
    if (!constructWide || !destroy) return false;

    using GetMessageBoxManagerFn = void* (__cdecl *)();
    void* const mgrPtr = reinterpret_cast<GetMessageBoxManagerFn>(
        imageBase + kGetMessageBoxManagerRva)();
    if (!mgrPtr) return false;

    const unsigned mgr = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(mgrPtr));
    unsigned vtable0 = 0u;
    unsigned vtable1 = 0u;
    unsigned queueSentinel = 0u;
    if (!native_memory::ReadNativeWord(mgr + 0x00u, &vtable0) ||
        !native_memory::ReadNativeWord(mgr + 0x0Cu, &vtable1) ||
        !native_memory::ReadNativeWord(mgr + 0x04u, &queueSentinel) ||
        !IsValidFrontEndMessageBoxManagerVtables(imageBase, vtable0, vtable1, queueSentinel)) {
        return false;
    }

    NativeLocString titleLoc = {};
    NativeLocString bodyLoc = {};
    constructWide(&titleLoc, title);
    constructWide(&bodyLoc, body);

    unsigned showFn = imageBase + kShowOkMessageBoxRva;
    unsigned mgrReg = mgr;
    unsigned titleReg = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(&titleLoc));
    unsigned bodyReg = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(&bodyLoc));

    // Register-only operands avoid %esp-relative addressing hazards after pushl.
    // Button 2 = 3 ("Okay", UCS 9051095), Button 1 = 0 (none); callee returns ret 0x10.
    __asm__ __volatile__(
        "pushl %%esi\n\t"
        "movl %1, %%esi\n\t"
        "pushl $3\n\t"
        "pushl $0\n\t"
        "pushl %3\n\t"
        "pushl %2\n\t"
        "call *%0\n\t"
        "popl %%esi\n\t"
        : "+a"(showFn), "+c"(mgrReg), "+d"(titleReg), "+D"(bodyReg)
        :
        : "memory", "cc");

    destroy(&bodyLoc);
    destroy(&titleLoc);
    return true;
}

StaleInvitePopupOutcome PollStaleInvitePopup(const StaleInvitePopupPorts& ports,
                                             int* out_error_code) {
    if (out_error_code) *out_error_code = 0;
    if (!ports.consume_error) return StaleInvitePopupOutcome::kNone;
    if (ports.is_modal_editor_active && ports.is_modal_editor_active(ports.context)) {
        return StaleInvitePopupOutcome::kDeferredEditorActive;
    }
    int error_code = 0;
    if (!ports.consume_error(ports.context, &error_code) || error_code == 0) {
        return StaleInvitePopupOutcome::kNone;
    }
    if (out_error_code) *out_error_code = error_code;
    if (ports.is_in_match && ports.is_in_match(ports.context)) {
        return StaleInvitePopupOutcome::kDiscardedInMatch;
    }
    if (!ports.show_popup) {
        return StaleInvitePopupOutcome::kPopupUnavailable;
    }
    return ports.show_popup(ports.context, error_code)
               ? StaleInvitePopupOutcome::kShown
               : StaleInvitePopupOutcome::kPopupUnavailable;
}

} // namespace lss::dow2
