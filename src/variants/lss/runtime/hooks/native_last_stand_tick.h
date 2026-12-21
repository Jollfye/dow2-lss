#pragma once

#include <windows.h>

extern "C" __declspec(dllexport) int __cdecl LssPollEditableSessionV1(void);

namespace lss::ui {

void TickLobbyUi(unsigned form);
extern unsigned g_ticks;
extern unsigned g_tickReads;
extern unsigned g_tickChanged;
extern unsigned g_tickUnchanged;
extern unsigned g_tickSkipped;
extern unsigned g_tickIdle;

}  // namespace lss::ui
