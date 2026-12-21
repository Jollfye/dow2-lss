#pragma once

namespace lss::ui {

struct NativeCountdownChatPorts {
    const bool& installed;
    const bool& gameImage;
    const unsigned& enabled;
    unsigned preferredImageBase;
    const char* seenExecutableSha;
    const char* expectedExecutableSha;
    const bool& startInHandler;
    const bool& inHandler;
    const unsigned& stubPage;
    bool (*stubPageReady)();
    bool (*debriefSeen)();
};

const NativeCountdownChatPorts& NativeCountdownChatBindings();
bool NativeCountdownChatPinsOk();
bool InstallNativeCountdownChat();
bool RestoreNativeCountdownChat();

}  // namespace lss::ui
