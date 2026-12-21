#ifndef LSS_PACKAGE_INSTALL_H
#define LSS_PACKAGE_INSTALL_H

#include "portable_transaction.h"

// Package installer contract for LSS and LSSFS releases.
namespace lss_package_install {

enum { kNoFileIndex = ~0u, kMaxStageFiles = lss_install::kMaxFiles };
enum ManifestId { kNoManifest = 0, kConsumerManifest = 1 };
enum RetentionChoice { kKeepSettings = 1, kDeleteSettings = 2 };
enum InstallIntent { kInstallNormally = 0, kRepairCurrent = 1 };

enum Refusal {
    kSuccess = 0,
    kInvalidArgument,
    kUnsupportedManifestOrRelease,
    kBusy,
    kUnsafePathOrIdentity,
    kPendingRecovery,
    kInvalidJournal,
    kInvalidReceipt,
    kStageIdentityMismatch,
    kOwnedFileDrift,
    kBorrowedFileConflict,
    kOriginalMissingOrChanged,
    kUnownedFileConflict,
    kSettingsRecoveryRequired,
    kSettingsIdentityChanged,
    kSettingsUnsupported,
    kTransactionFailure,
    kNotImplemented,
    kSettingsParentAbsent,
    kGameRunningOrCensusUnavailable,
    kSettingsMalformed
};

struct Result {
    Refusal refusal;
    unsigned file_index; // compiled index, or kNoFileIndex
    bool recovery_pending; // evidence is retained; false may also mean not yet checked
};

// Supplied from the launcher build's compiled release identity, never parsed
// from an on-disk state file. stage_relative_path is compiled data.
struct CompiledStageFile {
    unsigned file_index;
    const wchar_t* stage_relative_path;
    unsigned long long byte_count;
    char sha256[lss_install::kHashChars];
};
struct CompiledRelease {
    ManifestId manifest;
    unsigned generation; // nonzero
    unsigned file_count;
    const CompiledStageFile* files;
};
struct StageIdentity {
    const wchar_t* root;
    const CompiledRelease* release;
    // An in-memory stage supplies immutable bytes indexed by the compiled
    // file table for the duration of Install.
    const lss_install::Payload* payloads = nullptr;
    unsigned payload_count = 0;
};
enum SettingsInspection { kSettingsUnknown = 0, kSettingsAbsent, kSettingsPresent, kSettingsInvalid };
struct InspectionPolicy {
    const CompiledRelease* release = nullptr;
};
struct Inspection {
    SettingsInspection settings;
    unsigned defaulted_fields, defaulted_groups, pending_groups;
    unsigned package_files_checked;
    unsigned package_files_present;
    unsigned package_files_matching;
    unsigned package_files_mismatched;
    unsigned first_drift_index;
    bool launcher_present;
    bool launcher_matches;
};

// Session owns exactly one existing transaction context. It must neither be
// copied nor used concurrently. All operations, Close and destruction must run
// on the thread which opened it; the lock remains held until that thread closes.
class Session {
public:
    Session();
    ~Session();
private:
    Session(const Session&);
    Session& operator=(const Session&);
    lss_install::Context context_;
    bool open_;
    friend bool Open(Session*, const wchar_t*, Result*);
    friend void Close(Session*);
    friend bool Recover(Session*, bool, Result*);
    friend bool RecoverForWrite(Session*, Result*);
    friend bool Inspect(Session*, const InspectionPolicy&, Inspection*, Result*);
    friend bool Install(Session*, const StageIdentity&, Result*, InstallIntent);
    friend bool Uninstall(Session*, RetentionChoice, Result*, const CompiledRelease*);
};

// Open acquires the root-identity mutex without reading paths from disk.
// Recover selects a compiled allowlist while retaining that very same mutex.
// read_only reports pending recovery without changing it. A missing LSS
// directory is a clean, settings-absent state on a fresh installation.
bool Open(Session* session, const wchar_t* game_root, Result* result);
void Close(Session* session);
bool Recover(Session* session, bool read_only, Result* result);
// Inspect checks allowlisted payload files directly against the supplied
// compiled release identity. Never fails solely due to missing, outdated,
// or overwritten mod files.
bool Inspect(Session* session, const InspectionPolicy& policy, Inspection* inspection, Result* result);
// Installs, updates, or repairs all allowlisted payload files to match the
// running launcher's compiled release while preserving existing user settings.
bool Install(Session* session, const StageIdentity& stage, Result* result,
             InstallIntent intent = kInstallNormally);
// Removes all present allowlisted mod files cleanly regardless of whether they
// match the current build. The explicit settings choice applies to LSS.ini / LSSFS.ini.
bool Uninstall(Session* session, RetentionChoice choice, Result* result,
               const CompiledRelease* release = nullptr);

#ifdef LSS_INSTALL_TESTING
// Test-only seam for the native process enumeration; null restores Win32.
// The callback API is unavailable in shipping builds.
struct CensusTestApi {
    HANDLE (WINAPI *snapshot)(DWORD, DWORD);
    BOOL (WINAPI *first)(HANDLE, void*);
    BOOL (WINAPI *next)(HANDLE, void*);
    BOOL (WINAPI *close)(HANDLE);
    DWORD (WINAPI *last_error)();
};
void SetCensusTestApi(const CensusTestApi* api);
#endif

} // namespace lss_package_install
#endif
