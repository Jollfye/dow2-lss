#ifndef LSS_LEVEL_CONTROL_LABELS_H
#define LSS_LEVEL_CONTROL_LABELS_H

namespace lss::ui {

inline constexpr unsigned kSlotLevelMax = 20u;
inline constexpr unsigned kSlotLevelItemCount = kSlotLevelMax;
inline constexpr const wchar_t* kSlotLevelLabels[kSlotLevelItemCount] = {
    L"Level 1", L"Level 2", L"Level 3", L"Level 4", L"Level 5",
    L"Level 6", L"Level 7", L"Level 8", L"Level 9", L"Level 10",
    L"Level 11", L"Level 12", L"Level 13", L"Level 14", L"Level 15",
    L"Level 16", L"Level 17", L"Level 18", L"Level 19", L"Level 20"
};

} // namespace lss::ui

#endif
