#pragma once

#include "../../../../core/model/rules/session_rules.h"

namespace lss::ui {

void TryNativeSlotKindLabels(unsigned form);
void PublishLobbyLocalizedText(unsigned form);
void EnsureLssInviteLinkLocalization(unsigned imageBase);
const wchar_t* LssCopyLinkTooltip();
const wchar_t* LssLinkCopiedTooltip();
const wchar_t* LssStaleLobbyTitle();
const wchar_t* LssStaleLobbyBody();
const wchar_t* StartBlockTooltipForReason(lss::AiStartBlockReason reason);
const wchar_t* GuestHostControlsStartTooltip();

}  // namespace lss::ui
