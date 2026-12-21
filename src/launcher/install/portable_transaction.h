#ifndef LSS_PORTABLE_TRANSACTION_H
#define LSS_PORTABLE_TRANSACTION_H

// The launcher owns the policy and the fixed list of paths.  This module only
// publishes that list and recovers it; journal input never supplies paths.
#include <windows.h>

namespace lss_install {

enum { kMaxFiles = 64, kHashChars = 65, kTagChars = 33 };
enum ActionKind { kReplace = 1, kRemove = 2 };
enum BeforeStore { kUndo = 0 };

struct Action {
    unsigned index;                 // indexes the caller's immutable allowlist
    unsigned kind;
    unsigned before_exists;
    unsigned before_store;
    char before_hash[kHashChars];
    char after_hash[kHashChars];    // empty for kRemove
};

struct Payload {
    const void* bytes;
    unsigned byte_count;
};

struct Plan {
    unsigned action_count;
    Action action[kMaxFiles + 1];
    Payload payload[kMaxFiles + 1];
};

// Path identities are compiled and never supplied by a journal.
struct Context {
    const char* const* relative_paths;
    unsigned path_count;
    HANDLE mutex;
    HANDLE directories[256];
    char directory_paths[256][MAX_PATH * 2];
    unsigned directory_count;
    HANDLE protected_files[kMaxFiles + 1];
    unsigned protected_count;
    // The held root mutex protects selection and recovery of the B manifest.
    const char* compiled_paths[kMaxFiles + 1];
    bool compiled_recovery;
    bool compiled_recovered;
    bool compiled_consumer_manifest; // explicitly selected compiled policy
    bool compiled_closed; // tombstone prevents use after close
    HANDLE compiled_owner_thread;
    // Bounded strict UTF-8 is internal only; filesystem calls convert to W.
    char root_utf8[MAX_PATH * 2];
    char state_utf8[MAX_PATH * 2];
};

// Opens the B consumer transaction with a Unicode game-root path.
bool OpenCompiledContextW(Context* c, const wchar_t* root, char* why, unsigned why_cap);
// Compiled contexts are thread-affine: the thread that opened the context must
// perform every operation and close it. This reports a wrong-thread refusal;
// Closing likewise leaves a wrong-thread compiled context untouched.
bool CloseCompiledContext(Context* c, char* why, unsigned why_cap);
// Remove transient idle transaction artifacts and empty owned mod subdirectories.
bool ClearIdleStateMarker(Context* c, char* why, unsigned why_cap);
// Discard an unrecoverable/drifted transaction strictly inside c->state_utf8 so
// an explicit repair/install/remove can rewrite allowlisted files safely.
bool ResetAbortedTransaction(Context* c, char* why, unsigned why_cap);
// Best-effort cleanup of the retired root-level *-Install-State directory.
bool CleanupLegacyStateDirectory(Context* c);
bool Inspect(Context* c, unsigned index, bool* exists, char hash[kHashChars],
             unsigned long long* size, char* why, unsigned why_cap);
bool ProtectUnchanged(Context* c, unsigned index, const char hash[kHashChars],
                      char* why, unsigned why_cap);
bool HashBytes(const void* bytes, unsigned size, char hash[kHashChars]);

#if defined(LSS_LAUNCHER_FINAL_STAND)
struct StockPatchIdentity {
    unsigned size;
    char sha256[kHashChars];
};
StockPatchIdentity FinalStandStockPatch();
bool ProbeFinalStandStockPatch(const wchar_t* game_root, StockPatchIdentity* out);
// Keep the verified stock handles until the caller finishes the install.
bool SnapshotFinalStandInputs(Context* c, void* patch, unsigned size, const char* expected_sha256);
// Remove only the fixed INI, using one guarded handle for observation and deletion.
bool RemoveFinalStandSettings(Context* c);
#endif

// Recovery is deliberately called before stage verification.  dry_run is
// read-only and reports a pending journal instead of changing it.
// Recover the current journal under the mutex acquired by
// OpenCompiledContextW before selecting the consumer manifest.
bool RecoverCompiled(Context* c, bool dry_run, char* why, unsigned why_cap);

// Select the fixed consumer allowlist after successful compiled recovery.
// Selection does not grant file ownership by itself.
bool SelectConsumerManifest(Context* c, char* why, unsigned why_cap);

// Prepare and publish one journalled generation. Failed operations retain
// recoverable evidence and restore checked preimages when safe.
bool Apply(Context* c, const Plan* plan, bool dry_run, char* why, unsigned why_cap);

#ifdef LSS_INSTALL_TESTING
typedef void (*FaultHook)(const char* boundary, unsigned action_index);
void SetFaultHook(FaultHook hook);
#endif

} // namespace lss_install
#endif
