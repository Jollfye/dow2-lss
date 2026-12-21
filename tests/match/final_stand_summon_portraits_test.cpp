#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/runtime/game_image/verified_game_image.h"
#include "../../src/bootstrap/verification/supported_game.h"
#include "../../src/variants/lssfs/match/mission/final_stand_summon_portraits.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace lss::runtime {

bool GetVerifiedGameImage(VerifiedGameImage* out) {
    if (!out) return false;
    *out = {};
    return false;
}

} // namespace lss::runtime

namespace {

using lss::final_stand::ApplyFinalStandSummonPortraitsInMemory;
using lss::final_stand::AuthoredSummonPortraitOverrides;
using lss::final_stand::RestoreFinalStandSummonPortraitsInMemory;
using lss::final_stand::SummonPortraitLayout;
using lss::final_stand::SummonPortraitOverride;
using lss::final_stand::SummonPortraitStatus;
using lss::final_stand::SummonPortraitSummary;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

constexpr unsigned kSyntheticSquadUiExtKey = 0x01301AA4u;
constexpr unsigned kSyntheticSquadUiExtVtable = 0x010D34F8u;
constexpr unsigned kSyntheticOtherBagKey = 0x01301BB0u;
constexpr unsigned kSyntheticSquadUiExtSize = 0x5B0u;
constexpr unsigned kSyntheticIconNameOffset = 0x278u;
constexpr unsigned kSyntheticIconNameCapacity = 0x100u;
constexpr unsigned kSyntheticTextureRootOffset = 0x47Cu;
constexpr unsigned kSyntheticChapterOverridesBeginOffset = 0x5A4u;
constexpr unsigned kSyntheticChapterOverridesEndOffset = 0x5A8u;

struct FakePropertyEntry {
    unsigned key;
    unsigned value;
};

struct alignas(4) FakeSquadUiExt {
    unsigned char bytes[kSyntheticSquadUiExtSize];

    FakeSquadUiExt() { std::memset(bytes, 0, sizeof(bytes)); }

    void WriteU32(unsigned offset, unsigned value) {
        std::memcpy(bytes + offset, &value, sizeof(value));
    }

    void SetIcon(const char* icon) {
        std::memset(bytes + kSyntheticIconNameOffset, 0, kSyntheticIconNameCapacity);
        if (icon) std::memcpy(bytes + kSyntheticIconNameOffset, icon, std::strlen(icon));
    }

    void SetTextureRoot(const char* root) {
        std::memset(bytes + kSyntheticTextureRootOffset, 0, 0x100u);
        if (root) std::memcpy(bytes + kSyntheticTextureRootOffset, root, std::strlen(root));
    }

    const char* Icon() const {
        return reinterpret_cast<const char*>(bytes + kSyntheticIconNameOffset);
    }
};

struct alignas(4) FakePropertyBagGroup {
    unsigned char bytes[0x58u];
    std::string filename;
    std::vector<FakePropertyEntry> properties;
    FakeSquadUiExt uiExt;
    unsigned dummyOtherBag = 0x12345678u;

    FakePropertyBagGroup() { std::memset(bytes, 0, sizeof(bytes)); }

    void Init(const char* blueprintPath,
              const char* stockIcon,
              const char* textureRoot,
              unsigned groupType = 1u,
              unsigned char loaded = 1u) {
        std::memset(bytes, 0, sizeof(bytes));
        filename = blueprintPath ? blueprintPath : "";
        uiExt = FakeSquadUiExt();
        uiExt.WriteU32(0u, kSyntheticSquadUiExtVtable);
        uiExt.SetIcon(stockIcon);
        uiExt.SetTextureRoot(textureRoot);
        uiExt.WriteU32(kSyntheticChapterOverridesBeginOffset, 0u);
        uiExt.WriteU32(kSyntheticChapterOverridesEndOffset, 0u);

        properties.clear();
        properties.push_back({kSyntheticOtherBagKey, reinterpret_cast<unsigned>(&dummyOtherBag)});
        properties.push_back({kSyntheticSquadUiExtKey, reinterpret_cast<unsigned>(&uiExt)});
        SyncHeaders(groupType, loaded);
    }

    void SyncHeaders(unsigned groupType = 1u, unsigned char loaded = 1u) {
        const unsigned namePtr = reinterpret_cast<unsigned>(filename.c_str());
        const unsigned propsPtr = properties.empty() ? 0u : reinterpret_cast<unsigned>(properties.data());
        const unsigned propsCount = static_cast<unsigned>(properties.size());
        std::memcpy(bytes + 0x00u, &namePtr, sizeof(namePtr));
        std::memcpy(bytes + 0x0Cu, &propsPtr, sizeof(propsPtr));
        std::memcpy(bytes + 0x10u, &propsCount, sizeof(propsCount));
        std::memcpy(bytes + 0x4Cu, &groupType, sizeof(groupType));
        bytes[0x55u] = loaded;
    }
};

struct FakeVectorHeader {
    unsigned begin;
    unsigned end;
    unsigned capacity;
};

struct SyntheticPbgmFixture {
    unsigned char impl[0x40u];
    FakeVectorHeader typeRows[4];
    std::vector<unsigned> sbpsPtrs;
    std::array<FakePropertyBagGroup, 6> groups;

    SyntheticPbgmFixture() {
        std::memset(impl, 0, sizeof(impl));
        std::memset(typeRows, 0, sizeof(typeRows));
        ResetValid();
    }

    void ResetValid() {
        std::memset(impl, 0, sizeof(impl));
        std::memset(typeRows, 0, sizeof(typeRows));
        // Include 4 target summons (with mixed case/slashes on one entry) + 2 non-target squads.
        groups[0].Init("sbps\\core\\race_necron\\survive\\necron_overlord",
                       "necron_overlord", "DATA:UI/textures/necron/");
        groups[1].Init("SBPs/Core/Race_Necron/Survive/Necron_Nightbringer",
                       "necron_overlord", "DATA:UI/textures/necron/");
        groups[2].Init("sbps\\core\\race_tau\\kroot_protector",
                       "eld_banshee", "DATA:UI/textures/tau/");
        groups[3].Init("sbps\\core\\race_necron\\survive\\immortals",
                       "necron_flayedone", "DATA:UI/textures/necron/");
        groups[4].Init("sbps\\core\\race_necron\\survive\\warriors",
                       "necron_flayedone", "DATA:UI/textures/necron/");
        groups[5].Init("sbps\\core\\race_necron\\survive\\flayed_ones",
                       "necron_flayedone", "DATA:UI/textures/necron/");
        BindSbps(6u);
    }

    void BindSbps(unsigned count) {
        sbpsPtrs.clear();
        for (unsigned i = 0u; i < count; ++i) {
            groups[i].SyncHeaders(1u, groups[i].bytes[0x55u]);
            sbpsPtrs.push_back(reinterpret_cast<unsigned>(&groups[i]));
        }
        const unsigned rowsPtr = reinterpret_cast<unsigned>(typeRows);
        std::memcpy(impl + 0x30u, &rowsPtr, sizeof(rowsPtr));
        if (sbpsPtrs.empty()) {
            typeRows[1] = {0u, 0u, 0u};
        } else {
            const unsigned begin = reinterpret_cast<unsigned>(sbpsPtrs.data());
            const unsigned end = begin + static_cast<unsigned>(sbpsPtrs.size() * sizeof(unsigned));
            typeRows[1] = {begin, end, end};
        }
    }

    void SetLoading(unsigned char loading) { impl[0x28u] = loading; }

    SummonPortraitLayout Layout() {
        return {
            reinterpret_cast<unsigned>(impl),
            kSyntheticSquadUiExtKey,
            kSyntheticSquadUiExtVtable,
            kSyntheticSquadUiExtSize,
            kSyntheticIconNameOffset,
            kSyntheticIconNameCapacity,
            kSyntheticTextureRootOffset,
            kSyntheticChapterOverridesBeginOffset,
            kSyntheticChapterOverridesEndOffset,
        };
    }
};

std::string FormatSummaryJson(const char* scenario, const SummonPortraitSummary& s, const SyntheticPbgmFixture& fx) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"scenario\": \"" << JsonEscape(scenario) << "\",\n"
        << "  \"status\": " << static_cast<unsigned>(s.status) << ",\n"
        << "  \"matched_count\": " << s.matchedCount << ",\n"
        << "  \"patched_count\": " << s.patchedCount << ",\n"
        << "  \"already_desired_count\": " << s.alreadyDesiredCount << ",\n"
        << "  \"icons\": {\n"
        << "    \"overlord_control\": \"" << JsonEscape(fx.groups[0].uiExt.Icon()) << "\",\n"
        << "    \"nightbringer\": \"" << JsonEscape(fx.groups[1].uiExt.Icon()) << "\",\n"
        << "    \"kroot_protector\": \"" << JsonEscape(fx.groups[2].uiExt.Icon()) << "\",\n"
        << "    \"immortals\": \"" << JsonEscape(fx.groups[3].uiExt.Icon()) << "\",\n"
        << "    \"warriors\": \"" << JsonEscape(fx.groups[4].uiExt.Icon()) << "\",\n"
        << "    \"flayed_ones_control\": \"" << JsonEscape(fx.groups[5].uiExt.Icon()) << "\"\n"
        << "  }\n"
        << "}";
    return oss.str();
}

TEST(FinalStandSummonPortraitsSuite, AppliesAllFourOverridesIdempotentlyAndRestoresCleanly) {
    allure::test()
        .name("Applies all four summon SquadUIExt icon overrides atomically, stays idempotent, and restores cleanly")
        .description(
            "After PropertyBagGroupManager::LoadAll() finalizes the stock Final Stand 0.81 attribute CRC, "
            "LSSFS updates only SquadUIExt::icon_name (+0x278) in memory for Nightbringer, Kroot Protector, "
            "Immortals, and Warriors without altering control squads sharing the same stock icons.\n\n"
            "This test verifies:\n\n"
            "1. All four target summon blueprints switch to their dedicated HUD icons while Necron Overlord "
            "and Flayed Ones keep their stock icons;\n"
            "2. Repeating apply is idempotent (`patchedCount == 0`, `alreadyDesiredCount == 4`);\n"
            "3. Restore reverts all four summon blueprints to their exact stock icons.")
        .epic("AI Companion & Clone Tactics")
        .feature("Runtime Summon Portrait Overrides")
        .story("Apply, idempotency, and restore lifecycle")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    unsigned authoredCount = 0u;
    const SummonPortraitOverride* authored = AuthoredSummonPortraitOverrides(&authoredCount);
    CheckEq("Authored summon portrait override count equals 4", authoredCount, 4u);
    CheckTrue("Authored summon portrait table is non-null", authored != nullptr);

    SyntheticPbgmFixture fx;
    SummonPortraitSummary first = {};
    SummonPortraitSummary second = {};
    SummonPortraitSummary restored = {};
    SummonPortraitSummary restoredAgain = {};

    allure::step("Apply summon portrait overrides to loaded synthetic PBGM", [&]() {
        first = ApplyFinalStandSummonPortraitsInMemory(fx.Layout());
        AttachJson("First apply result", FormatSummaryJson("first_apply", first, fx));
        CheckEq("First apply status is kApplied", static_cast<unsigned>(first.status),
                static_cast<unsigned>(SummonPortraitStatus::kApplied));
        CheckEq("First apply matchedCount == 4", first.matchedCount, 4u);
        CheckEq("First apply patchedCount == 4", first.patchedCount, 4u);
        CheckEq("First apply alreadyDesiredCount == 0", first.alreadyDesiredCount, 0u);
        CheckEq("Nightbringer icon updated", std::string(fx.groups[1].uiExt.Icon()), std::string("fs_nightbringer"));
        CheckEq("Kroot Protector icon updated", std::string(fx.groups[2].uiExt.Icon()), std::string("tau_kroot"));
        CheckEq("Immortals icon updated", std::string(fx.groups[3].uiExt.Icon()), std::string("necron_immortal"));
        CheckEq("Warriors icon updated", std::string(fx.groups[4].uiExt.Icon()), std::string("necron_warrior"));
        CheckEq("Necron Overlord control unchanged", std::string(fx.groups[0].uiExt.Icon()),
                std::string("necron_overlord"));
        CheckEq("Flayed Ones control unchanged", std::string(fx.groups[5].uiExt.Icon()),
                std::string("necron_flayedone"));
    });

    allure::step("Verify repeat apply is idempotent", [&]() {
        second = ApplyFinalStandSummonPortraitsInMemory(fx.Layout());
        AttachJson("Second apply result", FormatSummaryJson("second_apply_idempotent", second, fx));
        CheckEq("Second apply status is kApplied", static_cast<unsigned>(second.status),
                static_cast<unsigned>(SummonPortraitStatus::kApplied));
        CheckEq("Second apply patchedCount == 0", second.patchedCount, 0u);
        CheckEq("Second apply alreadyDesiredCount == 4", second.alreadyDesiredCount, 4u);
    });

    allure::step("Verify restore reverts all four summon icons and is idempotent", [&]() {
        restored = RestoreFinalStandSummonPortraitsInMemory(fx.Layout());
        AttachJson("Restore result", FormatSummaryJson("restore", restored, fx));
        CheckEq("Restore status is kApplied", static_cast<unsigned>(restored.status),
                static_cast<unsigned>(SummonPortraitStatus::kApplied));
        CheckEq("Restore patchedCount == 4", restored.patchedCount, 4u);
        CheckEq("Nightbringer restored", std::string(fx.groups[1].uiExt.Icon()), std::string("necron_overlord"));
        CheckEq("Kroot Protector restored", std::string(fx.groups[2].uiExt.Icon()), std::string("eld_banshee"));
        CheckEq("Immortals restored", std::string(fx.groups[3].uiExt.Icon()), std::string("necron_flayedone"));
        CheckEq("Warriors restored", std::string(fx.groups[4].uiExt.Icon()), std::string("necron_flayedone"));

        restoredAgain = RestoreFinalStandSummonPortraitsInMemory(fx.Layout());
        CheckEq("Second restore patchedCount == 0", restoredAgain.patchedCount, 0u);
        CheckEq("Second restore alreadyDesiredCount == 4", restoredAgain.alreadyDesiredCount, 4u);
    });
}

TEST(FinalStandSummonPortraitsSuite, DefersWhilePropertyBagGroupManagerIsLoadingOrEmpty) {
    allure::test()
        .name("Defers without mutating memory while PBGM m_isLoading is set or SBPs vector is empty")
        .description(
            "Portrait overrides must wait until PropertyBagGroupManager::LoadAll() has finished "
            "LoadAllRBF() and PostLoadValidate() and cleared [impl+0x28].")
        .epic("AI Companion & Clone Tactics")
        .feature("Runtime Summon Portrait Overrides")
        .story("Startup load deferral")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    SyntheticPbgmFixture fx;
    allure::step("Defer when m_isLoading == 1", [&]() {
        fx.SetLoading(1u);
        const SummonPortraitSummary s = ApplyFinalStandSummonPortraitsInMemory(fx.Layout());
        AttachJson("Loading deferral", FormatSummaryJson("m_is_loading_1", s, fx));
        CheckEq("Status is kDeferredLoading", static_cast<unsigned>(s.status),
                static_cast<unsigned>(SummonPortraitStatus::kDeferredLoading));
        CheckEq("Nightbringer remains stock while loading", std::string(fx.groups[1].uiExt.Icon()),
                std::string("necron_overlord"));
    });

    allure::step("Defer when SBPs vector is empty", [&]() {
        fx.SetLoading(0u);
        fx.BindSbps(0u);
        const SummonPortraitSummary s = ApplyFinalStandSummonPortraitsInMemory(fx.Layout());
        CheckEq("Empty SBPs status is kDeferredLoading", static_cast<unsigned>(s.status),
                static_cast<unsigned>(SummonPortraitStatus::kDeferredLoading));
    });

    allure::step("Defer when pbgmImpl pointer is null", [&]() {
        SummonPortraitLayout nullLayout = fx.Layout();
        nullLayout.pbgmImpl = 0u;
        const SummonPortraitSummary s = ApplyFinalStandSummonPortraitsInMemory(nullLayout);
        CheckEq("Null pbgmImpl status is kDeferredLoading", static_cast<unsigned>(s.status),
                static_cast<unsigned>(SummonPortraitStatus::kDeferredLoading));
    });
}

enum class FaultKind : unsigned {
    kChapterOverridesNonEmpty = 0u,
    kBadVtable = 1u,
    kUnexpectedStockIcon = 2u,
    kMissingBlueprint = 3u,
    kDuplicateBlueprint = 4u,
    kInvalidTextureRoot = 5u,
};

struct FailClosedCase {
    const char* name;
    FaultKind fault;
};

inline void PrintTo(const FailClosedCase& tc, std::ostream* os) { *os << tc.name; }

struct FailClosedParamName {
    std::string operator()(const ::testing::TestParamInfo<FailClosedCase>& info) const {
        return info.param.name;
    }
};

class FinalStandSummonPortraitFailClosedSuite : public ::testing::TestWithParam<FailClosedCase> {};

TEST_P(FinalStandSummonPortraitFailClosedSuite, RefusesAtomicallyWithoutPartialWrites) {
    const FailClosedCase tc = GetParam();
    allure::test()
        .name(std::string("Fail-closed guard refuses atomically on ") + tc.name)
        .description(
            "When any of the four summon blueprints fails structural validation (non-empty chapter overrides, "
            "unexpected vtable, unexpected stock icon, missing/duplicate blueprint, or unvalidated texture_root), "
            "ApplyFinalStandSummonPortraitsInMemory must return kRefusedLayout with ZERO partial mutations.")
        .epic("AI Companion & Clone Tactics")
        .feature("Runtime Summon Portrait Overrides")
        .story("Atomic fail-closed guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    SyntheticPbgmFixture fx;
    switch (tc.fault) {
    case FaultKind::kChapterOverridesNonEmpty:
        fx.groups[3].uiExt.WriteU32(kSyntheticChapterOverridesBeginOffset, 0x1000u);
        fx.groups[3].uiExt.WriteU32(kSyntheticChapterOverridesEndOffset, 0x110Cu);
        break;
    case FaultKind::kBadVtable:
        fx.groups[2].uiExt.WriteU32(0u, 0x0BADF00Du);
        break;
    case FaultKind::kUnexpectedStockIcon:
        fx.groups[4].uiExt.SetIcon("unexpected_upstream_icon");
        break;
    case FaultKind::kMissingBlueprint:
        fx.groups[4].Init("sbps\\core\\race_necron\\survive\\other_unit",
                          "necron_flayedone", "DATA:UI/textures/necron/");
        fx.BindSbps(6u);
        break;
    case FaultKind::kDuplicateBlueprint:
        fx.groups[5].Init("sbps\\core\\race_necron\\survive\\immortals",
                          "necron_flayedone", "DATA:UI/textures/necron/");
        fx.BindSbps(6u);
        break;
    case FaultKind::kInvalidTextureRoot:
        fx.groups[1].uiExt.SetTextureRoot("uninitialized");
        break;
    }

    SummonPortraitSummary s = {};
    allure::step("Run apply against faulted synthetic PBGM", [&]() {
        s = ApplyFinalStandSummonPortraitsInMemory(fx.Layout());
        AttachJson("Fail-closed result", FormatSummaryJson(tc.name, s, fx));
    });

    allure::step("Verify kRefusedLayout and zero partial mutations", [&]() {
        CheckEq("Status is kRefusedLayout", static_cast<unsigned>(s.status),
                static_cast<unsigned>(SummonPortraitStatus::kRefusedLayout));
        CheckEq("patchedCount == 0", s.patchedCount, 0u);
        CheckEq("Nightbringer remained stock (no partial write)", std::string(fx.groups[1].uiExt.Icon()),
                std::string("necron_overlord"));
        CheckEq("Kroot Protector remained stock (no partial write)", std::string(fx.groups[2].uiExt.Icon()),
                std::string("eld_banshee"));
        CheckEq("Immortals remained stock (no partial write)", std::string(fx.groups[3].uiExt.Icon()),
                std::string("necron_flayedone"));
    });
}

INSTANTIATE_TEST_SUITE_P(
    FaultMatrix,
    FinalStandSummonPortraitFailClosedSuite,
    ::testing::Values(
        FailClosedCase{"ChapterOverridesNonEmpty", FaultKind::kChapterOverridesNonEmpty},
        FailClosedCase{"BadSquadUiExtVtable", FaultKind::kBadVtable},
        FailClosedCase{"UnexpectedStockIcon", FaultKind::kUnexpectedStockIcon},
        FailClosedCase{"MissingSummonBlueprint", FaultKind::kMissingBlueprint},
        FailClosedCase{"DuplicateSummonBlueprint", FaultKind::kDuplicateBlueprint},
        FailClosedCase{"UnvalidatedTextureRoot", FaultKind::kInvalidTextureRoot}),
    FailClosedParamName{});

} // namespace
