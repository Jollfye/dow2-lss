#include "native_last_stand_equipment_preview.h"
#include "native_last_stand_preview_paint.h"

#include "../roster/native_hero_roster.h"
#include "last_stand_preview_windows.h"
#include "../../../runtime/game_image/native_memory_guard.h"
#include "../../../runtime/game_image/verified_game_image.h"
#include "../../../../../bootstrap/verification/supported_game.h"
#include "../../../../../core/model/wargear/twin_linked_preview.h"
#include "../../wargear/native_last_stand_loadout.h"
#include "../../wargear/native_last_stand_wargear.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

// Cppcheck uses the C++ declarations. The assembler names bind the native object.
#ifdef __CPPCHECK__
#define LSS_ASSEMBLER_NAME(name)
#else
#define LSS_ASSEMBLER_NAME(name) asm(name)
#endif

namespace lss::dow2 {
namespace {

using native_memory::RangeReadable;
using native_memory::ReadU8;
using native_memory::ReadU32;

constexpr unsigned kGameBase = 0x00400000u;
constexpr char kGameSha256[] = LSS_SUPPORTED_GAME_SHA256;
constexpr unsigned kLastStandManager = 0x0133567Cu;
constexpr unsigned kHeroRender = 0x0048A738u;
constexpr unsigned kHeroConstructor = 0x0046405Eu;
constexpr unsigned kHeroOpenConstructorCaller = 0x0048A14Fu;
constexpr unsigned kHeroPaintConstructorCaller = 0x0048A766u;
constexpr unsigned kHeroSelectConstructorCaller = 0x0048B06Du;
constexpr unsigned kHeroRead = 0x00464182u;
constexpr unsigned kInventoryRender = 0x004A4FB0u;
constexpr unsigned kInventoryRead = 0x004A4FC2u;
constexpr unsigned kInventoryStats = 0x004A3B02u;
constexpr unsigned kInventoryStatsRead = 0x004A3B2Bu;
constexpr unsigned kInventoryAbilitiesAndTraits = 0x004A481Au;
constexpr unsigned kInventoryAbilitiesAndTraitsRead = 0x004A4850u;
constexpr unsigned kHeroRendererOffset = 0x78u;
constexpr unsigned kHeroPaintOffset = 0xB4u;
constexpr unsigned kPaintBytes = 0x130u;
constexpr unsigned kInventoryRendererOffset = 0x2B90u;
constexpr unsigned kInventorySelectionOffset = 0x2B98u;
constexpr unsigned kRendererActorsOffset = 0x124u;
constexpr unsigned kRendererActorPbgOffset = 0x18u;
constexpr unsigned kProviderCapacity = 256u;
constexpr unsigned kJumpBytes = 5u;
constexpr unsigned char kHeroReadBytes[kJumpBytes] = LSS_PREVIEW_HERO_READ_BYTES;
constexpr unsigned char kInventoryReadBytes[kJumpBytes] = LSS_PREVIEW_INVENTORY_READ_BYTES;
constexpr unsigned char kInventoryAbilitiesAndTraitsReadBytes[kJumpBytes] = LSS_PREVIEW_INVENTORY_ABILITIES_AND_TRAITS_READ_BYTES;

const unsigned kHeroFinalizeContextVa = 0x004641B9u;
const unsigned char kHeroFinalizeContextBytes[8] = {
    0x57u, 0x33u, 0xC9u, 0xE8u, 0x32u, 0x42u, 0x04u, 0x00u,
};
const unsigned kHeroFinalizeCallVa = 0x004641BCu;
const unsigned char kHeroFinalizeCallBytes[kJumpBytes] = {0xE8u, 0x32u, 0x42u, 0x04u, 0x00u};
const unsigned kHeroFinalizeContinueVa = 0x004641C1u;
const unsigned char kHeroFinalizeContinueBytes[5] = {0xC6u, 0x44u, 0x24u, 0x34u, 0x00u};
const unsigned kInventoryFinalizeContextVa = 0x004A5109u;
const unsigned char kInventoryFinalizeContextBytes[14] = {
    0xFFu, 0xB7u, 0x90u, 0x2Bu, 0x00u, 0x00u, 0x8Bu, 0x4Du, 0xF0u, 0xE8u, 0xDCu, 0x32u, 0x00u, 0x00u,
};
const unsigned kInventoryFinalizeCallVa = 0x004A5112u;
const unsigned char kInventoryFinalizeCallBytes[kJumpBytes] = {0xE8u, 0xDCu, 0x32u, 0x00u, 0x00u};
const unsigned kInventoryFinalizeContinueVa = 0x004A5117u;
const unsigned char kInventoryFinalizeContinueBytes[7] = {0x8Du, 0x45u, 0x88u, 0xC6u, 0x45u, 0xFCu, 0x00u};
const unsigned kAttachWargearVisualVa = 0x004A81A1u;
const unsigned char kAttachWargearVisualBytes[10] = {
    0xB8u, 0xDEu, 0xDBu, 0xF0u, 0x00u, 0xE8u, 0x29u, 0x2Du, 0x90u, 0x00u,
};
const unsigned kFinalizePreviewActorVa = 0x004A83F3u;
const unsigned char kFinalizePreviewActorBytes[8] = {0x55u, 0x8Bu, 0xECu, 0x83u, 0xE4u, 0xF8u, 0x64u, 0xA1u};

static_assert(sizeof(void*) == 4u && offsetof(NativeLastStandInventoryRecord, gear) == 0x20u &&
    offsetof(NativeLastStandInventoryRecord, reserved) == 4u);
static_assert(sizeof(NativeLastStandInventoryRecord) == 0x58u);

// The render wrapper is also a caller witness. Both native bodies take ECX
// plus one stack argument and pop their argument with RET 4.
extern "C" void __cdecl InvokeEquipmentPreview(unsigned entry, void* owner, const void* argument)
    LSS_ASSEMBLER_NAME("lss_equipment_preview_invoke");
extern "C" const unsigned char EquipmentPreviewReturn[] LSS_ASSEMBLER_NAME("lss_equipment_preview_return");
asm(".text\n"
    "lss_equipment_preview_invoke:\n"
    "movl 4(%esp), %eax\n"
    "movl 8(%esp), %ecx\n"
    "pushl 12(%esp)\n"
    "call *%eax\n"
    "lss_equipment_preview_return:\n"
    "ret\n");

// Stats expects EDI=form and no stack arguments. Retain its own call witness.
extern "C" void __cdecl InvokeInventoryStats(unsigned entry, void* form)
    LSS_ASSEMBLER_NAME("lss_inventory_stats_invoke");
extern "C" const unsigned char InventoryStatsReturn[] LSS_ASSEMBLER_NAME("lss_inventory_stats_return");
asm(".text\n"
    "lss_inventory_stats_invoke:\n"
    "pushl %edi\n"
    "movl 12(%esp), %edi\n"
    "call *8(%esp)\n"
    "lss_inventory_stats_return:\n"
    "popl %edi\n"
    "ret\n");

// Native AttachWargearVisual expects ECX=wargearDef, EDX=actorIndex, and
// stack args (renderer, -1, paintArg) popped by RET 0x0C.
extern "C" void __cdecl InvokeAttachWargearVisual(unsigned entry, unsigned wargearDef, unsigned actorIndex,
                                                  unsigned renderer, unsigned paintArg)
    LSS_ASSEMBLER_NAME("lss_attach_wargear_visual_invoke");
asm(".text\n"
    "lss_attach_wargear_visual_invoke:\n"
    "movl 4(%esp), %eax\n"
    "movl 8(%esp), %ecx\n"
    "movl 12(%esp), %edx\n"
    "pushl 20(%esp)\n"
    "pushl $-1\n"
    "pushl 24(%esp)\n"
    "call *%eax\n"
    "ret\n");

const unsigned heroContinue LSS_ASSEMBLER_NAME("lss_equipment_hero_continue") __attribute__((used)) =
    kHeroRead + kJumpBytes;
const unsigned inventoryContinue LSS_ASSEMBLER_NAME("lss_equipment_inventory_continue") __attribute__((used)) =
    kInventoryRead + kJumpBytes;
const unsigned inventoryStatsContinue LSS_ASSEMBLER_NAME("lss_inventory_stats_continue") __attribute__((used)) =
    kInventoryStatsRead + kJumpBytes;
const unsigned inventoryAbilitiesAndTraitsContinue LSS_ASSEMBLER_NAME("lss_inventory_abilities_traits_continue")
    __attribute__((used)) = kInventoryAbilitiesAndTraitsRead + kJumpBytes;
const unsigned finalizePreviewActorTarget LSS_ASSEMBLER_NAME("lss_finalize_preview_actor_target")
    __attribute__((used)) = kFinalizePreviewActorVa;

// Saved PUSHAD image. Hooks replay the stock MOVs before handing the frame to
// the helper, which can replace the one saved register carrying the row read.
struct Registers {
    unsigned edi, esi, ebp, esp, ebx, edx, ecx, eax;
};
static_assert(offsetof(Registers, eax) == 28u);

struct ProviderView {
    unsigned manager;
    unsigned mode;
    unsigned provider;
    unsigned begin;
    unsigned end;
    unsigned capacity;
    unsigned selected;

    bool operator==(const ProviderView& other) const {
        return manager == other.manager && mode == other.mode && provider == other.provider &&
            begin == other.begin && end == other.end && capacity == other.capacity && selected == other.selected;
    }
    unsigned Count() const { return (end - begin) / sizeof(unsigned); }
};

enum class Preview { Hero, Inventory, InventoryStats, InventoryAbilitiesAndTraits };

struct PreviewDraw {
    Preview kind;
    unsigned form;
    unsigned movie;
    unsigned renderer;
    unsigned nativeItem;
    unsigned row;
    unsigned paint;
    ProviderView provider;
    NativeLastStandInventoryRecord original;
    NativeLastStandInventoryRecord projected;
    unsigned rows[kProviderCapacity];
    unsigned attempts;
    unsigned feeds;
    bool reentered;
};

struct CompanionInventoryPreview {
    PreviewDraw draw;
    NativeLastStandInventoryView view;
    unsigned actorSlot;
    unsigned actorRow;
    NativeLastStandInventoryRecord actor;
};

volatile LONG renderingThread = 0;
PreviewDraw* activeDraw = nullptr; // Read and written only by the thread holding renderingThread.
DWORD heroProjectionThread = 0u;
NativeLastStandHeroEquipmentProjection heroProjection = nullptr;
DWORD twinLinkedPreviewThread = 0u;
bool twinLinkedHooksInstalled = false;
bool twinLinkedPreviewBusy = false;

bool HeroEquipmentProbeIntact();

class RenderScope {
public:
    explicit RenderScope(DWORD thread)
        : held_(InterlockedCompareExchange(&renderingThread, static_cast<LONG>(thread), 0) == 0) {
        if (!held_ && renderingThread == static_cast<LONG>(thread) && activeDraw)
            activeDraw->reentered = true;
    }
    ~RenderScope() {
        if (held_) InterlockedExchange(&renderingThread, 0);
    }
    RenderScope(const RenderScope&) = delete;
    RenderScope& operator=(const RenderScope&) = delete;
    bool Held() const { return held_; }

private:
    bool held_;
};

bool VerifiedUiThread(unsigned image, DWORD thread) {
    runtime::VerifiedGameImage proof = {};
    return thread && thread == GetCurrentThreadId() && image == kGameBase &&
        runtime::GetVerifiedGameImage(&proof) && proof.module == GetModuleHandleW(nullptr) &&
        proof.image_base == image && lstrcmpiA(proof.sha256, kGameSha256) == 0;
}

template <size_t N>
bool CodeMatches(unsigned address, const unsigned char (&bytes)[N]) {
    return native_memory::PageExecutableInImage(address, kGameBase) && native_memory::PageCovers(address, N) &&
        memcmp(reinterpret_cast<const void*>(address), bytes, N) == 0;
}

bool HeroAbiMatches() {
    constexpr unsigned char render[] = LSS_PREVIEW_HERO_RENDER_BYTES;
    constexpr unsigned char constructor[] = LSS_PREVIEW_HERO_CONSTRUCTOR_BYTES;
    constexpr unsigned char providerRead[] = LSS_PREVIEW_HERO_INVENTORY_PROVIDER_BYTES;
    constexpr unsigned char branch[] = LSS_PREVIEW_HERO_INVENTORY_BRANCH_BYTES;
    return CodeMatches(kHeroRender, render) && CodeMatches(kHeroConstructor, constructor) &&
        CodeMatches(kHeroRead - sizeof(providerRead), providerRead) &&
        (CodeMatches(kHeroRead, kHeroReadBytes) || HeroEquipmentProbeIntact()) &&
        CodeMatches(kHeroRead + kJumpBytes, branch);
}

bool InventoryAbiMatches() {
    constexpr unsigned char render[] = LSS_PREVIEW_INVENTORY_RENDER_BYTES;
    constexpr unsigned char rowUse[] = LSS_PREVIEW_INVENTORY_SELECTED_ROW_BYTES;
    // This shared prologue forms EBP from the original stack and installs SEH.
    constexpr unsigned char frameSetup[] = LSS_PREVIEW_INVENTORY_RENDER_FRAME_BYTES;
    constexpr unsigned char tail[] = LSS_PREVIEW_INVENTORY_RENDER_RETURN_BYTES;
    return CodeMatches(kInventoryRender, render) && CodeMatches(0x00DAAED4u, frameSetup) &&
        CodeMatches(kInventoryRead, kInventoryReadBytes) &&
        CodeMatches(kInventoryRead + kJumpBytes, rowUse) && CodeMatches(0x004A516Cu, tail);
}

bool InventorySummaryAbiMatches() {
    constexpr unsigned char statsEntry[] = LSS_PREVIEW_INVENTORY_STATS_ENTRY_BYTES;
    constexpr unsigned char statsRow[] = LSS_PREVIEW_INVENTORY_STATS_USE_ROW_BYTES;
    constexpr unsigned char statsTail[] = LSS_PREVIEW_INVENTORY_STATS_RETURN_BYTES;
    constexpr unsigned char abilityTraitEntry[] = LSS_PREVIEW_INVENTORY_ABILITIES_AND_TRAITS_ENTRY_BYTES;
    constexpr unsigned char abilityTraitRow[] = LSS_PREVIEW_INVENTORY_ABILITIES_AND_TRAITS_USE_ROW_BYTES;
    constexpr unsigned char abilityTraitTail[] = LSS_PREVIEW_INVENTORY_ABILITIES_AND_TRAITS_RETURN_BYTES;
    return CodeMatches(kInventoryStats, statsEntry) && CodeMatches(kInventoryStatsRead, kInventoryReadBytes) &&
        CodeMatches(kInventoryStatsRead + kJumpBytes, statsRow) && CodeMatches(0x004A3EF7u, statsTail) &&
        CodeMatches(kInventoryAbilitiesAndTraits, abilityTraitEntry) &&
        CodeMatches(kInventoryAbilitiesAndTraitsRead, kInventoryAbilitiesAndTraitsReadBytes) &&
        CodeMatches(kInventoryAbilitiesAndTraitsRead + kJumpBytes, abilityTraitRow) &&
        CodeMatches(0x004A4C9Cu, abilityTraitTail);
}

bool CompanionInventoryActorAbiMatches() {
    // The render reads the replacement row's PBG, resolves its race and
    // passes that PBG to the actor constructor with paint ordinal zero.
    constexpr unsigned char actorRead[] = LSS_PREVIEW_INVENTORY_ACTOR_READ_BYTES;
    constexpr unsigned char racePaint[] = LSS_PREVIEW_INVENTORY_ACTOR_RACE_PAINT_BYTES;
    constexpr unsigned char createActor[] = LSS_PREVIEW_INVENTORY_CREATE_ACTOR_BYTES;
    constexpr unsigned char passPbg[] = LSS_PREVIEW_INVENTORY_ACTOR_BLUEPRINT_ARGUMENT_BYTES;
    constexpr unsigned char storePbg[] = LSS_PREVIEW_INVENTORY_ACTOR_BLUEPRINT_STORE_BYTES;
    constexpr unsigned char actorVector[] = LSS_PREVIEW_INVENTORY_ACTOR_VECTOR_BYTES;
    return CodeMatches(0x004A4FD2u, actorRead) && CodeMatches(0x004A5033u, racePaint) &&
        CodeMatches(0x004A5060u, createActor) && CodeMatches(0x004A8131u, passPbg) &&
        CodeMatches(0x004A7A1Au, storePbg) && CodeMatches(0x004A80ACu, actorVector);
}

bool ReadProvider(ProviderView* out) {
    ProviderView live = {};
    unsigned char mode = 0u;
    if (!ReadU32(kLastStandManager, &live.manager) || !RangeReadable(live.manager, 0x14u) ||
        !ReadU8(live.manager + 0x0Cu, &mode) || !ReadU32(live.manager + 0x10u, &live.provider) ||
        !RangeReadable(live.provider, 0x10u) || !ReadU32(live.provider, &live.begin) ||
        !ReadU32(live.provider + 4u, &live.end) || !ReadU32(live.provider + 8u, &live.capacity) ||
        !ReadU32(live.provider + 0x0Cu, &live.selected) || ((live.begin | live.end | live.capacity) & 3u) ||
        live.end <= live.begin || live.capacity < live.end || live.Count() > kProviderCapacity ||
        !RangeReadable(live.begin, live.end - live.begin)) return false;
    live.mode = mode;
    *out = live;
    return true;
}

bool CaptureDraw(const NativeLastStandHostLoadout& stock, const NativeLastStandInventoryRecord& projected,
                 unsigned renderedPbg, PreviewDraw* draw) {
    if (!stock.selectedRow || projected.heroPbg != renderedPbg ||
        !RangeReadable(stock.heroPbg, sizeof(unsigned)) || !RangeReadable(renderedPbg, sizeof(unsigned)) ||
        !ReadProvider(&draw->provider) ||
        draw->nativeItem >= draw->provider.Count()) return false;
    if (!ReadU32(draw->provider.begin + draw->nativeItem * sizeof(unsigned), &draw->row) ||
        draw->row != reinterpret_cast<unsigned>(stock.selectedRow) ||
        !RangeReadable(draw->row, sizeof(draw->original))) return false;
    draw->original = *stock.selectedRow;
    draw->projected = projected;
    if (draw->original.heroPbg != stock.heroPbg) return false;
    for (unsigned index = 0u; index < kNativeLastStandGearCells; ++index) {
        const auto& source = draw->original.gear[index];
        const auto& item = draw->projected.gear[index];
        if (source.nativeItem != stock.gear[index].nativeItem ||
            source.SemanticFlags() != stock.gear[index].SemanticFlags() || !item.SemanticFlagsValid() ||
            (item.nativeItem && !RangeReadable(item.nativeItem, sizeof(unsigned)))) return false;
    }
    if (draw->kind != Preview::Hero) {
        memcpy(draw->rows, reinterpret_cast<const void*>(draw->provider.begin),
               draw->provider.Count() * sizeof(unsigned));
        draw->rows[draw->nativeItem] = reinterpret_cast<unsigned>(&draw->projected);
    }
    return true;
}

bool ProviderUnchanged(const PreviewDraw& draw) {
    ProviderView live;
    unsigned row = 0u;
    if (!ReadProvider(&live) || !(live == draw.provider) ||
        !ReadU32(live.begin + draw.nativeItem * sizeof(unsigned), &row) || row != draw.row ||
        !RangeReadable(row, sizeof(draw.original)) ||
        memcmp(reinterpret_cast<const void*>(row), &draw.original, sizeof(draw.original)) != 0) return false;
    if (draw.kind != Preview::Hero) {
        const auto* rows = reinterpret_cast<const unsigned*>(live.begin);
        for (unsigned index = 0u; index < live.Count(); ++index)
            if (index != draw.nativeItem && rows[index] != draw.rows[index]) return false;
    }
    return true;
}

bool HeroFormMatches(const PreviewDraw& draw) {
    unsigned movie = 0u, renderer = 0u, selected = 0u, member = 0u, context = 0u, callback = 0u;
    unsigned char item = 0u, visible = 0u;
    return RangeReadable(draw.form, kHeroPaintOffset + kPaintBytes) &&
        ReadU32(draw.form + 0x28u, &movie) && movie == draw.movie &&
        ReadU8(draw.form + 0x7Eu, &visible) && visible == 1u &&
        ReadU8(draw.form + 0x4Cu, &item) && item == draw.nativeItem &&
        ReadU32(draw.form + 0x50u, &member) && member <= 2u &&
        ReadU32(draw.form + 0x54u, &selected) && selected == draw.nativeItem &&
        ReadU32(draw.form + kHeroRendererOffset, &renderer) && renderer == draw.renderer &&
        RangeReadable(renderer, sizeof(unsigned)) && ReadU32(draw.form + 0xA0u, &context) && context == draw.form &&
        ReadU32(draw.form + 0xA4u, &callback) && callback == kHeroRender;
}

bool InventoryFormMatches(const PreviewDraw& draw) {
    unsigned movie = 0u, renderer = 0u, selected = 0u;
    unsigned char visible = 0u;
    return draw.form && draw.form <= UINT_MAX - kInventorySelectionOffset - sizeof(unsigned) &&
        ReadU32(draw.form + 4u, &movie) && movie == draw.movie &&
        ReadU8(draw.form + 0x1Cu, &visible) && visible == 1u &&
        ReadU32(draw.form + kInventoryRendererOffset, &renderer) && renderer == draw.renderer &&
        RangeReadable(renderer, sizeof(unsigned)) &&
        ReadU32(draw.form + kInventorySelectionOffset, &selected) && selected == draw.nativeItem;
}

bool HeroCallerMatches(const PreviewDraw& draw, const Registers& registers) {
    if (registers.ecx != draw.nativeItem || registers.eax != draw.row ||
        !RangeReadable(registers.ebp, 0x24u)) return false;
    const auto* frame = reinterpret_cast<const unsigned*>(registers.ebp);
    // 48A738 saves ECX (the panel) and ESI above the constructor's three
    // arguments. The next two slots belong to InvokeEquipmentPreview's call.
    return frame[1] == kHeroPaintConstructorCaller && frame[2] == draw.renderer && frame[3] == draw.nativeItem &&
        frame[6] == draw.form && frame[7] == reinterpret_cast<unsigned>(EquipmentPreviewReturn) &&
        frame[8] == draw.paint;
}

bool InventoryCallerMatches(const PreviewDraw& draw, const Registers& registers) {
    if (registers.ecx != draw.form || registers.eax != draw.provider.begin ||
        !RangeReadable(registers.ebp, 0x0Cu)) return false;
    const auto* frame = reinterpret_cast<const unsigned*>(registers.ebp);
    return frame[1] == reinterpret_cast<unsigned>(EquipmentPreviewReturn) && frame[2] == 0u;
}

PreviewDraw* DrawForThread(Preview kind) {
    if (renderingThread != static_cast<LONG>(GetCurrentThreadId())) return nullptr;
    return activeDraw && activeDraw->kind == kind ? activeDraw : nullptr;
}

extern "C" void __cdecl SelectHeroEquipment(Registers*)
    LSS_ASSEMBLER_NAME("lss_equipment_select_hero") __attribute__((used));
extern "C" void __cdecl SelectInventoryEquipment(Registers*)
    LSS_ASSEMBLER_NAME("lss_equipment_select_inventory") __attribute__((used));
extern "C" void __cdecl SelectInventoryStats(Registers*)
    LSS_ASSEMBLER_NAME("lss_inventory_select_stats") __attribute__((used));
extern "C" void __cdecl SelectInventoryAbilitiesAndTraits(Registers*)
    LSS_ASSEMBLER_NAME("lss_inventory_select_abilities_traits") __attribute__((used));
extern "C" void __cdecl OnHeroFinalizePreview(const Registers*)
    LSS_ASSEMBLER_NAME("lss_twin_linked_hero_finalize") __attribute__((used));
extern "C" void __cdecl OnInventoryFinalizePreview(const Registers*)
    LSS_ASSEMBLER_NAME("lss_twin_linked_inventory_finalize") __attribute__((used));

#undef LSS_ASSEMBLER_NAME

void ProjectNativeHeroEquipment(Registers& registers) {
    if (GetCurrentThreadId() != heroProjectionThread || !heroProjection ||
        !RangeReadable(registers.ebp, 0x1Cu)) return;
    const auto* frame = reinterpret_cast<const unsigned*>(registers.ebp);
    const unsigned caller = frame[1];
    if (caller != kHeroOpenConstructorCaller && caller != kHeroPaintConstructorCaller &&
        caller != kHeroSelectConstructorCaller) return;

    const RenderScope scope(heroProjectionThread);
    NativeHeroMovieView view;
    if (!scope.Held() || frame[3] != registers.ecx || !ReadCurrentNativeHeroSelection(kGameBase, &view) ||
        view.memberRow > 2u || view.nativeItem != frame[3]) return;
    const unsigned panel = reinterpret_cast<unsigned>(view.panel);
    unsigned renderer = 0u;
    if ((caller == kHeroPaintConstructorCaller && frame[6] != panel) ||
        !ReadU32(panel + kHeroRendererOffset, &renderer) || !renderer || renderer != frame[2] ||
        !RangeReadable(registers.eax, sizeof(NativeLastStandInventoryRecord))) return;

    const auto* native = reinterpret_cast<const NativeLastStandInventoryRecord*>(registers.eax);
    NativeLastStandHostLoadout stock;
    if (!ReadNativeLastStandHeroLoadout(kGameBase, view, native->heroPbg, &stock) || stock.selectedRow != native) return;

    // The constructor consumes this row synchronously while attaching equipment.
    // Its equipment loop does not dispatch frontend events.
    static NativeLastStandInventoryRecord projected;
    if (heroProjection(kGameBase, view, stock, &projected) && projected.heroPbg == stock.heroPbg)
        registers.eax = reinterpret_cast<unsigned>(&projected);
}

void __cdecl SelectHeroEquipment(Registers* registers) {
    auto* draw = DrawForThread(Preview::Hero);
    if (!draw) {
        ProjectNativeHeroEquipment(*registers);
        return;
    }
    if (!HeroCallerMatches(*draw, *registers) || ++draw->attempts != 1u || draw->reentered ||
        !HeroFormMatches(*draw) || !ProviderUnchanged(*draw)) return;
    registers->eax = reinterpret_cast<unsigned>(&draw->projected);
    ++draw->feeds;
}

void __cdecl SelectInventoryEquipment(Registers* registers) {
    auto* draw = DrawForThread(Preview::Inventory);
    if (!draw || !InventoryCallerMatches(*draw, *registers) || ++draw->attempts != 1u || draw->reentered ||
        !InventoryFormMatches(*draw) || !ProviderUnchanged(*draw)) return;
    registers->eax = reinterpret_cast<unsigned>(draw->rows);
    ++draw->feeds;
}

bool FeedInventorySummary(PreviewDraw& draw) {
    if (++draw.attempts != 1u || draw.reentered || !InventoryFormMatches(draw) || !ProviderUnchanged(draw))
        return false;
    ++draw.feeds;
    return true;
}

void __cdecl SelectInventoryStats(Registers* registers) {
    auto* draw = DrawForThread(Preview::InventoryStats);
    if (!draw || registers->edi != draw->form || registers->ecx != draw->nativeItem ||
        registers->eax != draw->provider.begin || !RangeReadable(registers->ebp, 0x08u)) return;
    const auto* frame = reinterpret_cast<const unsigned*>(registers->ebp);
    if (frame[1] == reinterpret_cast<unsigned>(InventoryStatsReturn) && FeedInventorySummary(*draw))
        registers->eax = reinterpret_cast<unsigned>(draw->rows);
}

void __cdecl SelectInventoryAbilitiesAndTraits(Registers* registers) {
    auto* draw = DrawForThread(Preview::InventoryAbilitiesAndTraits);
    if (!draw || registers->ebx != draw->form || registers->eax != draw->nativeItem ||
        registers->ecx != draw->provider.begin || registers->edx != draw->provider.end - draw->provider.begin ||
        !RangeReadable(registers->ebp, 0x0Cu)) return;
    const auto* frame = reinterpret_cast<const unsigned*>(registers->ebp);
    if (frame[1] == reinterpret_cast<unsigned>(EquipmentPreviewReturn) && frame[2] == draw->form &&
        FeedInventorySummary(*draw)) registers->ecx = reinterpret_cast<unsigned>(draw->rows);
}

void AttachTwinLinkedPreviewSecondary(unsigned renderer, unsigned actorIndex,
                                      unsigned gearCellsAddress, unsigned paintArg) {
    struct BusyGuard {
        bool* flag;
        explicit BusyGuard(bool* f) : flag(f) {}
        ~BusyGuard() { *flag = false; }
        BusyGuard(const BusyGuard&) = delete;
        BusyGuard& operator=(const BusyGuard&) = delete;
    };
    if (!twinLinkedPreviewThread || GetCurrentThreadId() != twinLinkedPreviewThread || twinLinkedPreviewBusy)
        return;
    twinLinkedPreviewBusy = true;
    const BusyGuard guard{&twinLinkedPreviewBusy};

    constexpr unsigned kGearArrayBytes = kNativeLastStandGearCells * sizeof(NativeLastStandGearPair);
    if (actorIndex != 0u || !renderer || !CodeMatches(kAttachWargearVisualVa, kAttachWargearVisualBytes) ||
        !RangeReadable(gearCellsAddress, kGearArrayBytes))
        return;

    const auto* cells = reinterpret_cast<const NativeLastStandGearPair*>(gearCellsAddress);
    char blueprints[kNativeLastStandGearCells][lss::kBlueprintPathCapacity] = {};
    const char* blueprintPtrs[kNativeLastStandGearCells] = {};
    size_t blueprintCount = 0u;
    for (unsigned cell = 0u; cell < kNativeLastStandGearCells; ++cell) {
        if (!cells[cell].nativeItem) continue;
        if (ReadNativeLastStandWargearBlueprint(kGameBase, cells[cell].nativeItem,
                                                blueprints[blueprintCount],
                                                sizeof(blueprints[blueprintCount]))) {
            blueprintPtrs[blueprintCount] = blueprints[blueprintCount];
            ++blueprintCount;
        }
    }

    lss::TwinLinkedPreviewCandidate candidate = {};
    if (!lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(blueprintPtrs, blueprintCount, &candidate))
        return;

    unsigned secondaryDef = FindNativeLastStandWargearDefinitionByBlueprint(kGameBase, candidate.primary);
    if (!secondaryDef && candidate.fallback)
        secondaryDef = FindNativeLastStandWargearDefinitionByBlueprint(kGameBase, candidate.fallback);
    if (!secondaryDef || renderer > UINT_MAX - kRendererActorsOffset - 2u * sizeof(unsigned)) return;

    unsigned actorsBegin = 0u, actorsEnd = 0u, actor = 0u;
    if (!ReadU32(renderer + kRendererActorsOffset, &actorsBegin) ||
        !ReadU32(renderer + kRendererActorsOffset + sizeof(unsigned), &actorsEnd) ||
        !actorsBegin || actorsEnd <= actorsBegin || ((actorsEnd - actorsBegin) & 3u) ||
        !ReadU32(actorsBegin, &actor) || !RangeReadable(actor, 0x1Cu))
        return;

    unsigned attachedBegin = 0u, attachedEnd = 0u;
    if (!ReadU32(actor + 4u, &attachedBegin) || !ReadU32(actor + 8u, &attachedEnd) ||
        ((attachedBegin | attachedEnd) & 3u) || attachedEnd < attachedBegin)
        return;
    const unsigned attachedBytes = attachedEnd - attachedBegin;
    if ((attachedBytes % 0x10u) != 0u || attachedBytes / 0x10u > 64u ||
        (attachedBytes && !RangeReadable(attachedBegin, attachedBytes)))
        return;
    for (unsigned entry = attachedBegin; entry < attachedEnd; entry += 0x10u) {
        unsigned existingDef = 0u;
        if (!ReadU32(entry, &existingDef)) return;
        if (existingDef == secondaryDef) return;
    }

    InvokeAttachWargearVisual(kAttachWargearVisualVa, secondaryDef, actorIndex, renderer, paintArg);
}

void __cdecl OnHeroFinalizePreview(const Registers* registers) {
    constexpr unsigned kGearArrayBytes = kNativeLastStandGearCells * sizeof(NativeLastStandGearPair);
    if (!registers || registers->ecx != 0u || registers->esi < kGearArrayBytes ||
        registers->esp > UINT_MAX - 12u || !registers->esp ||
        registers->ebp > UINT_MAX - 0x10u - sizeof(unsigned))
        return;
    unsigned retAddr = 0u, renderer = 0u, paintArg = 0u;
    if (!ReadU32(registers->esp + 4u, &retAddr) || !ReadU32(registers->esp + 8u, &renderer) ||
        retAddr != kHeroFinalizeContinueVa || renderer != registers->edi ||
        !ReadU32(registers->ebp + 0x10u, &paintArg))
        return;
    AttachTwinLinkedPreviewSecondary(renderer, registers->ecx, registers->esi - kGearArrayBytes, paintArg);
}

void __cdecl OnInventoryFinalizePreview(const Registers* registers) {
    constexpr unsigned kGearArrayBytes = kNativeLastStandGearCells * sizeof(NativeLastStandGearPair);
    if (!registers || registers->ecx != 0u || registers->ebx < kGearArrayBytes ||
        registers->esp > UINT_MAX - 12u || !registers->esp || registers->ebp <= 0x1Cu)
        return;
    unsigned retAddr = 0u, renderer = 0u, baseCells = 0u;
    if (!ReadU32(registers->esp + 4u, &retAddr) || !ReadU32(registers->esp + 8u, &renderer) ||
        !ReadU32(registers->ebp - 0x1Cu, &baseCells) ||
        retAddr != kInventoryFinalizeContinueVa || baseCells != registers->ebx - kGearArrayBytes)
        return;
    AttachTwinLinkedPreviewSecondary(renderer, registers->ecx, baseCells, 0u);
}

// Keep flags and native floating-point state across the C++ guard. The 512-byte
// save area and the helper's x86 call stack both get their required alignment.
#define LSS_PREVIEW_CALL_HELPER(helper) \
    "pushfl\n\t" "pushal\n\t" "movl %esp, %ebx\n\t" \
    "subl $528, %esp\n\t" "andl $-16, %esp\n\t" "fxsave 16(%esp)\n\t" \
    "movl %ebx, (%esp)\n\t" "cld\n\t" "call " helper "\n\t" \
    "fxrstor 16(%esp)\n\t" "movl %ebx, %esp\n\t" "popal\n\t" "popfl\n\t"

__attribute__((naked)) void HeroEquipmentRead() {
    // The adjacent MOV ECX,[EBP+0C] stays in place. The row MOV and its TEST
    // fit within one aligned eight-byte patch, even though all three do not.
    asm("movl (%eax,%ecx,4), %eax\n\t"
        LSS_PREVIEW_CALL_HELPER("lss_equipment_select_hero")
        "testl %eax, %eax\n\t"
        "jmp *lss_equipment_hero_continue\n\t");
}

__attribute__((naked)) void InventoryEquipmentRead() {
    asm("movl 0x10(%eax), %eax\n\t" "movl (%eax), %eax\n\t"
        LSS_PREVIEW_CALL_HELPER("lss_equipment_select_inventory")
        "jmp *lss_equipment_inventory_continue\n\t");
}

__attribute__((naked)) void InventoryStatsRead() {
    asm("movl 0x10(%eax), %eax\n\t" "movl (%eax), %eax\n\t"
        LSS_PREVIEW_CALL_HELPER("lss_inventory_select_stats")
        "jmp *lss_inventory_stats_continue\n\t");
}

__attribute__((naked)) void InventoryAbilitiesAndTraitsRead() {
    // Native EDX already holds the live vector's byte length when the helper
    // substitutes ECX. The private vector preserves the original count.
    asm("movl 4(%edx), %edx\n\t" "subl %ecx, %edx\n\t"
        LSS_PREVIEW_CALL_HELPER("lss_inventory_select_abilities_traits")
        "jmp *lss_inventory_abilities_traits_continue\n\t");
}

__attribute__((naked)) void HeroFinalizePreviewThunk() {
    asm(LSS_PREVIEW_CALL_HELPER("lss_twin_linked_hero_finalize")
        "jmp *lss_finalize_preview_actor_target\n\t");
}

__attribute__((naked)) void InventoryFinalizePreviewThunk() {
    asm(LSS_PREVIEW_CALL_HELPER("lss_twin_linked_inventory_finalize")
        "jmp *lss_finalize_preview_actor_target\n\t");
}

#undef LSS_PREVIEW_CALL_HELPER

bool ExchangeCallSiteBytes(unsigned site, const unsigned char (&expected)[kJumpBytes],
                           const unsigned char (&replacement)[kJumpBytes]) {
    if (!native_memory::PageExecutableInImage(site, kGameBase) || !native_memory::PageCovers(site, kJumpBytes) ||
        memcmp(reinterpret_cast<const void*>(site), expected, kJumpBytes) != 0)
        return false;
    auto* page = reinterpret_cast<void*>(site);
    DWORD oldProtection = 0u;
    if (!VirtualProtect(page, kJumpBytes, PAGE_EXECUTE_READWRITE, &oldProtection)) return false;
    memcpy(page, replacement, kJumpBytes);
    const bool flushed = FlushInstructionCache(GetCurrentProcess(), page, kJumpBytes) != FALSE;
    DWORD ignored = 0u;
    const bool restored = VirtualProtect(page, kJumpBytes, oldProtection, &ignored) != FALSE;
    return flushed && restored && memcmp(reinterpret_cast<const void*>(site), replacement, kJumpBytes) == 0;
}

void BuildRelativeCall(unsigned site, void (*target)(), unsigned char (&out)[kJumpBytes]) {
    out[0] = 0xE8u;
    const unsigned delta = reinterpret_cast<unsigned>(target) - (site + kJumpBytes);
    memcpy(out + 1u, &delta, sizeof(delta));
}

bool InstallTwinLinkedPreviewHooks(DWORD uiThread) {
    if (!VerifiedUiThread(kGameBase, uiThread)) return false;
    if (twinLinkedHooksInstalled) return twinLinkedPreviewThread == uiThread;

    if (!CodeMatches(kHeroFinalizeContextVa, kHeroFinalizeContextBytes) ||
        !CodeMatches(kHeroFinalizeCallVa, kHeroFinalizeCallBytes) ||
        !CodeMatches(kHeroFinalizeContinueVa, kHeroFinalizeContinueBytes) ||
        !CodeMatches(kInventoryFinalizeContextVa, kInventoryFinalizeContextBytes) ||
        !CodeMatches(kInventoryFinalizeCallVa, kInventoryFinalizeCallBytes) ||
        !CodeMatches(kInventoryFinalizeContinueVa, kInventoryFinalizeContinueBytes) ||
        !CodeMatches(kAttachWargearVisualVa, kAttachWargearVisualBytes) ||
        !CodeMatches(kFinalizePreviewActorVa, kFinalizePreviewActorBytes))
        return false;

    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&HeroFinalizePreviewThunk), &module))
        return false;

    unsigned char heroPatch[kJumpBytes] = {};
    unsigned char inventoryPatch[kJumpBytes] = {};
    BuildRelativeCall(kHeroFinalizeCallVa, HeroFinalizePreviewThunk, heroPatch);
    BuildRelativeCall(kInventoryFinalizeCallVa, InventoryFinalizePreviewThunk, inventoryPatch);

    twinLinkedPreviewThread = uiThread;
    if (!ExchangeCallSiteBytes(kHeroFinalizeCallVa, kHeroFinalizeCallBytes, heroPatch)) {
        twinLinkedPreviewThread = 0u;
        return false;
    }
    if (!ExchangeCallSiteBytes(kInventoryFinalizeCallVa, kInventoryFinalizeCallBytes, inventoryPatch)) {
        (void)ExchangeCallSiteBytes(kHeroFinalizeCallVa, heroPatch, kHeroFinalizeCallBytes);
        twinLinkedPreviewThread = 0u;
        return false;
    }
    twinLinkedHooksInstalled = true;
    return true;
}

class ScopedEquipmentRead {
public:
    ScopedEquipmentRead(unsigned site, const unsigned char (&stock)[kJumpBytes], void (*thunk)())
        : block_(site & ~7u), offset_(site - block_), stock_(stock) {
        const unsigned delta = reinterpret_cast<unsigned>(thunk) - (site + kJumpBytes);
        memcpy(jump_ + 1u, &delta, sizeof(delta));
        ready_ = Exchange(stock_, jump_, &installed_) && installed_;
    }

    ~ScopedEquipmentRead() { if (installed_) Restore(); }
    ScopedEquipmentRead(const ScopedEquipmentRead&) = delete;
    ScopedEquipmentRead& operator=(const ScopedEquipmentRead&) = delete;

    bool Ready() const { return ready_; }
    bool Intact() const { return ready_ && installed_ && CodeMatches(block_ + offset_, jump_); }

    bool Restore() {
        if (!installed_) return false;
        bool restored = false;
        const bool exchanged = Exchange(jump_, stock_, &restored);
        if (restored) installed_ = false;
        return exchanged && restored;
    }

private:
    bool Exchange(const unsigned char* expected, const unsigned char* replacement, bool* exchanged) {
        LONG64 before = 0, after = 0;
        if (offset_ + kJumpBytes > sizeof(before) || !native_memory::PageExecutableInImage(block_, kGameBase) ||
            !native_memory::PageCovers(block_, sizeof(before))) return false;
        memcpy(&before, reinterpret_cast<const void*>(block_), sizeof(before));
        if (memcmp(reinterpret_cast<const unsigned char*>(&before) + offset_, expected, kJumpBytes) != 0)
            return false;
        after = before;
        memcpy(reinterpret_cast<unsigned char*>(&after) + offset_, replacement, kJumpBytes);
        auto* address = reinterpret_cast<volatile LONG64*>(block_);
        auto* page = reinterpret_cast<void*>(block_);
        DWORD old = 0u;
        if (!VirtualProtect(page, sizeof(after), PAGE_EXECUTE_READWRITE, &old)) return false;
        if (!originalProtection_) originalProtection_ = old;
        *exchanged = InterlockedCompareExchange64(address, after, before) == before;
        const bool flushed = !*exchanged || FlushInstructionCache(GetCurrentProcess(), page, sizeof(after));
        DWORD ignored = 0u;
        const bool protectedAgain = VirtualProtect(page, sizeof(after), originalProtection_, &ignored) ||
            VirtualProtect(page, sizeof(after), originalProtection_, &ignored);
        return flushed && protectedAgain;
    }

    unsigned block_;
    unsigned offset_;
    const unsigned char* stock_;
    unsigned char jump_[kJumpBytes] = {0xE9};
    DWORD originalProtection_ = 0u;
    bool installed_ = false;
    bool ready_ = false;
};

const ScopedEquipmentRead* heroEquipmentProbe = nullptr;

bool HeroEquipmentProbeIntact() {
    return heroEquipmentProbe && heroEquipmentProbe->Intact();
}

template <typename Invoke>
bool WithProjectedEquipmentRead(PreviewDraw* draw, unsigned site, const unsigned char (&bytes)[kJumpBytes],
                               void (*thunk)(), Invoke invoke) {
    const bool hero = draw->kind == Preview::Hero;
    if (!ProviderUnchanged(*draw) ||
        !(hero ? HeroFormMatches(*draw) : InventoryFormMatches(*draw))) return false;
    const auto render = [&] {
        draw->attempts = 0u;
        draw->feeds = 0u;
        activeDraw = draw;
        invoke(reinterpret_cast<void*>(draw->form));
        activeDraw = nullptr;
        return draw->attempts == 1u && draw->feeds == 1u && !draw->reentered && ProviderUnchanged(*draw) &&
            (hero ? HeroFormMatches(*draw) : InventoryFormMatches(*draw));
    };
    if (hero && HeroEquipmentProbeIntact()) return render() && HeroEquipmentProbeIntact();
    ScopedEquipmentRead read(site, bytes, thunk);
    if (!read.Ready()) return false;
    const bool presented = render();
    return read.Restore() && CodeMatches(site, bytes) && presented;
}

bool DrawEquipment(PreviewDraw* draw, const void* argument) {
    const bool hero = draw->kind == Preview::Hero;
    if (!(hero ? HeroAbiMatches() : InventoryAbiMatches())) return false;
    return WithProjectedEquipmentRead(draw, hero ? kHeroRead : kInventoryRead,
        hero ? kHeroReadBytes : kInventoryReadBytes, hero ? HeroEquipmentRead : InventoryEquipmentRead,
        [hero, argument](void* form) { InvokeEquipmentPreview(hero ? kHeroRender : kInventoryRender, form, argument); }) &&
        (hero ? HeroAbiMatches() : InventoryAbiMatches());
}

bool PaintReadbackMatches(const PreviewDraw& draw) {
    if (!RangeReadable(draw.paint, kPaintBytes) || !RangeReadable(draw.form + kHeroPaintOffset, kPaintBytes))
        return false;
    const auto* paint = reinterpret_cast<const unsigned char*>(draw.paint);
    const auto* destination = reinterpret_cast<const unsigned char*>(draw.form + kHeroPaintOffset);
    return memcmp(paint, destination, 0x114u) == 0 &&
        memcmp(paint + 0x11Cu, destination + 0x11Cu, sizeof(unsigned)) == 0 && paint[0x12Cu] == destination[0x12Cu];
}

bool InventoryViewMatches(unsigned image, DWORD thread, const NativeLastStandInventoryView& view) {
    NativeLastStandInventoryView current;
    return ReadCurrentNativeLastStandInventory(image, thread, &current) &&
        current.lobby == view.lobby && current.form == view.form && current.movie == view.movie &&
        current.nativeItem == view.nativeItem && current.loadout == view.loadout;
}

bool HeroViewMatches(unsigned image, const NativeHeroMovieView& view, const NativeLastStandHostLoadout& stock) {
    NativeHeroMovieView current;
    NativeLastStandHostLoadout live;
    return view.memberRow <= 2u && ReadCurrentNativeHeroSelection(image, &current) && current == view &&
        ReadNativeLastStandHeroLoadout(image, current, stock.heroPbg, &live) && live == stock;
}

bool ResolveCompanionPreviewActor(unsigned image, unsigned item, unsigned heroPbg) {
    lss::ui::HeroSelectionCopiedRow roster[kNativeHeroSelectorCapacity];
    unsigned count = 0u;
    if (!heroPbg || !CopyNativeHeroRoster(image, roster, ARRAYSIZE(roster), &count) ||
        item >= count || roster[item].pbg != heroPbg) return false;
    for (unsigned index = 0u; index < count; ++index)
        if (index != item && roster[index].pbg == heroPbg) return false;
    return true;
}

bool CaptureCompanionPreview(unsigned image, const NativeLastStandCompanionInventoryOwner& owner,
                             unsigned actorNativeItem, const NativeLastStandInventoryRecord& projected,
                             CompanionInventoryPreview* preview) {
    if (!IsCurrentNativeLastStandCompanionInventory(image, owner) ||
        !ResolveCompanionPreviewActor(image, actorNativeItem, projected.heroPbg)) return false;

    auto& view = preview->view;
    if (!ReadCurrentNativeLastStandInventory(image, owner.uiThread, &view) || view.lobby != owner.lobby.form ||
        view.form != owner.inventory.form || view.movie != owner.inventory.movie) return false;

    auto& draw = preview->draw;
    draw.kind = Preview::Inventory;
    draw.form = view.form;
    draw.movie = view.movie;
    draw.nativeItem = view.nativeItem;
    if (draw.form > UINT_MAX - kInventoryRendererOffset - sizeof(unsigned) ||
        !ReadU32(draw.form + kInventoryRendererOffset, &draw.renderer) ||
        !CaptureDraw(view.loadout, projected, projected.heroPbg, &draw) ||
        actorNativeItem >= draw.provider.Count()) return false;

    // Validate the companion's native PBG separately from the form's carrier.
    // Only the private row vector points the carrier index at this projection.
    preview->actorSlot = draw.provider.begin + actorNativeItem * sizeof(unsigned);
    if (!ReadU32(preview->actorSlot, &preview->actorRow) ||
        !RangeReadable(preview->actorRow, sizeof(preview->actor))) return false;
    preview->actor = *reinterpret_cast<const NativeLastStandInventoryRecord*>(preview->actorRow);
    return preview->actor.heroPbg == projected.heroPbg && IsCurrentNativeLastStandCompanionInventory(image, owner);
}

bool CompanionPreviewUnchanged(unsigned image, const NativeLastStandCompanionInventoryOwner& owner,
                               const CompanionInventoryPreview& preview) {
    unsigned actorAfter = 0u;
    return InventoryViewMatches(image, owner.uiThread, preview.view) &&
        IsCurrentNativeLastStandCompanionInventory(image, owner) &&
        ReadU32(preview.actorSlot, &actorAfter) && actorAfter == preview.actorRow &&
        RangeReadable(actorAfter, sizeof(preview.actor)) &&
        memcmp(reinterpret_cast<const void*>(actorAfter), &preview.actor, sizeof(preview.actor)) == 0;
}

bool InventoryActorMatches(unsigned renderer, unsigned heroPbg) {
    unsigned begin = 0u, end = 0u, actor = 0u, pbg = 0u;
    return renderer && renderer <= UINT_MAX - kRendererActorsOffset - 2u * sizeof(unsigned) &&
        ReadU32(renderer + kRendererActorsOffset, &begin) &&
        ReadU32(renderer + kRendererActorsOffset + sizeof(unsigned), &end) &&
        begin && end > begin && end - begin == sizeof(unsigned) && ReadU32(begin, &actor) &&
        actor && actor <= UINT_MAX - kRendererActorPbgOffset - sizeof(unsigned) &&
        ReadU32(actor + kRendererActorPbgOffset, &pbg) && pbg == heroPbg;
}

} // namespace

bool ObserveNativeLastStandHeroEquipment(unsigned image, DWORD uiThread,
                                        NativeLastStandHeroEquipmentProjection project) {
    if (!project || !VerifiedUiThread(image, uiThread)) return false;
    if (heroEquipmentProbe) {
        if (heroProjectionThread != uiThread || heroProjection != project || !HeroEquipmentProbeIntact())
            return false;
        (void)InstallTwinLinkedPreviewHooks(uiThread);
        return true;
    }

    // Opening Select Hero, selecting a portrait and changing the palette each
    // build the same native model from the same inventory row.
    constexpr unsigned char openCall[] = LSS_PREVIEW_HERO_OPEN_CONSTRUCTOR_CALL_BYTES;
    constexpr unsigned char selectCall[] = LSS_PREVIEW_HERO_SELECT_CONSTRUCTOR_CALL_BYTES;
    if (!HeroAbiMatches() || !CodeMatches(kHeroOpenConstructorCaller - sizeof(openCall), openCall) ||
        !CodeMatches(kHeroSelectConstructorCaller - sizeof(selectCall), selectCall)) return false;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&HeroEquipmentRead), &module)) return false;
    static ScopedEquipmentRead read(kHeroRead, kHeroReadBytes, HeroEquipmentRead);
    if (!read.Intact()) return false;
    heroProjectionThread = uiThread;
    heroProjection = project;
    heroEquipmentProbe = &read;
    (void)InstallTwinLinkedPreviewHooks(uiThread);
    return true;
}

bool RenderNativeLastStandHeroEquipmentPreview(unsigned image, DWORD uiThread,
                                              const NativeHeroMovieView& view,
                                              const NativeLastStandHostLoadout& stock,
                                              const NativeLastStandInventoryRecord& projected,
                                              const void* paint) {
    if (!VerifiedUiThread(image, uiThread)) return false;
    (void)InstallTwinLinkedPreviewHooks(uiThread);
    const RenderScope scope(uiThread);
    if (!scope.Held() || !HeroViewMatches(image, view, stock)) return false;
    PreviewDraw draw = {};
    draw.kind = Preview::Hero;
    draw.form = reinterpret_cast<unsigned>(view.panel);
    draw.movie = view.movie;
    draw.nativeItem = view.nativeItem;
    draw.paint = reinterpret_cast<unsigned>(paint);
    if (draw.form > UINT_MAX - kHeroPaintOffset - kPaintBytes || draw.paint > UINT_MAX - kPaintBytes ||
        !RangeReadable(draw.paint, kPaintBytes) ||
        (draw.paint < draw.form + kHeroPaintOffset + kPaintBytes &&
         draw.paint + kPaintBytes > draw.form + kHeroPaintOffset) ||
        !ReadU32(draw.form + kHeroRendererOffset, &draw.renderer) ||
        !CaptureDraw(stock, projected, stock.heroPbg, &draw)) return false;
    return DrawEquipment(&draw, paint) && HeroViewMatches(image, view, stock) && PaintReadbackMatches(draw);
}

bool RenderNativeLastStandInventoryEquipmentPreview(unsigned image, DWORD uiThread,
                                                   const NativeLastStandInventoryView& view,
                                                   const NativeLastStandInventoryRecord& projected) {
    if (!VerifiedUiThread(image, uiThread)) return false;
    (void)InstallTwinLinkedPreviewHooks(uiThread);
    const RenderScope scope(uiThread);
    if (!scope.Held() || !InventoryViewMatches(image, uiThread, view)) return false;
    PreviewDraw draw = {};
    draw.kind = Preview::Inventory;
    draw.form = view.form;
    draw.movie = view.movie;
    draw.nativeItem = view.nativeItem;
    if (draw.form > UINT_MAX - kInventoryRendererOffset - sizeof(unsigned) ||
        !ReadU32(draw.form + kInventoryRendererOffset, &draw.renderer) ||
        !CaptureDraw(view.loadout, projected, view.loadout.heroPbg, &draw)) return false;
    return DrawEquipment(&draw, nullptr) && InventoryViewMatches(image, uiThread, view);
}

bool RenderNativeLastStandCompanionInventoryEquipmentPreview(
    unsigned image, const NativeLastStandCompanionInventoryOwner& owner, unsigned actorNativeItem,
    const NativeLastStandInventoryRecord& projected, const void* paint) {
    if (!VerifiedUiThread(image, owner.uiThread)) return false;
    (void)InstallTwinLinkedPreviewHooks(owner.uiThread);
    const RenderScope scope(owner.uiThread);
    CompanionInventoryPreview preview = {};
    return scope.Held() && CompanionInventoryActorAbiMatches() &&
        CaptureCompanionPreview(image, owner, actorNativeItem, projected, &preview) &&
        DrawEquipment(&preview.draw, nullptr) && CompanionPreviewUnchanged(image, owner, preview) &&
        InventoryActorMatches(preview.draw.renderer, preview.actor.heroPbg) &&
        (!paint || ApplyNativeLastStandRendererPreviewPaint(image, owner.uiThread, preview.draw.renderer, paint)) &&
        CompanionPreviewUnchanged(image, owner, preview) &&
        InventoryActorMatches(preview.draw.renderer, preview.actor.heroPbg);
}

bool RefreshNativeLastStandInventorySummary(unsigned image, DWORD uiThread,
                                            const NativeLastStandInventoryView& view,
                                            const NativeLastStandInventoryRecord& projected) {
    if (projected.reserved[0] >= 0x7F800000u || !VerifiedUiThread(image, uiThread)) return false;
    const RenderScope scope(uiThread);
    if (!scope.Held() || !InventorySummaryAbiMatches() || !InventoryViewMatches(image, uiThread, view))
        return false;
    PreviewDraw draw = {};
    draw.kind = Preview::InventoryStats;
    draw.form = view.form;
    draw.movie = view.movie;
    draw.nativeItem = view.nativeItem;
    if (draw.form > UINT_MAX - kInventoryRendererOffset - sizeof(unsigned) ||
        !ReadU32(draw.form + kInventoryRendererOffset, &draw.renderer) ||
        !CaptureDraw(view.loadout, projected, view.loadout.heroPbg, &draw)) return false;
    if (!WithProjectedEquipmentRead(&draw, kInventoryStatsRead, kInventoryReadBytes, InventoryStatsRead,
            [](void* form) { InvokeInventoryStats(kInventoryStats, form); }) ||
        !InventoryViewMatches(image, uiThread, view)) return false;
    draw.kind = Preview::InventoryAbilitiesAndTraits;
    return WithProjectedEquipmentRead(&draw, kInventoryAbilitiesAndTraitsRead, kInventoryAbilitiesAndTraitsReadBytes,
        InventoryAbilitiesAndTraitsRead,
        [](void* form) { InvokeEquipmentPreview(kInventoryAbilitiesAndTraits, form, form); }) &&
        InventorySummaryAbiMatches() && InventoryViewMatches(image, uiThread, view);
}

bool RefreshNativeLastStandCompanionInventorySummary(
    unsigned image, const NativeLastStandCompanionInventoryOwner& owner, unsigned actorNativeItem,
    const NativeLastStandInventoryRecord& projected) {
    const unsigned experience = projected.reserved[0];
    if (!VerifiedUiThread(image, owner.uiThread) || experience >= 0x7F800000u) return false;
    const RenderScope scope(owner.uiThread);
    CompanionInventoryPreview preview = {};
    if (!scope.Held() || !InventorySummaryAbiMatches() ||
        !CaptureCompanionPreview(image, owner, actorNativeItem, projected, &preview)) return false;

    auto& draw = preview.draw;
    draw.kind = Preview::InventoryStats;
    if (!WithProjectedEquipmentRead(&draw, kInventoryStatsRead, kInventoryReadBytes, InventoryStatsRead,
            [](void* form) { InvokeInventoryStats(kInventoryStats, form); }) ||
        !CompanionPreviewUnchanged(image, owner, preview)) return false;

    draw.kind = Preview::InventoryAbilitiesAndTraits;
    return WithProjectedEquipmentRead(&draw, kInventoryAbilitiesAndTraitsRead, kInventoryAbilitiesAndTraitsReadBytes,
        InventoryAbilitiesAndTraitsRead,
        [](void* form) { InvokeEquipmentPreview(kInventoryAbilitiesAndTraits, form, form); }) &&
        InventorySummaryAbiMatches() && CompanionPreviewUnchanged(image, owner, preview);
}

} // namespace lss::dow2
