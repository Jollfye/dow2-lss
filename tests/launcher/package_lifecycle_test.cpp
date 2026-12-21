#include "tests/support/allure_test_helpers.h"
#include "../../src/launcher/install/install_manifest.h"
#include "../../src/launcher/install/package_install.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
namespace install = lss_package_install;

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckNe;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

constexpr const char* kFeatureName =
#ifdef LSS_LAUNCHER_FINAL_STAND
    "Final Stand Add-On Package Installer Lifecycle";
#else
    "Standalone LSS Package Installer Lifecycle";
#endif

constexpr const char* kVariantLabel =
#ifdef LSS_LAUNCHER_FINAL_STAND
    "LSSFS";
#else
    "LSS";
#endif

std::string PathUtf8(const fs::path& p) {
    return p.u8string();
}

bool WriteBytes(const fs::path& file, const std::string& bytes) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return false;
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    if (!output.is_open()) return false;
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    return output.good();
}

bool ReadBytes(const fs::path& file, std::string* out) {
    if (!out) return false;
    std::ifstream input(file, std::ios::binary);
    if (!input.good()) return false;
    *out = std::string(std::istreambuf_iterator<char>(input), {});
    return true;
}

#ifdef LSS_LAUNCHER_FINAL_STAND
// Recognizable i386 DLL header with no program or section data.
std::string FixtureDll(char marker) {
    IMAGE_DOS_HEADER dos{};
    dos.e_magic = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = sizeof(dos);
    const DWORD signature = IMAGE_NT_SIGNATURE;
    IMAGE_FILE_HEADER coff{};
    coff.Machine = IMAGE_FILE_MACHINE_I386;
    coff.SizeOfOptionalHeader = sizeof(WORD);
    coff.Characteristics = IMAGE_FILE_DLL;
    const WORD pe32 = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    std::string bytes(reinterpret_cast<const char*>(&dos), sizeof(dos));
    bytes.append(reinterpret_cast<const char*>(&signature), sizeof(signature));
    bytes.append(reinterpret_cast<const char*>(&coff), sizeof(coff));
    bytes.append(reinterpret_cast<const char*>(&pe32), sizeof(pe32));
    bytes.resize(96, marker);
    return bytes;
}
#endif

struct FixturePackage {
    std::string bytes[install::kPayloadCount];
    std::wstring paths[install::kPayloadCount];
    install::CompiledStageFile files[install::kPayloadCount]{};
    lss_install::Payload payloads[install::kPathCount]{};
    install::CompiledRelease release{};
};

bool BuildFixturePackage(const fs::path& root, unsigned generation, FixturePackage* pkg) {
    if (!pkg) return false;
#ifndef LSS_LAUNCHER_FINAL_STAND
    (void)root;
#endif
    pkg->release = {install::kConsumerManifest, generation, install::kPayloadCount, pkg->files};
    for (unsigned i = 0; i < install::kPayloadCount; ++i) {
        const std::string name(install::InstallPath(i));
        pkg->paths[i].assign(name.begin(), name.end());
        auto& file = pkg->files[i];
        file.file_index = i;
        file.stage_relative_path = pkg->paths[i].c_str();
#ifdef LSS_LAUNCHER_FINAL_STAND
        if (i == install::kBorrowedPatchIndex) {
            lss_install::StockPatchIdentity patch{};
            if (!lss_install::ProbeFinalStandStockPatch(root.c_str(), &patch)) {
                CheckTrue("ProbeFinalStandStockPatch succeeds for borrowed patch", false);
                return false;
            }
            file.byte_count = patch.size;
            std::memcpy(file.sha256, patch.sha256, sizeof(patch.sha256));
            if (!ReadBytes(root / L"fsmods/LastStandPatch.dll", &pkg->bytes[i])) {
                CheckTrue("Read fixture LastStandPatch.dll succeeds", false);
                return false;
            }
            continue;
        }
#endif
        pkg->bytes[i] = name + " authored test payload";
        if (i == install::kLauncherIndex || fs::path(name).extension() == ".sga") {
            pkg->bytes[i] += std::to_string(generation);
        }
        const unsigned size = static_cast<unsigned>(pkg->bytes[i].size());
        pkg->payloads[i] = {pkg->bytes[i].data(), size};
        file.byte_count = size;
        if (!lss_install::HashBytes(pkg->bytes[i].data(), size, file.sha256)) {
            CheckTrue("HashBytes succeeds for payload index " + std::to_string(i), false);
            return false;
        }
    }
    return true;
}

enum class Operation { Install, Repair, Keep, Delete };

const char* OperationName(Operation op) {
    switch (op) {
    case Operation::Install: return "Install";
    case Operation::Repair: return "Repair";
    case Operation::Keep: return "UninstallKeepSettings";
    case Operation::Delete: return "UninstallDeleteSettings";
    default: return "Unknown";
    }
}

bool ApplyOperation(const fs::path& root, const FixturePackage& package, Operation operation, install::Result* outResult) {
    install::Session session;
    install::Result result{};
    if (!install::Open(&session, root.c_str(), &result)) {
        if (outResult) *outResult = result;
        CheckEq(std::string("Open installer session for ") + OperationName(operation),
                static_cast<int>(result.refusal), static_cast<int>(install::kSuccess));
        return false;
    }

    bool ok = false;
    if (operation == Operation::Keep || operation == Operation::Delete) {
        ok = install::Uninstall(
            &session,
            operation == Operation::Keep ? install::kKeepSettings : install::kDeleteSettings,
            &result);
    } else {
        const install::StageIdentity stage{nullptr, &package.release, package.payloads, install::kPathCount};
        ok = install::Install(
            &session,
            stage,
            &result,
            operation == Operation::Repair ? install::kRepairCurrent : install::kInstallNormally);
    }
    if (outResult) *outResult = result;
    if (!ok) {
        CheckTrue(std::string("Package operation ") + OperationName(operation) +
                      " succeeds (refusal=" + std::to_string(static_cast<int>(result.refusal)) +
                      ", file_index=" + std::to_string(result.file_index) + ")",
                  false);
    }
    return ok;
}

bool RunInspect(const fs::path& root, const FixturePackage& package, install::Inspection* outInspection) {
    install::Session session;
    install::Result result{};
    if (!install::Open(&session, root.c_str(), &result)) return false;
    const install::InspectionPolicy policy{&package.release};
    return install::Inspect(&session, policy, outInspection, &result);
}

void VerifyPayloadsState(const fs::path& root, const FixturePackage& package, bool expectedInstalled) {
    unsigned checked = 0u;
    unsigned mismatches = 0u;
    for (unsigned i = 0; i < install::kPayloadCount; ++i) {
        const fs::path path = root / package.paths[i];
        ++checked;
        if (expectedInstalled) {
            std::string actual;
            if (!ReadBytes(path, &actual) || actual != package.bytes[i]) {
                ++mismatches;
                CheckTrue("Installed payload matches expected bytes: " + PathUtf8(path.filename()), false);
            }
        } else {
            if (fs::exists(path)) {
                ++mismatches;
                CheckFalse("Removed payload does not exist: " + PathUtf8(path.filename()), true);
            }
        }
    }
    std::ostringstream oss;
    oss << "{\n"
        << "  \"variant\": \"" << kVariantLabel << "\",\n"
        << "  \"generation\": " << package.release.generation << ",\n"
        << "  \"expected_installed\": " << (expectedInstalled ? "true" : "false") << ",\n"
        << "  \"payloads_checked\": " << checked << ",\n"
        << "  \"mismatches\": " << mismatches << "\n"
        << "}";
    AttachJson("Package payload verification summary", oss.str());

    allure::step(expectedInstalled ? "Verify all release payloads match expected bytes"
                                   : "Verify all release payloads were removed",
                 [&]() {
                     CheckEq("All release payloads checked", checked, static_cast<unsigned>(install::kPayloadCount));
                     CheckEq("Zero payload mismatches", mismatches, 0u);
                 });
}

class PackageLifecycleFixtureBase : public ::testing::Test {
public:
    void SetUp() override {
        static unsigned counter = 0u;
        ++counter;
        std::error_code ec;
        const fs::path base = fs::current_path(ec);
        if (ec) return;
        const std::wstring dirName = L"lss_pkg_test_" + std::to_wstring(GetCurrentProcessId()) +
                                     L"_" + std::to_wstring(GetTickCount64()) +
                                     L"_" + std::to_wstring(counter);
        fs::path candidate = (base / dirName).lexically_normal();
        candidate.make_preferred();
        if (fs::create_directory(candidate, ec) && !ec) {
            root_ = candidate;
        }
    }

    void TearDown() override {
        if (!root_.empty()) {
            std::error_code ec;
            fs::remove_all(root_, ec);
        }
    }

    void RunInstallRepairUpdateUninstallAndReinstallLifecycle();
    void RunRefusesInvalidSessionArgumentsAndNonCanonicalRoots();

    fs::path root_;
};

void PackageLifecycleFixtureBase::RunInstallRepairUpdateUninstallAndReinstallLifecycle() {
    allure::test()
        .name(std::string(kVariantLabel) + " package installer handles install, repair, update, uninstall (Keep/Delete), and reinstall")
        .description(
            "When a player installs, repairs, updates, or uninstalls the mod from a Dawn of War II folder, "
            "every mod archive, localization file, launcher, and DLL must stay consistent while respecting the "
            "player's settings retention choice and leaving unrelated game/sibling-mod files untouched.\n\n"
            "This test verifies that:\n\n"
            "1. a fresh installation writes all release payloads and initializes expected variant settings state;\n"
            "2. repairing a drifted installation restores missing/modified files while preserving player settings;\n"
            "3. updating to a newer generation replaces payloads while keeping player settings;\n"
            "4. uninstalling with Keep removes payloads while preserving settings for reinstall, whereas uninstalling with Delete removes settings as well;\n"
            "5. sibling variant INIs, save files (`LastStand.sav`), and borrowed Final Stand stock patches remain unharmed.\n\n"
            "**Technical terms:**\n\n"
            "1. `lss_package_install::Open` / `Install` / `Inspect` / `Uninstall` — transactional installer API bound to canonical game-root handles.\n"
            "2. `kInstallNormally` / `kRepairCurrent` — installation intent modes controlling payload replacement.\n"
            "3. `kKeepSettings` / `kDeleteSettings` — uninstall retention choices governing `LSS.ini` / `LSSFS.ini`.\n"
            "4. `kBorrowedPatchIndex` — Final Stand stock `LastStandPatch.dll` snapshot verified without modification.")
        .epic("Storage, Launcher & Localization")
        .feature(kFeatureName)
        .story("Full install, repair, update, uninstall, and reinstall lifecycle")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("blocker")
        .tag("cpp");

    CheckFalse("Fixture game root directory created", root_.empty());
    ASSERT_FALSE(root_.empty());

    const fs::path ini = root_ / install::InstallPath(install::kConfigIndex);
#ifdef LSS_LAUNCHER_FINAL_STAND
    const fs::path sibling = root_ / L"LSS/LSS.ini";
    const std::string playerIni =
        "[lssfs]\r\nversion=5\r\n[lobby]\r\nmode=AI\r\n[companion.1]\r\nkind=RANDOM\r\nlevel=7\r\n";
#else
    const fs::path sibling = root_ / L"LSSFS/LSSFS.ini";
    const std::string playerIni =
        "[lss]\r\nversion=1\r\n[lobby]\r\nglobal_mode=AI\r\n[ai]\r\nai1.kind=AI_RANDOM\r\nai1.random.level=7\r\n";
#endif

    FixturePackage firstRelease;
    FixturePackage updateRelease;

    allure::step("Prepare synthetic game root and two release generations", [&]() {
#ifdef LSS_LAUNCHER_FINAL_STAND
        ASSERT_TRUE(WriteBytes(root_ / L"DOW2.exe", "fixture game identity\n"));
        ASSERT_TRUE(WriteBytes(root_ / L"finalstand.module", "[global]\nModVersion=0.8\n"));
        ASSERT_TRUE(WriteBytes(root_ / L"finalstand.config", "fixture stock configuration"));
        ASSERT_TRUE(WriteBytes(root_ / L"Profiler.dll", FixtureDll('p')));
        ASSERT_TRUE(WriteBytes(root_ / L"fsmods/LastStandPatch.dll", FixtureDll('s')));
#endif
        ASSERT_TRUE(WriteBytes(sibling, "other variant player settings"));
        ASSERT_TRUE(WriteBytes(root_ / L"LastStand.sav", "unrelated save"));
        ASSERT_TRUE(BuildFixturePackage(root_, 1u, &firstRelease));
        ASSERT_TRUE(BuildFixturePackage(root_, 2u, &updateRelease));

        install::Inspection initialInspection{};
        ASSERT_TRUE(RunInspect(root_, firstRelease, &initialInspection));

        std::ostringstream oss;
        oss << "{\n"
            << "  \"variant\": \"" << kVariantLabel << "\",\n"
            << "  \"payload_count\": " << install::kPayloadCount << ",\n"
            << "  \"initial_present\": " << initialInspection.package_files_present << ",\n"
            << "  \"initial_settings\": " << static_cast<int>(initialInspection.settings) << "\n"
            << "}";
        AttachJson("Initial fixture inspection", oss.str());

        allure::step("Verify fresh game root has zero installed package files", [&]() {
            CheckEq("Initial present package files equals 0", initialInspection.package_files_present, 0u);
            CheckEq("Initial settings state is kSettingsAbsent",
                    static_cast<int>(initialInspection.settings), static_cast<int>(install::kSettingsAbsent));
        });
    });

#ifndef LSS_LAUNCHER_FINAL_STAND
    std::string standaloneDefaults;
#endif

    allure::step("Install initial release and verify clean installation state", [&]() {
        install::Result res{};
        ASSERT_TRUE(ApplyOperation(root_, firstRelease, Operation::Install, &res));
        VerifyPayloadsState(root_, firstRelease, true);

        install::Inspection postInstall{};
        ASSERT_TRUE(RunInspect(root_, firstRelease, &postInstall));

        allure::step("Verify initial configuration and inspection counts", [&]() {
            CheckEq("All payload files match compiled release",
                    postInstall.package_files_matching, static_cast<unsigned>(install::kPayloadCount));
            CheckEq("Zero mismatched package files after install", postInstall.package_files_mismatched, 0u);
#ifdef LSS_LAUNCHER_FINAL_STAND
            CheckFalse("LSSFS installer leaves INI absent until first runtime launch", fs::exists(ini));
#else
            ASSERT_TRUE(ReadBytes(ini, &standaloneDefaults));
            CheckNe("Fresh standalone INI defaults global_mode to VANILLA",
                    standaloneDefaults.find("global_mode=VANILLA"), std::string::npos);
#endif
        });
    });

    allure::step("Simulate localization drift and repair package while keeping player settings", [&]() {
        ASSERT_TRUE(WriteBytes(ini, playerIni));
        std::error_code ec;
        ASSERT_TRUE(fs::remove(root_ / firstRelease.paths[0], ec) && !ec);
        ASSERT_TRUE(WriteBytes(root_ / firstRelease.paths[1], "locally replaced translation"));

        install::Inspection drifted{};
        ASSERT_TRUE(RunInspect(root_, firstRelease, &drifted));
        std::ostringstream oss;
        oss << "{\n"
            << "  \"drifted_mismatched\": " << drifted.package_files_mismatched << ",\n"
            << "  \"first_drift_index\": " << drifted.first_drift_index << "\n"
            << "}";
        AttachJson("Pre-repair drift inspection", oss.str());

        allure::step("Verify inspection detects simulated drift before repair", [&]() {
            CheckEq("Inspection reports 2 drifted payload files", drifted.package_files_mismatched, 2u);
            CheckEq("First drift index is 0", drifted.first_drift_index, 0u);
        });

        install::Result repairRes{};
        ASSERT_TRUE(ApplyOperation(root_, firstRelease, Operation::Repair, &repairRes));
        VerifyPayloadsState(root_, firstRelease, true);

        std::string currentIni;
        ASSERT_TRUE(ReadBytes(ini, &currentIni));
        allure::step("Verify repair preserves customized player settings", [&]() {
            CheckEq("Player INI remains unchanged after repair", currentIni, playerIni);
        });
    });

    allure::step("Update installed package to generation 2 release", [&]() {
        install::Result updateRes{};
        ASSERT_TRUE(ApplyOperation(root_, updateRelease, Operation::Install, &updateRes));
        VerifyPayloadsState(root_, updateRelease, true);

        std::string currentIni;
        ASSERT_TRUE(ReadBytes(ini, &currentIni));
        allure::step("Verify update preserves player settings", [&]() {
            CheckEq("Player INI remains unchanged after update", currentIni, playerIni);
        });
    });

    allure::step("Uninstall with Keep Settings and reinstall generation 2", [&]() {
#ifdef LSS_LAUNCHER_FINAL_STAND
        const fs::path stagedDataDir = root_ / L"LSSFS/Data";
        ASSERT_TRUE(WriteBytes(stagedDataDir / L"maps/laststand/survive02.scenario", "staged scenario"));
        ASSERT_TRUE(WriteBytes(stagedDataDir / L"maps/atmospheres/survive_01b_blood_rain.atmospherepreset", "staged atmo"));
        ASSERT_TRUE(WriteBytes(stagedDataDir / L"ui/textures/generic/fe/loading/survive02.dds", "staged loading"));
#endif
        install::Result keepRes{};
        ASSERT_TRUE(ApplyOperation(root_, updateRelease, Operation::Keep, &keepRes));
        VerifyPayloadsState(root_, updateRelease, false);
#ifdef LSS_LAUNCHER_FINAL_STAND
        allure::step("Verify Keep uninstall removes staged LSSFS\\Data tree cleanly", [&]() {
            CheckFalse("Staged LSSFS\\Data directory removed after Uninstall(kKeepSettings)", fs::exists(stagedDataDir));
        });
#endif

        std::string keptIni;
        ASSERT_TRUE(ReadBytes(ini, &keptIni));
        allure::step("Verify Keep uninstall preserves player INI", [&]() {
            CheckEq("Player INI preserved after Uninstall(kKeepSettings)", keptIni, playerIni);
        });

        install::Result reinstallRes{};
        ASSERT_TRUE(ApplyOperation(root_, updateRelease, Operation::Install, &reinstallRes));
        VerifyPayloadsState(root_, updateRelease, true);

        std::string retainedIni;
        ASSERT_TRUE(ReadBytes(ini, &retainedIni));
        allure::step("Verify reinstall preserves retained player INI", [&]() {
            CheckEq("Retained player INI preserved after reinstall", retainedIni, playerIni);
        });
    });

    allure::step("Uninstall with Delete Settings and reinstall generation 2", [&]() {
#ifdef LSS_LAUNCHER_FINAL_STAND
        const fs::path stagedDataDir = root_ / L"LSSFS/Data";
        ASSERT_TRUE(WriteBytes(stagedDataDir / L"maps/laststand/survive02.scenario", "staged scenario 2"));
        ASSERT_TRUE(WriteBytes(stagedDataDir / L"maps/laststand/nis/final_wave_intro.nis", "staged nis"));
#endif
        install::Result deleteRes{};
        ASSERT_TRUE(ApplyOperation(root_, updateRelease, Operation::Delete, &deleteRes));
        VerifyPayloadsState(root_, updateRelease, false);

        allure::step("Verify Delete uninstall removes player INI", [&]() {
            CheckFalse("Player INI removed after Uninstall(kDeleteSettings)", fs::exists(ini));
#ifdef LSS_LAUNCHER_FINAL_STAND
            CheckFalse("Staged LSSFS\\Data directory removed after Uninstall(kDeleteSettings)", fs::exists(stagedDataDir));
#endif
        });

        install::Result reinstallRes{};
        ASSERT_TRUE(ApplyOperation(root_, updateRelease, Operation::Install, &reinstallRes));
        VerifyPayloadsState(root_, updateRelease, true);

        allure::step("Verify post-Delete reinstall settings and stock patch state", [&]() {
#ifdef LSS_LAUNCHER_FINAL_STAND
            CheckFalse("LSSFS reinstall after Delete leaves INI absent", fs::exists(ini));
            std::string stockPatch;
            ASSERT_TRUE(ReadBytes(root_ / L"fsmods/LastStandPatch.dll", &stockPatch));
            CheckEq("Borrowed LastStandPatch.dll remains identical to stock", stockPatch, FixtureDll('s'));
#else
            std::string restoredIni;
            ASSERT_TRUE(ReadBytes(ini, &restoredIni));
            CheckEq("Standalone reinstall after Delete restores default INI", restoredIni, standaloneDefaults);
#endif
        });
    });

    allure::step("Verify sibling variant settings and unrelated save files remain untouched", [&]() {
        std::string siblingBytes;
        std::string saveBytes;
        ASSERT_TRUE(ReadBytes(sibling, &siblingBytes));
        ASSERT_TRUE(ReadBytes(root_ / L"LastStand.sav", &saveBytes));

        CheckEq("Sibling variant INI remains untouched", siblingBytes, std::string("other variant player settings"));
        CheckEq("Unrelated LastStand.sav remains untouched", saveBytes, std::string("unrelated save"));
    });
}

void PackageLifecycleFixtureBase::RunRefusesInvalidSessionArgumentsAndNonCanonicalRoots() {
    allure::test()
        .name(std::string(kVariantLabel) + " installer refuses invalid session handles, non-canonical paths, and malformed requests")
        .description(
            "Before mutating any files on disk, the package installer validates session ownership, canonical drive paths, "
            "release policies, and retention choices.\n\n"
            "This test verifies that:\n\n"
            "1. null session or root pointers and double-opening an active session fail with `kInvalidArgument`;\n"
            "2. relative or non-canonical game-root paths fail with `kUnsafePathOrIdentity`;\n"
            "3. missing release policies or invalid uninstall retention choices are rejected cleanly without disk mutation.\n\n"
            "**Technical terms:**\n\n"
            "1. `kInvalidArgument` — refusal returned for null pointers, unopened/double-opened sessions, or invalid enum values.\n"
            "2. `kUnsafePathOrIdentity` — refusal returned when the game-root path is non-canonical or unsafe.\n"
            "3. `kUnsupportedManifestOrRelease` — refusal returned when `InspectionPolicy::release` is null.")
        .epic("Storage, Launcher & Localization")
        .feature(kFeatureName)
        .story("Installer boundary and argument validation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    CheckFalse("Fixture game root directory created", root_.empty());
    ASSERT_FALSE(root_.empty());

    allure::step("Verify invalid Open arguments and non-canonical roots are refused", [&]() {
        install::Result res{};
        CheckFalse("Open with null session returns false", install::Open(nullptr, root_.c_str(), &res));
        CheckEq("Open with null session yields kInvalidArgument",
                static_cast<int>(res.refusal), static_cast<int>(install::kInvalidArgument));

        install::Session session;
        CheckFalse("Open with null game_root returns false", install::Open(&session, nullptr, &res));
        CheckEq("Open with null game_root yields kInvalidArgument",
                static_cast<int>(res.refusal), static_cast<int>(install::kInvalidArgument));

        CheckFalse("Open with relative path returns false", install::Open(&session, L"relative\\game_root", &res));
        CheckEq("Open with relative path yields kUnsafePathOrIdentity",
                static_cast<int>(res.refusal), static_cast<int>(install::kUnsafePathOrIdentity));

        ASSERT_TRUE(install::Open(&session, root_.c_str(), &res));
        CheckFalse("Double-opening an already-open session returns false",
                   install::Open(&session, root_.c_str(), &res));
        CheckEq("Double-open yields kInvalidArgument",
                static_cast<int>(res.refusal), static_cast<int>(install::kInvalidArgument));
    });

    allure::step("Verify Inspect, Install, and Uninstall reject invalid policies and arguments", [&]() {
        install::Session session;
        install::Result res{};
        ASSERT_TRUE(install::Open(&session, root_.c_str(), &res));

        install::Inspection inspection{};
        CheckFalse("Inspect with null release policy returns false",
                   install::Inspect(&session, install::InspectionPolicy{}, &inspection, &res));
        CheckEq("Inspect with null release policy yields kUnsupportedManifestOrRelease",
                static_cast<int>(res.refusal), static_cast<int>(install::kUnsupportedManifestOrRelease));

        const install::StageIdentity badStage{};
        CheckFalse("Install with null release returns false",
                   install::Install(&session, badStage, &res));
        CheckEq("Install with null release yields kInvalidArgument",
                static_cast<int>(res.refusal), static_cast<int>(install::kInvalidArgument));

        CheckFalse("Uninstall with invalid RetentionChoice returns false",
                   install::Uninstall(&session, static_cast<install::RetentionChoice>(99), &res));
        CheckEq("Uninstall with invalid RetentionChoice yields kInvalidArgument",
                static_cast<int>(res.refusal), static_cast<int>(install::kInvalidArgument));
    });
}

#ifdef LSS_LAUNCHER_FINAL_STAND
class LssFsPackageLifecycleTest : public PackageLifecycleFixtureBase {};

TEST_F(LssFsPackageLifecycleTest, InstallRepairUpdateUninstallAndReinstallLifecycle) {
    RunInstallRepairUpdateUninstallAndReinstallLifecycle();
}

TEST_F(LssFsPackageLifecycleTest, RefusesInvalidSessionArgumentsAndNonCanonicalRoots) {
    RunRefusesInvalidSessionArgumentsAndNonCanonicalRoots();
}
#else
class LssPackageLifecycleTest : public PackageLifecycleFixtureBase {};

TEST_F(LssPackageLifecycleTest, InstallRepairUpdateUninstallAndReinstallLifecycle) {
    RunInstallRepairUpdateUninstallAndReinstallLifecycle();
}

TEST_F(LssPackageLifecycleTest, RefusesInvalidSessionArgumentsAndNonCanonicalRoots) {
    RunRefusesInvalidSessionArgumentsAndNonCanonicalRoots();
}
#endif

} // namespace
