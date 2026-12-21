#ifndef LSS_CONFIG_SERVICE_H
#define LSS_CONFIG_SERVICE_H

#include "../../core/model/rules/last_stand_settings.h"

namespace lss {

// LSS.ini version and storage bounds shared by launcher and runtime.
enum { kSettingsVersion = 1, kSettingsReadMax = 65536, kSettingsPathMax = 520 };
enum SettingsStatus {
    CONFIG_OK, CONFIG_ABSENT, CONFIG_FUTURE_VERSION, CONFIG_UNREADABLE,
    CONFIG_UNSAFE_PATH, CONFIG_MALFORMED, CONFIG_CONFLICT,
    CONFIG_VALIDATION_REQUIRED, CONFIG_INVALID_UPDATE, CONFIG_IO_FAILED,
    CONFIG_RECOVERY_REQUIRED
};
enum SettingsRetentionChoice { CONFIG_KEEP_SETTINGS, CONFIG_REMOVE_SETTINGS };

struct SettingsReport {
    unsigned defaulted_fields, defaulted_groups, pending_groups;
};

enum SettingsPresence { SETTINGS_ABSENT, SETTINGS_PRESENT };
struct SettingsFileId { unsigned volume, file_high, file_low; };
struct SettingsObservation {
    SettingsPresence presence;
    SettingsFileId parent, file;
    unsigned byte_count;
    char sha256[65];
};
struct SettingsPreparedCommit {
    unsigned revision, token;
    SettingsObservation expected_before;
    unsigned output_bytes;
    char output_sha256[65];
};
struct SettingsStagedCommit {
    SettingsPreparedCommit prepared;
    SettingsFileId staged_file;
};
enum SettingsRecoveryOutcome {
    SETTINGS_RECOVERY_NONE, SETTINGS_RECOVERED_OLD, SETTINGS_RECOVERED_NEW
};

struct ConfigurationPlanState;

// Callbacks borrow context; the caller keeps it valid until replaced or the
// service is destroyed. Return CONFIG_PENDING when native data or its required
// thread/context is unavailable. Pending data is never Ready or applied.
struct NativeSettingsValidation {
    void* context;
    SettingsValidation (*gear)(void*, unsigned hero, unsigned level, const HeroGear&);
    SettingsValidation (*paint)(void*, unsigned hero, const HeroPaint&);
};

// A single owner per process, called serially. Launcher and runtime use the same
// source in mutually exclusive phases under their existing process guards.
class ConfigurationService {
public:
    explicit ConfigurationService(const char* ini_path, const NativeSettingsValidation* native = 0);
    ~ConfigurationService();
    SettingsStatus Load(SettingsReport* report);
    // Rechecks pending in-memory groups only; no read, write or session publication.
    SettingsStatus RevalidatePending(const NativeSettingsValidation* native, SettingsReport* report);
    SettingsStatus Commit(const LastStandSettings& candidate, unsigned expected_revision,
                          SettingsReport* report);
    bool CopyLoadedObservation(SettingsObservation* out) const;
    // Observe raw LSS.ini bytes without parsing, for an explicit uninstall
    // choice. CONFIG_ABSENT is a successful observation; when the parent is
    // absent its identity is zero. On other failures the output is unchanged.
    SettingsStatus ObserveForRemoval(SettingsObservation* observed);
    // Delete only the same observed file. A changed parent, presence, identity
    // or bytes is a conflict. CONFIG_ABSENT means the observed absence remains.
    SettingsStatus RemoveSettings(const SettingsObservation& expected);
    SettingsStatus PrepareCommit(const LastStandSettings& candidate, unsigned expected_revision,
        const SettingsObservation& expected_before, SettingsPreparedCommit* prepared, SettingsReport* report);
    SettingsStatus StageCommit(const SettingsPreparedCommit& prepared, SettingsStagedCommit* staged);
    SettingsStatus PublishStaged(const SettingsStagedCommit& staged);
    SettingsStatus FinishStaged(const SettingsStagedCommit& staged);
    SettingsStatus AbortStaged(const SettingsStagedCommit& staged);
    SettingsStatus Recover(SettingsRecoveryOutcome* outcome);
    const LastStandSettings& snapshot() const { return snapshot_; }
    unsigned revision() const { return revision_; }
    SettingsStatus status() const { return status_; }
    // Copy settings, owner-computed origins and revision together. False
    // means no verified snapshot/draft and leaves all outputs unchanged.
    bool CopySnapshotWithOrigins(LastStandSettings* settings,
                                 LastStandSettingsOrigins* origins,
                                 unsigned* revision) const;

private:
    ConfigurationService(const ConfigurationService&);
    ConfigurationService& operator=(const ConfigurationService&);
    SettingsStatus PrepareCommitInternal(const LastStandSettings& candidate, unsigned expected_revision,
        const SettingsObservation& expected_before, SettingsPreparedCommit* prepared,
        SettingsReport* report, bool compatibility);
    SettingsStatus StageCommitInternal(const SettingsPreparedCommit& prepared,
                                       SettingsStagedCommit* staged);
    SettingsStatus AbortStagedInternal(const SettingsStagedCommit& staged,
                                       bool allow_foreign_new_destination);
    SettingsStatus AbortFailedCommit(SettingsStatus failure);
    void ForgetRemovedSettings();
    void DiscardPlan();
    char path_[kSettingsPathMax];
    char loaded_hash_[65];
    NativeSettingsValidation native_;
    LastStandSettings snapshot_;
    LastStandSettingsOrigins origins_;
    unsigned revision_;
    SettingsStatus status_;
    bool loaded_absent_;
    bool origins_available_;
    SettingsObservation loaded_observation_;
    bool loaded_observation_available_;
    unsigned next_plan_token_;
    ConfigurationPlanState* plan_;
};

} // namespace lss
#endif
