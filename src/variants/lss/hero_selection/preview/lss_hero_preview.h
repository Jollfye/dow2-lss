#pragma once

#include "../../../../core/session/profiles/frozen_paint.h"
#include "../../../../utils/scoped_bool_flag.h"

namespace lss { struct HeroPaint; }

namespace lss::ui {

struct DetachedAiCustomDraft;
struct HostNativeEditorIdentity;

extern bool g_hostRestoreBypass;
extern bool g_syncingCompanionPaintDropdown;

struct ScopedLssHostRestoreBypass {
    lss::ScopedBoolFlag guard;
    ScopedLssHostRestoreBypass() : guard(g_hostRestoreBypass) {}
};

struct ScopedLssCompanionPaintSync {
    lss::ScopedBoolFlag guard;
    ScopedLssCompanionPaintSync() : guard(g_syncingCompanionPaintDropdown) {}
};

bool EnsureLssHeroEquipmentProbe();

// Host hero selector equipment preview (SOLO / AI only; VANILLA passes through unmodified).
bool RefreshLssHostHeroEquipmentPreview(const HostNativeEditorIdentity& id, const char* phase);
bool LssHeroPreviewHostBusy();

// Companion hero selector paint dropdown & preview lifecycle.
bool BindLssCompanionPaint(unsigned panel, unsigned generation);
bool UnbindLssCompanionPaint();
bool PresentLssCompanionHeroPreview(unsigned panel, const char* phase);
bool CaptureLssCompanionCurrentPaint(unsigned panel, lss::HeroPaint* out = nullptr);
bool RestoreLssAiHostSelection(unsigned panel, bool terminalHeroCancel = false);
const void* ResolveLssCompanionDraftPaintDefinition(const DetachedAiCustomDraft& draft,
                                                    lss::HeroPaint* current = nullptr);
lss::HeroPaint LssCompanionDraftPaint(const DetachedAiCustomDraft& draft);

// Hero roster + companion paint lookup / validation / start freeze helpers.
bool ResolveLssHeroRosterEntry(unsigned hero, unsigned* nativeItemOut, unsigned* heroPbgOut);
bool ValidateLssCompanionPaint(unsigned hero, const lss::HeroPaint& paint);
bool ResolveLssCompanionStartPaint(unsigned hero, const lss::HeroPaint& saved, lss::HeroPaint& current,
                                   char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP], LssArmyPainterPalette* palette);
bool ResolveLssCompanionRandomPaint(unsigned hero, unsigned seed, unsigned drawIndex,
                                    char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                    lss::HeroPaint* identityOut);

}  // namespace lss::ui
