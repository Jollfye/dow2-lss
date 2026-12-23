#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/runtime/game_image/verified_game_image.h"
#include "../../src/bootstrap/verification/supported_game.h"
#include "../../src/variants/lssfs/wargear/final_stand_wargear_icons.h"

#include <array>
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

using lss::final_stand::ApplyFinalStandWargearIconsInMemory;
using lss::final_stand::AuthoredWargearIconOverrides;
using lss::final_stand::RestoreFinalStandWargearIconsInMemory;
using lss::final_stand::WargearIconLayout;
using lss::final_stand::WargearIconOverride;
using lss::final_stand::WargearIconStatus;
using lss::final_stand::WargearIconSummary;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

constexpr unsigned kSyntheticWargearKey = 0x01301A8Cu;
constexpr unsigned kSyntheticWargearVtable = 0x010D12C8u;
constexpr unsigned kSyntheticOtherBagKey = 0x01301BB0u;
constexpr unsigned kSyntheticWargearSize = 0x444u;
constexpr unsigned kSyntheticIconNameOffset = 0x25Cu;
constexpr unsigned kSyntheticIconNameCapacity = 0x100u;
constexpr unsigned kWargearGroupType = 0x15u;

constexpr char kBrokenNecronOldItem[] =
    "DATA:UI/textures/necron/icon_wargear/space_marines\\icon_wargear\\old_item";

struct FakePropertyEntry {
    unsigned key;
    unsigned value;
};

struct alignas(4) FakeWargear {
    unsigned char bytes[kSyntheticWargearSize];

    FakeWargear() { std::memset(bytes, 0, sizeof(bytes)); }

    void WriteU32(unsigned offset, unsigned value) {
        std::memcpy(bytes + offset, &value, sizeof(value));
    }

    void SetIcon(const char* icon) {
        std::memset(bytes + kSyntheticIconNameOffset, 0, kSyntheticIconNameCapacity);
        if (icon) std::memcpy(bytes + kSyntheticIconNameOffset, icon, std::strlen(icon));
    }

    const char* Icon() const {
        return reinterpret_cast<const char*>(bytes + kSyntheticIconNameOffset);
    }
};

struct alignas(4) FakePropertyBagGroup {
    unsigned char bytes[0x58u];
    std::string filename;
    std::vector<FakePropertyEntry> properties;
    FakeWargear wargear;
    unsigned dummyOtherBag = 0x12345678u;

    FakePropertyBagGroup() { std::memset(bytes, 0, sizeof(bytes)); }

    void Init(const char* blueprintPath,
              const char* stockIcon,
              unsigned groupType = kWargearGroupType,
              unsigned char loaded = 1u) {
        std::memset(bytes, 0, sizeof(bytes));
        filename = blueprintPath ? blueprintPath : "";
        wargear = FakeWargear();
        wargear.WriteU32(0u, kSyntheticWargearVtable);
        wargear.SetIcon(stockIcon);

        properties.clear();
        properties.push_back({kSyntheticOtherBagKey, reinterpret_cast<unsigned>(&dummyOtherBag)});
        properties.push_back({kSyntheticWargearKey, reinterpret_cast<unsigned>(&wargear)});
        SyncHeaders(groupType, loaded);
    }

    void SyncHeaders(unsigned groupType = kWargearGroupType, unsigned char loaded = 1u) {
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
    FakeVectorHeader typeRows[kWargearGroupType + 2u];
    std::vector<unsigned> wargearPtrs;
    std::array<FakePropertyBagGroup, 9> groups;

    SyntheticPbgmFixture() {
        std::memset(impl, 0, sizeof(impl));
        std::memset(typeRows, 0, sizeof(typeRows));
        ResetValid();
    }

    void ResetValid() {
        std::memset(impl, 0, sizeof(impl));
        std::memset(typeRows, 0, sizeof(typeRows));
        // Control item + 7 target Necron items (mixed case/slashes on nec_crown_2) + another control.
        groups[0].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_default",
                       "DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_Grey");
        groups[1].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_1",
                       kBrokenNecronOldItem);
        groups[2].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_fire",
                       kBrokenNecronOldItem);
        groups[3].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_tachyon",
                       kBrokenNecronOldItem);
        groups[4].Init("Wargear/Wargear/Core/Race_Necron/Armor/Survive/Nec_Crown_2",
                       kBrokenNecronOldItem);
        groups[5].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_reanimation",
                       kBrokenNecronOldItem);
        groups[6].Init("wargear\\wargear\\core\\race_necron\\accessories_cmd\\survive\\nec_cmd_default",
                       "DATA:UI/textures/necron/icon_wargear/nec_cmd_default");
        groups[7].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_flayed_mantle",
                       kBrokenNecronOldItem);
        groups[8].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\arm_balanced",
                       "DATA:UI/textures/necron/icon_wargear/Necron_Overlord_shoulder_01");
        BindWargear(9u);
    }

    void BindWargear(unsigned count) {
        wargearPtrs.clear();
        for (unsigned i = 0u; i < count; ++i) {
            unsigned groupType = kWargearGroupType;
            std::memcpy(&groupType, groups[i].bytes + 0x4Cu, sizeof(groupType));
            groups[i].SyncHeaders(groupType, groups[i].bytes[0x55u]);
            wargearPtrs.push_back(reinterpret_cast<unsigned>(&groups[i]));
        }
        const unsigned rowsPtr = reinterpret_cast<unsigned>(typeRows);
        std::memcpy(impl + 0x30u, &rowsPtr, sizeof(rowsPtr));
        if (wargearPtrs.empty()) {
            typeRows[kWargearGroupType] = {0u, 0u, 0u};
        } else {
            const unsigned begin = reinterpret_cast<unsigned>(wargearPtrs.data());
            const unsigned end = begin + static_cast<unsigned>(wargearPtrs.size() * sizeof(unsigned));
            typeRows[kWargearGroupType] = {begin, end, end};
        }
    }

    void SetLoading(unsigned char loading) { impl[0x28u] = loading; }

    WargearIconLayout Layout() {
        return {
            reinterpret_cast<unsigned>(impl),
            kSyntheticWargearKey,
            kSyntheticWargearVtable,
            kSyntheticWargearSize,
            kSyntheticIconNameOffset,
            kSyntheticIconNameCapacity,
        };
    }
};

std::string FormatSummaryJson(const char* scenario, const WargearIconSummary& s, const SyntheticPbgmFixture& fx) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"scenario\": \"" << JsonEscape(scenario) << "\",\n"
        << "  \"status\": " << static_cast<unsigned>(s.status) << ",\n"
        << "  \"matched_count\": " << s.matchedCount << ",\n"
        << "  \"patched_count\": " << s.patchedCount << ",\n"
        << "  \"already_desired_count\": " << s.alreadyDesiredCount << ",\n"
        << "  \"icons\": {\n"
        << "    \"nec_crown_default_control\": \"" << JsonEscape(fx.groups[0].wargear.Icon()) << "\",\n"
        << "    \"nec_crown_1\": \"" << JsonEscape(fx.groups[1].wargear.Icon()) << "\",\n"
        << "    \"nec_crown_fire\": \"" << JsonEscape(fx.groups[2].wargear.Icon()) << "\",\n"
        << "    \"nec_crown_tachyon\": \"" << JsonEscape(fx.groups[3].wargear.Icon()) << "\",\n"
        << "    \"nec_crown_2\": \"" << JsonEscape(fx.groups[4].wargear.Icon()) << "\",\n"
        << "    \"nec_crown_reanimation\": \"" << JsonEscape(fx.groups[5].wargear.Icon()) << "\",\n"
        << "    \"nec_cmd_default\": \"" << JsonEscape(fx.groups[6].wargear.Icon()) << "\",\n"
        << "    \"nec_flayed_mantle\": \"" << JsonEscape(fx.groups[7].wargear.Icon()) << "\",\n"
        << "    \"arm_balanced_control\": \"" << JsonEscape(fx.groups[8].wargear.Icon()) << "\"\n"
        << "  }\n"
        << "}";
    return oss.str();
}

TEST(FinalStandWargearIconsSuite, AppliesAllSevenOverridesIdempotentlyAndRestoresCleanly) {
    allure::test()
        .name("Applies all seven Necron Wargear icon overrides atomically, stays idempotent, and restores cleanly")
        .description(
            "After PropertyBagGroupManager::LoadAll() finalizes the stock Final Stand 0.81 attribute CRC, "
            "LSSFS updates only the inline Wargear resolved icon path buffer (+0x25C, char[0x100]) in memory "
            "for the 5 legacy Necron diadems (including Monolithic Diadem), Raiment of the Overlord, and "
            "nec_flayed_mantle without touching control armors or any .rbf archive data.\n\n"
            "This test verifies:\n\n"
            "1. All seven target blueprints switch to their valid stock 005_data.sga/content_data.sga icons "
            "while control items remain untouched;\n"
            "2. Repeating apply is idempotent (`patchedCount == 0`, `alreadyDesiredCount == 7`);\n"
            "3. Restore reverts all seven items to their exact stock paths and is idempotent.")
        .epic("Final Stand 0.81 Compatibility")
        .feature("Runtime Wargear Icon Overrides")
        .story("Apply, idempotency, and restore lifecycle")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    unsigned authoredCount = 0u;
    const WargearIconOverride* authored = AuthoredWargearIconOverrides(&authoredCount);
    CheckEq("Authored wargear icon override count equals 7", authoredCount, 7u);
    CheckTrue("Authored wargear icon table is non-null", authored != nullptr);

    SyntheticPbgmFixture fx;
    allure::step("Apply wargear icon overrides to loaded synthetic PBGM", [&]() {
        const WargearIconSummary first = ApplyFinalStandWargearIconsInMemory(fx.Layout());
        AttachJson("First apply result", FormatSummaryJson("first_apply", first, fx));
        CheckEq("First apply status is kApplied", static_cast<unsigned>(first.status),
                static_cast<unsigned>(WargearIconStatus::kApplied));
        CheckEq("First apply matchedCount == 7", first.matchedCount, 7u);
        CheckEq("First apply patchedCount == 7", first.patchedCount, 7u);
        CheckEq("First apply alreadyDesiredCount == 0", first.alreadyDesiredCount, 0u);
        CheckEq("nec_crown_1 restored", std::string(fx.groups[1].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_00"));
        CheckEq("nec_crown_fire restored", std::string(fx.groups[2].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_01"));
        CheckEq("nec_crown_tachyon restored", std::string(fx.groups[3].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_02"));
        CheckEq("nec_crown_2 (Monolithic Diadem) restored", std::string(fx.groups[4].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_03"));
        CheckEq("nec_crown_reanimation restored", std::string(fx.groups[5].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_04"));
        CheckEq("nec_cmd_default restored", std::string(fx.groups[6].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Raiment_of_the_Overlord_Default"));
        CheckEq("nec_flayed_mantle routed to valid old_item", std::string(fx.groups[7].wargear.Icon()),
                std::string("DATA:UI/textures/space_marines/icon_wargear/old_item"));
        CheckEq("nec_crown_default control unchanged", std::string(fx.groups[0].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_Grey"));
        CheckEq("arm_balanced control unchanged", std::string(fx.groups[8].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/Necron_Overlord_shoulder_01"));
    });

    allure::step("Verify repeat apply is idempotent", [&]() {
        const WargearIconSummary second = ApplyFinalStandWargearIconsInMemory(fx.Layout());
        AttachJson("Second apply result", FormatSummaryJson("second_apply_idempotent", second, fx));
        CheckEq("Second apply status is kApplied", static_cast<unsigned>(second.status),
                static_cast<unsigned>(WargearIconStatus::kApplied));
        CheckEq("Second apply patchedCount == 0", second.patchedCount, 0u);
        CheckEq("Second apply alreadyDesiredCount == 7", second.alreadyDesiredCount, 7u);
    });

    allure::step("Verify restore reverts all seven icons and is idempotent", [&]() {
        const WargearIconSummary restored = RestoreFinalStandWargearIconsInMemory(fx.Layout());
        AttachJson("Restore result", FormatSummaryJson("restore", restored, fx));
        CheckEq("Restore status is kApplied", static_cast<unsigned>(restored.status),
                static_cast<unsigned>(WargearIconStatus::kApplied));
        CheckEq("Restore patchedCount == 7", restored.patchedCount, 7u);
        CheckEq("nec_crown_2 reverted", std::string(fx.groups[4].wargear.Icon()),
                std::string(kBrokenNecronOldItem));
        CheckEq("nec_cmd_default reverted", std::string(fx.groups[6].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/nec_cmd_default"));
        CheckEq("nec_flayed_mantle reverted", std::string(fx.groups[7].wargear.Icon()),
                std::string(kBrokenNecronOldItem));

        const WargearIconSummary restoredAgain = RestoreFinalStandWargearIconsInMemory(fx.Layout());
        CheckEq("Second restore patchedCount == 0", restoredAgain.patchedCount, 0u);
        CheckEq("Second restore alreadyDesiredCount == 7", restoredAgain.alreadyDesiredCount, 7u);
    });
}

TEST(FinalStandWargearIconsSuite, DefersWhilePropertyBagGroupManagerIsLoadingOrEmpty) {
    allure::test()
        .name("Defers without mutating memory while PBGM m_isLoading is set or Wargear vector is empty")
        .description(
            "Wargear icon overrides must wait until PropertyBagGroupManager::LoadAll() completes and clears "
            "[impl+0x28].")
        .epic("Final Stand 0.81 Compatibility")
        .feature("Runtime Wargear Icon Overrides")
        .story("Startup load deferral")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    SyntheticPbgmFixture fx;
    allure::step("Defer when m_isLoading == 1", [&]() {
        fx.SetLoading(1u);
        const WargearIconSummary s = ApplyFinalStandWargearIconsInMemory(fx.Layout());
        AttachJson("Loading deferral", FormatSummaryJson("m_is_loading_1", s, fx));
        CheckEq("Status is kDeferredLoading", static_cast<unsigned>(s.status),
                static_cast<unsigned>(WargearIconStatus::kDeferredLoading));
        CheckEq("nec_crown_2 remains untouched while loading", std::string(fx.groups[4].wargear.Icon()),
                std::string(kBrokenNecronOldItem));
    });

    allure::step("Defer when Wargear vector is empty", [&]() {
        fx.SetLoading(0u);
        fx.BindWargear(0u);
        const WargearIconSummary s = ApplyFinalStandWargearIconsInMemory(fx.Layout());
        CheckEq("Empty Wargear vector status is kDeferredLoading", static_cast<unsigned>(s.status),
                static_cast<unsigned>(WargearIconStatus::kDeferredLoading));
    });

    allure::step("Defer when pbgmImpl pointer is null", [&]() {
        WargearIconLayout nullLayout = fx.Layout();
        nullLayout.pbgmImpl = 0u;
        const WargearIconSummary s = ApplyFinalStandWargearIconsInMemory(nullLayout);
        CheckEq("Null pbgmImpl status is kDeferredLoading", static_cast<unsigned>(s.status),
                static_cast<unsigned>(WargearIconStatus::kDeferredLoading));
    });
}

enum class FaultKind : unsigned {
    kBadVtable = 0u,
    kWrongKey = 1u,
    kUnexpectedStockIcon = 2u,
    kMissingBlueprint = 3u,
    kDuplicateBlueprint = 4u,
    kWrongIconPrefix = 5u,
    kCapacityOverflow = 6u,
    kWrongGroupType = 7u,
    kInvalidLayoutBounds = 8u,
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

class FinalStandWargearIconFailClosedSuite : public ::testing::TestWithParam<FailClosedCase> {};

TEST_P(FinalStandWargearIconFailClosedSuite, RefusesAtomicallyWithoutPartialWrites) {
    const FailClosedCase tc = GetParam();
    allure::test()
        .name(std::string("Fail-closed guard refuses atomically on ") + tc.name)
        .description(
            "When any of the seven Necron wargear blueprints fails validation (wrong vtable, missing key, "
            "unexpected stock icon, missing/duplicate blueprint, wrong DATA:UI/textures/ prefix, capacity "
            "overflow, wrong group type, or out-of-bounds layout), ApplyFinalStandWargearIconsInMemory must "
            "return kRefusedLayout with ZERO partial mutations.")
        .epic("Final Stand 0.81 Compatibility")
        .feature("Runtime Wargear Icon Overrides")
        .story("Atomic fail-closed guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    SyntheticPbgmFixture fx;
    WargearIconLayout layout = fx.Layout();
    switch (tc.fault) {
    case FaultKind::kBadVtable:
        fx.groups[4].wargear.WriteU32(0u, 0x0BADF00Du);
        break;
    case FaultKind::kWrongKey:
        layout.wargearKey = 0x0130FFFFu;
        break;
    case FaultKind::kUnexpectedStockIcon:
        fx.groups[4].wargear.SetIcon("DATA:UI/textures/necron/icon_wargear/unexpected_upstream_icon");
        break;
    case FaultKind::kMissingBlueprint:
        fx.groups[5].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\other_item",
                          kBrokenNecronOldItem);
        fx.BindWargear(9u);
        break;
    case FaultKind::kDuplicateBlueprint:
        fx.groups[8].Init("wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_2",
                          kBrokenNecronOldItem);
        fx.BindWargear(9u);
        break;
    case FaultKind::kWrongIconPrefix:
        fx.groups[1].wargear.SetIcon("not_a_texture_root/old_item");
        break;
    case FaultKind::kCapacityOverflow:
        layout.iconNameCapacity = 48u;
        break;
    case FaultKind::kWrongGroupType:
        fx.groups[4].SyncHeaders(0x14u, 1u);
        break;
    case FaultKind::kInvalidLayoutBounds:
        layout.iconNameOffset = kSyntheticWargearSize - 0x40u;
        layout.iconNameCapacity = 0x100u;
        break;
    }

    WargearIconSummary s = {};
    allure::step("Run apply against faulted synthetic PBGM", [&]() {
        s = ApplyFinalStandWargearIconsInMemory(layout);
        AttachJson("Fail-closed result", FormatSummaryJson(tc.name, s, fx));
    });

    allure::step("Verify kRefusedLayout and zero partial mutations", [&]() {
        CheckEq("Status is kRefusedLayout", static_cast<unsigned>(s.status),
                static_cast<unsigned>(WargearIconStatus::kRefusedLayout));
        CheckEq("patchedCount == 0", s.patchedCount, 0u);
        const std::string expectedGroup1 = tc.fault == FaultKind::kWrongIconPrefix
            ? std::string("not_a_texture_root/old_item")
            : std::string(kBrokenNecronOldItem);
        CheckEq("nec_crown_1 remained unchanged (no partial write)", std::string(fx.groups[1].wargear.Icon()),
                expectedGroup1);
        CheckEq("nec_crown_fire remained stock (no partial write)", std::string(fx.groups[2].wargear.Icon()),
                std::string(kBrokenNecronOldItem));
        CheckEq("nec_cmd_default remained stock (no partial write)", std::string(fx.groups[6].wargear.Icon()),
                std::string("DATA:UI/textures/necron/icon_wargear/nec_cmd_default"));
        CheckEq("nec_flayed_mantle remained stock (no partial write)", std::string(fx.groups[7].wargear.Icon()),
                std::string(kBrokenNecronOldItem));
    });
}

INSTANTIATE_TEST_SUITE_P(
    FaultMatrix,
    FinalStandWargearIconFailClosedSuite,
    ::testing::Values(
        FailClosedCase{"BadWargearVtable", FaultKind::kBadVtable},
        FailClosedCase{"WrongWargearKey", FaultKind::kWrongKey},
        FailClosedCase{"UnexpectedStockIcon", FaultKind::kUnexpectedStockIcon},
        FailClosedCase{"MissingWargearBlueprint", FaultKind::kMissingBlueprint},
        FailClosedCase{"DuplicateWargearBlueprint", FaultKind::kDuplicateBlueprint},
        FailClosedCase{"WrongTexturePrefix", FaultKind::kWrongIconPrefix},
        FailClosedCase{"CapacityOverflow", FaultKind::kCapacityOverflow},
        FailClosedCase{"WrongGroupType", FaultKind::kWrongGroupType},
        FailClosedCase{"InvalidLayoutBounds", FaultKind::kInvalidLayoutBounds}),
    FailClosedParamName{});

} // namespace
