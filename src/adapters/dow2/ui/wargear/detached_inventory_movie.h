#ifndef LSS_DETACHED_INVENTORY_MOVIE_H
#define LSS_DETACHED_INVENTORY_MOVIE_H

#include <stddef.h>

#include "native_last_stand_inventory.h"

namespace lss::dow2 {

enum class DetachedInventoryPresentation : unsigned char {
    Waiting,
    ProbeUnavailable,
    EquipmentUnavailable,
    MovieOwnershipUnavailable,
    OptionUnavailable,
    DisplayUnavailable,
    Visible,
    MovieControlsUnavailable,
    MovieCatalogueUnavailable,
    EquippedCellUnavailable,
    InventoryListUnavailable
};

struct DetachedInventoryItem {
    unsigned blueprint;
    unsigned cellMask;
    unsigned nativeType;
    int movieSlot;
    const wchar_t* nameW;
    const char* nameA;
    const wchar_t* levelText;
    const wchar_t* basicTextW;
    const char* basicTextA;
    const char* iconPath;
    unsigned quality;
    bool isDefault;
    const wchar_t* positiveText;
    const wchar_t* negativeText;
    const wchar_t* requirementText;
    bool includeDetailText;
};

// Allocates a nonzero monotonically increasing owner token for detached AS2 movie sessions.
unsigned NextDetachedInventoryOwner();

// Configures whether the detached inventory movie accepts stock input routing.
bool SetDetachedInventoryStockInput(unsigned image, DWORD thread,
                                    const NativeLastStandInventoryMovie& movie, bool stock);

// Claims ownership of a detached inventory movie session before staging items.
bool BeginDetachedInventorySession(unsigned image, DWORD thread,
                                   const NativeLastStandInventoryMovie& movie, unsigned owner,
                                   bool nativeTooltips = false);

// Appends one item option to the active detached inventory movie session.
bool AddDetachedInventoryItem(unsigned image, DWORD thread,
                              const NativeLastStandInventoryMovie& movie, unsigned owner,
                              const DetachedInventoryItem& item);

// Polls the active hovered slot/comparison encoding (0 when idle).
bool PollDetachedInventoryHover(unsigned image, DWORD thread,
                                const NativeLastStandInventoryMovie& movie,
                                unsigned owner, unsigned* hoverOut);

bool CopyDetachedInventoryText(unsigned image, unsigned id, wchar_t* out, unsigned capacity);

// Formats the hero level and experience progress strings using game Localizer imports.
bool FormatDetachedInventoryProgress(unsigned image, unsigned level, unsigned currentXp,
                                     unsigned requiredXp, unsigned maxLevel,
                                     wchar_t* levelOut, size_t levelCap,
                                     wchar_t* xpOut, size_t xpCap, unsigned* fullOut);

// Pushes equipped cell bindings and progress display state to the detached inventory movie.
DetachedInventoryPresentation PresentDetachedInventory(unsigned image, DWORD thread,
                                                       const NativeLastStandInventoryMovie& movie,
                                                       unsigned owner,
                                                       const unsigned (&slotValues)[7],
                                                       const wchar_t* levelText,
                                                       const wchar_t* xpText,
                                                       unsigned full,
                                                       bool mainTwoHanded,
                                                       unsigned acceptedEdit);

// Polls one queued user edit command from the detached inventory movie (0 when idle).
bool PollDetachedInventoryCommand(unsigned image, DWORD thread,
                                  const NativeLastStandInventoryMovie& movie,
                                  unsigned owner, unsigned* commandOut);

// Releases detached inventory movie ownership for the given owner token.
void EndDetachedInventorySession(unsigned image, DWORD thread,
                                 const NativeLastStandInventoryMovie& movie, unsigned owner);

}  // namespace lss::dow2

#endif
