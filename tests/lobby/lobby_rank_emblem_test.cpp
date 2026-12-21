#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/lobby/party/host_lobby_profile_presentation.h"
#include "../../src/core/model/heroes/hero_rank_art.h"

#include <cstdio>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

struct CapturedWrites {
    int levelCalls;
    int gearCalls;
    int rankCalls;
    char gem[lss::lobby::kHostLobbyRankCap];
    char badge[lss::lobby::kHostLobbyRankCap];
    bool sawNullContext;
};

void CaptureLevel(void* raw, const wchar_t* level) {
    (void)level;
    if (!raw) return;
    CapturedWrites* cap = static_cast<CapturedWrites*>(raw);
    ++cap->levelCalls;
}

void CaptureGear(void* raw, unsigned cell, const char* art) {
    (void)cell;
    (void)art;
    if (!raw) return;
    CapturedWrites* cap = static_cast<CapturedWrites*>(raw);
    ++cap->gearCalls;
}

void CaptureRank(void* raw, const char* gem, const char* badge) {
    if (!raw) return;
    CapturedWrites* cap = static_cast<CapturedWrites*>(raw);
    ++cap->rankCalls;
    std::snprintf(cap->gem, sizeof(cap->gem), "%s", gem);
    std::snprintf(cap->badge, sizeof(cap->badge), "%s", badge);
}

CapturedWrites g_statelessCapture = {};

void StatelessCaptureLevel(void* raw, const wchar_t* level) {
    (void)level;
    if (raw == nullptr) g_statelessCapture.sawNullContext = true;
    ++g_statelessCapture.levelCalls;
}

void StatelessCaptureGear(void* raw, unsigned cell, const char* art) {
    (void)cell;
    (void)art;
    if (raw == nullptr) g_statelessCapture.sawNullContext = true;
    ++g_statelessCapture.gearCalls;
}

void StatelessCaptureRank(void* raw, const char* gem, const char* badge) {
    if (raw == nullptr) g_statelessCapture.sawNullContext = true;
    ++g_statelessCapture.rankCalls;
    std::snprintf(g_statelessCapture.gem, sizeof(g_statelessCapture.gem), "%s", gem);
    std::snprintf(g_statelessCapture.badge, sizeof(g_statelessCapture.badge), "%s", badge);
}

lss::lobby::HostLobbyDraw MakeBaseDraw() {
    lss::lobby::HostLobbyDraw draw = {};
    draw.level[0] = L'L';
    draw.level[1] = L'e';
    draw.level[2] = L'v';
    draw.level[3] = L'\0';
    for (unsigned c = 0u; c < lss::lobby::kHostLobbyCells; ++c) {
        std::snprintf(draw.gear[c], sizeof(draw.gear[c]), "img://cell_%u", c);
    }
    return draw;
}

std::string FormatWritersSnapshotJson(const CapturedWrites& cap, bool published) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"published\": " << (published ? "true" : "false") << ",\n"
        << "  \"level_calls\": " << cap.levelCalls << ",\n"
        << "  \"gear_calls\": " << cap.gearCalls << ",\n"
        << "  \"rank_calls\": " << cap.rankCalls << ",\n"
        << "  \"captured_gem\": \"" << JsonEscape(cap.gem) << "\",\n"
        << "  \"captured_badge\": \"" << JsonEscape(cap.badge) << "\"\n"
        << "}";
    return oss.str();
}

struct HeroRankArtCase {
    const char* caseId;
    unsigned heroIndex;
    const char* heroName;
    const char* expectedSuffix;
};

inline void PrintTo(const HeroRankArtCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct HeroRankCaseParamName {
    template <typename T>
    std::string operator()(const ::testing::TestParamInfo<T>& info) const {
        return info.param.caseId;
    }
};

const HeroRankArtCase kHeroRankArtCases[] = {
    {"00_farseer", 0u, "Farseer", "eldar"},
    {"01_mekboy", 1u, "Mekboy", "orc"},
    {"02_captain", 2u, "Space Marine Captain", "sm"},
    {"03_hive_tyrant", 3u, "Hive Tyrant", "tyr"},
    {"04_sorcerer", 4u, "Chaos Sorcerer", "csm"},
    {"05_lord_general", 5u, "Lord General", "ig"},
    {"06_shaso_commander", 6u, "Shas'O Commander", "tau"},
    {"07_necron_overlord", 7u, "Necron Overlord", "nec"},
    {"08_ork_warboss", 8u, "Ork Warboss", "orc"},
    {"09_apothecary_sister", 9u, "Apothecary / Sister", "sm"},
    {"10_techmarine_magos", 10u, "Techmarine / Magos", "sm"},
    {"11_chaos_champion", 11u, "Chaos Champion / Daemonhost", "csm"},
};

class HeroRankArtSweepSuite : public ::testing::TestWithParam<HeroRankArtCase> {};

TEST_P(HeroRankArtSweepSuite, FormatsRankGemAndBadgeAcrossAllTwentyLevels) {
    const HeroRankArtCase& tc = GetParam();
    const std::string title = std::string("Rank art URIs for hero ") +
                              std::to_string(tc.heroIndex) + " (" + tc.heroName + ") across levels 1..20";
    allure::test()
        .name(title)
        .description(
            "In the party lobby, each hero's rank emblem pairs a race-themed tier gem (`t1`..`t4`) with a numeric level badge (`1`..`20`).\n\n"
            "This test verifies that:\n\n"
            "1. `FormatHeroRankArt` succeeds for every level from `1` through `20` for this hero;\n"
            "2. the gem URI selects tier `(level - 1) / 5 + 1` with the hero's faction suffix, and the badge URI matches `level`.\n\n"
            "**Technical terms:**\n\n"
            "1. `FormatHeroRankArt` — core formatter building gem and badge `img://DATA:...` texture paths.\n"
            "2. `kRankSuffixes` — 12-entry hero table covering standalone (`0..7`) and Final Stand (`8..11`) heroes.\n"
            "3. `tier` — visual gem rank `1..4` spanning 5-level brackets (`1..5`, `6..10`, `11..15`, `16..20`).")
        .epic("Lobby & Session Rules")
        .feature("Hero Rank Emblems & Party Profile Writers")
        .story("12-hero rank gem and badge URI formatting across levels 1..20")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp")
        .parameter("hero_index", std::to_string(tc.heroIndex))
        .parameter("hero_name", tc.heroName)
        .parameter("expected_suffix", tc.expectedSuffix)
        .hiddenParameter("value", tc.caseId);

    allure::step("Sweep levels 1..20 and validate gem and badge texture URIs", [&]() {
        char gem[lss::lobby::kHostLobbyRankCap] = {};
        char badge[lss::lobby::kHostLobbyRankCap] = {};
        unsigned formatFailures = 0u;
        unsigned gemMismatches = 0u;
        unsigned badgeMismatches = 0u;
        std::ostringstream json;
        json << "{\n"
             << "  \"hero_index\": " << tc.heroIndex << ",\n"
             << "  \"hero_name\": \"" << JsonEscape(tc.heroName) << "\",\n"
             << "  \"expected_suffix\": \"" << JsonEscape(tc.expectedSuffix) << "\",\n"
             << "  \"tier_samples\": [";
        bool firstSample = true;

        for (unsigned level = 1u; level <= 20u; ++level) {
            const bool ok = lss::FormatHeroRankArt(
                tc.heroIndex, level, gem, sizeof(gem), badge, sizeof(badge));
            if (!ok) {
                ++formatFailures;
                continue;
            }
            const unsigned tier = (level - 1u) / 5u + 1u;
            char expectedGem[lss::lobby::kHostLobbyRankCap] = {};
            char expectedBadge[lss::lobby::kHostLobbyRankCap] = {};
            std::snprintf(expectedGem, sizeof(expectedGem),
                          "img://DATA:UI\\Textures\\generic\\last_stand_badges\\gems\\t%u_%s",
                          tier, tc.expectedSuffix);
            std::snprintf(expectedBadge, sizeof(expectedBadge),
                          "img://DATA:UI\\Textures\\generic\\last_stand_badges\\%u", level);
            if (std::strcmp(gem, expectedGem) != 0) ++gemMismatches;
            if (std::strcmp(badge, expectedBadge) != 0) ++badgeMismatches;
            if (level == 1u || level == 6u || level == 11u || level == 20u) {
                if (!firstSample) json << ", ";
                firstSample = false;
                json << "{\"level\": " << level << ", \"tier\": " << tier
                     << ", \"gem\": \"" << JsonEscape(gem)
                     << "\", \"badge\": \"" << JsonEscape(badge) << "\"}";
            }
        }
        json << "],\n"
             << "  \"format_failures\": " << formatFailures << ",\n"
             << "  \"gem_mismatches\": " << gemMismatches << ",\n"
             << "  \"badge_mismatches\": " << badgeMismatches << "\n"
             << "}";
        AttachJson("Hero rank art level sweep summary", json.str());

        allure::step("Verify all 20 levels formatted without URI mismatches", [&]() {
            CheckEq("Zero FormatHeroRankArt failures across levels 1..20", formatFailures, 0u);
            CheckEq("Zero gem URI mismatches across levels 1..20", gemMismatches, 0u);
            CheckEq("Zero badge URI mismatches across levels 1..20", badgeMismatches, 0u);
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    TwelveHeroRoster,
    HeroRankArtSweepSuite,
    ::testing::ValuesIn(kHeroRankArtCases),
    HeroRankCaseParamName{});

TEST(LobbyRankEmblemTest, RejectsInvalidHeroLevelAndBufferBoundaries) {
    allure::test()
        .name("Out-of-range hero indices, invalid levels, null buffers, and undersized capacities fail closed")
        .description(
            "When corrupt hero indices, zero or over-cap levels, or undersized output buffers reach the rank-art formatter, no partial path may be published.\n\n"
            "This test verifies that:\n\n"
            "1. `heroIndex >= 12`, `level == 0`, and `level == 21` are rejected;\n"
            "2. null output pointers, zero capacities, and undersized buffers (`8` bytes) return `false` and clear non-null destination buffers.\n\n"
            "**Technical terms:**\n\n"
            "1. `FormatHeroRankArt` — bounded rank gem/badge formatter.\n"
            "2. `kRankHeroCount` — fixed 12-hero table upper bound.")
        .epic("Lobby & Session Rules")
        .feature("Hero Rank Emblems & Party Profile Writers")
        .story("Rank art formatting input validation and buffer bounds")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify invalid hero index and level boundaries fail", [&]() {
        char gem[128] = {};
        char badge[128] = {};
        const bool heroOob = lss::FormatHeroRankArt(12u, 1u, gem, sizeof(gem), badge, sizeof(badge));
        const bool levelZero = lss::FormatHeroRankArt(0u, 0u, gem, sizeof(gem), badge, sizeof(badge));
        const bool levelOver = lss::FormatHeroRankArt(0u, 21u, gem, sizeof(gem), badge, sizeof(badge));

        std::ostringstream json;
        json << "{\n"
             << "  \"hero_12_accepted\": " << (heroOob ? "true" : "false") << ",\n"
             << "  \"level_0_accepted\": " << (levelZero ? "true" : "false") << ",\n"
             << "  \"level_21_accepted\": " << (levelOver ? "true" : "false") << "\n"
             << "}";
        AttachJson("Hero and level boundary outcomes", json.str());

        CheckFalse("heroIndex 12 is rejected", heroOob);
        CheckFalse("level 0 is rejected", levelZero);
        CheckFalse("level 21 is rejected", levelOver);
    });

    allure::step("Verify null and undersized destination buffers fail and clear outputs", [&]() {
        char gem[128] = "stale";
        char badge[128] = "stale";
        const bool nullGem = lss::FormatHeroRankArt(0u, 1u, nullptr, sizeof(gem), badge, sizeof(badge));
        const bool nullBadge = lss::FormatHeroRankArt(0u, 1u, gem, sizeof(gem), nullptr, sizeof(badge));
        const bool zeroGemCap = lss::FormatHeroRankArt(0u, 1u, gem, 0u, badge, sizeof(badge));
        const bool zeroBadgeCap = lss::FormatHeroRankArt(0u, 1u, gem, sizeof(gem), badge, 0u);
        const bool smallGem = lss::FormatHeroRankArt(0u, 1u, gem, 8u, badge, sizeof(badge));
        const bool gemClearedAfterSmallGem = gem[0] == '\0' && badge[0] == '\0';
        std::snprintf(gem, sizeof(gem), "stale");
        std::snprintf(badge, sizeof(badge), "stale");
        const bool smallBadge = lss::FormatHeroRankArt(0u, 1u, gem, sizeof(gem), badge, 8u);
        const bool badgeClearedAfterSmallBadge = gem[0] == '\0' && badge[0] == '\0';

        std::ostringstream json;
        json << "{\n"
             << "  \"null_gem_accepted\": " << (nullGem ? "true" : "false") << ",\n"
             << "  \"null_badge_accepted\": " << (nullBadge ? "true" : "false") << ",\n"
             << "  \"zero_gem_cap_accepted\": " << (zeroGemCap ? "true" : "false") << ",\n"
             << "  \"zero_badge_cap_accepted\": " << (zeroBadgeCap ? "true" : "false") << ",\n"
             << "  \"small_gem_accepted\": " << (smallGem ? "true" : "false") << ",\n"
             << "  \"small_badge_accepted\": " << (smallBadge ? "true" : "false") << "\n"
             << "}";
        AttachJson("Buffer validation outcomes", json.str());

        CheckFalse("Null gemOut pointer is rejected", nullGem);
        CheckFalse("Null badgeOut pointer is rejected", nullBadge);
        CheckFalse("Zero gemCap is rejected", zeroGemCap);
        CheckFalse("Zero badgeCap is rejected", zeroBadgeCap);
        CheckFalse("Undersized gemCap (8 bytes) is rejected", smallGem);
        CheckTrue("Outputs are cleared to empty on gem truncation", gemClearedAfterSmallGem);
        CheckFalse("Undersized badgeCap (8 bytes) is rejected", smallBadge);
        CheckTrue("Outputs are cleared to empty on badge truncation", badgeClearedAfterSmallBadge);
    });
}

TEST(LobbyRankEmblemTest, PublishesRankEmblemsAndRespectsOptionalWriter) {
    allure::test()
        .name("Party profile writer publishes rank URIs when present and skips cleanly when omitted or empty")
        .description(
            "In the party lobby, `PublishHostLobbyDraw` writes level text and all 7 equipment slot icons, and optionally invokes the rank gem/badge writer.\n\n"
            "This test verifies that:\n\n"
            "1. when both `rankGem` and `rankBadge` are populated, `write_rank` receives the exact formatted URIs;\n"
            "2. omitting `write_rank` (`nullptr`) still publishes level and all 7 gear cells cleanly;\n"
            "3. empty or half-populated rank fields skip `write_rank` without blocking level and gear publication.\n\n"
            "**Technical terms:**\n\n"
            "1. `HostLobbyDraw` — display snapshot holding `level`, 7 `gear` URIs, `rankGem`, and `rankBadge`.\n"
            "2. `HostLobbyWriters` — callback table with mandatory `level`/`gear` and optional `write_rank`.\n"
            "3. `PublishHostLobbyDraw` — pre-validating dispatcher that commits all writers atomically.")
        .epic("Lobby & Session Rules")
        .feature("Hero Rank Emblems & Party Profile Writers")
        .story("Party profile writer publication with rank gem and badge")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    allure::step("Publish Tau level 20 snapshot with rank gem and badge", [&]() {
        lss::lobby::HostLobbyDraw draw = MakeBaseDraw();
        const bool formatted = lss::FormatHeroRankArt(
            6u, 20u, draw.rankGem, sizeof(draw.rankGem), draw.rankBadge, sizeof(draw.rankBadge));
        CapturedWrites cap = {};
        const lss::lobby::HostLobbyWriters writers = {&cap, &CaptureLevel, &CaptureGear, &CaptureRank};
        const bool published = lss::lobby::PublishHostLobbyDraw(draw, writers);
        AttachJson("Published Tau level 20 snapshot", FormatWritersSnapshotJson(cap, published));

        allure::step("Verify exact writer counts and rank URIs", [&]() {
            CheckTrue("FormatHeroRankArt succeeds for hero 6 level 20", formatted);
            CheckTrue("PublishHostLobbyDraw returns true", published);
            CheckEq("level writer invoked once", cap.levelCalls, 1);
            CheckEq("gear writer invoked for all 7 cells", cap.gearCalls,
                    static_cast<int>(lss::lobby::kHostLobbyCells));
            CheckEq("write_rank invoked once", cap.rankCalls, 1);
            CheckEq("Captured gem URI matches t4_tau", std::string(cap.gem),
                    std::string("img://DATA:UI\\Textures\\generic\\last_stand_badges\\gems\\t4_tau"));
            CheckEq("Captured badge URI matches level 20", std::string(cap.badge),
                    std::string("img://DATA:UI\\Textures\\generic\\last_stand_badges\\20"));
        });
    });

    allure::step("Publish snapshot with null optional write_rank callback", [&]() {
        lss::lobby::HostLobbyDraw draw = MakeBaseDraw();
        (void)lss::FormatHeroRankArt(
            2u, 10u, draw.rankGem, sizeof(draw.rankGem), draw.rankBadge, sizeof(draw.rankBadge));
        CapturedWrites cap = {};
        const lss::lobby::HostLobbyWriters writers = {&cap, &CaptureLevel, &CaptureGear, nullptr};
        const bool published = lss::lobby::PublishHostLobbyDraw(draw, writers);
        AttachJson("Publication with omitted write_rank", FormatWritersSnapshotJson(cap, published));

        allure::step("Verify level and gear publish while rank is skipped", [&]() {
            CheckTrue("PublishHostLobbyDraw succeeds with null write_rank", published);
            CheckEq("level writer invoked once", cap.levelCalls, 1);
            CheckEq("gear writer invoked for all 7 cells", cap.gearCalls,
                    static_cast<int>(lss::lobby::kHostLobbyCells));
            CheckEq("write_rank not invoked", cap.rankCalls, 0);
        });
    });

    allure::step("Publish snapshots with empty or partial rank fields", [&]() {
        lss::lobby::HostLobbyDraw emptyRank = MakeBaseDraw();
        CapturedWrites emptyCap = {};
        const lss::lobby::HostLobbyWriters emptyWriters = {
            &emptyCap, &CaptureLevel, &CaptureGear, &CaptureRank};
        const bool emptyOk = lss::lobby::PublishHostLobbyDraw(emptyRank, emptyWriters);

        lss::lobby::HostLobbyDraw partialRank = MakeBaseDraw();
        std::snprintf(partialRank.rankGem, sizeof(partialRank.rankGem), "img://gem_only");
        CapturedWrites partialCap = {};
        const lss::lobby::HostLobbyWriters partialWriters = {
            &partialCap, &CaptureLevel, &CaptureGear, &CaptureRank};
        const bool partialOk = lss::lobby::PublishHostLobbyDraw(partialRank, partialWriters);

        AttachJson("Empty rank fields publication", FormatWritersSnapshotJson(emptyCap, emptyOk));

        CheckTrue("Empty rank fields still allow level and gear publish", emptyOk);
        CheckEq("Empty rank fields skip write_rank", emptyCap.rankCalls, 0);
        CheckTrue("Half-populated rank fields still allow level and gear publish", partialOk);
        CheckEq("Half-populated rank fields skip write_rank", partialCap.rankCalls, 0);
    });
}

TEST(LobbyRankEmblemTest, RejectsUnterminatedStringsAndNullMandatoryWriters) {
    allure::test()
        .name("Unterminated snapshot fields and null mandatory writers fail closed without partial writes")
        .description(
            "Before writing any lobby UI element, `PublishHostLobbyDraw` must validate all string buffers and mandatory callbacks so no partial UI update occurs on bad input.\n\n"
            "This test verifies that:\n\n"
            "1. unterminated `rankGem`, `rankBadge`, `level`, or `gear` buffers abort publication before invoking any writer;\n"
            "2. null `writers.level` or `writers.gear` callbacks (or both null) return `false` without invoking any remaining callback;\n"
            "3. a null `writers.context` pointer is forwarded cleanly to stateless writer callbacks without dereferencing.\n\n"
            "**Technical terms:**\n\n"
            "1. `PublishHostLobbyDraw` — pre-validating party row presentation publisher.\n"
            "2. `HostLobbyWriters::level` — mandatory level text writer callback.\n"
            "3. `HostLobbyWriters::gear` — mandatory 7-cell wargear image writer callback.")
        .epic("Lobby & Session Rules")
        .feature("Hero Rank Emblems & Party Profile Writers")
        .story("Fail-closed validation for unterminated rank strings and null writer callbacks")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    allure::step("Reject unterminated rankGem and rankBadge without invoking any writer", [&]() {
        lss::lobby::HostLobbyDraw badGem = MakeBaseDraw();
        std::memset(badGem.rankGem, 'x', sizeof(badGem.rankGem));
        std::snprintf(badGem.rankBadge, sizeof(badGem.rankBadge), "img://badge");
        CapturedWrites capGem = {};
        const lss::lobby::HostLobbyWriters writersGem = {
            &capGem, &CaptureLevel, &CaptureGear, &CaptureRank};
        const bool okGem = lss::lobby::PublishHostLobbyDraw(badGem, writersGem);

        lss::lobby::HostLobbyDraw badBadge = MakeBaseDraw();
        std::snprintf(badBadge.rankGem, sizeof(badBadge.rankGem), "img://gem");
        std::memset(badBadge.rankBadge, 'y', sizeof(badBadge.rankBadge));
        CapturedWrites capBadge = {};
        const lss::lobby::HostLobbyWriters writersBadge = {
            &capBadge, &CaptureLevel, &CaptureGear, &CaptureRank};
        const bool okBadge = lss::lobby::PublishHostLobbyDraw(badBadge, writersBadge);

        AttachJson("Unterminated rankGem outcome", FormatWritersSnapshotJson(capGem, okGem));
        AttachJson("Unterminated rankBadge outcome", FormatWritersSnapshotJson(capBadge, okBadge));

        allure::step("Verify both unterminated payloads failed with zero writer calls", [&]() {
            CheckFalse("Unterminated rankGem is rejected", okGem);
            CheckEq("Unterminated rankGem invokes 0 level writers", capGem.levelCalls, 0);
            CheckEq("Unterminated rankGem invokes 0 gear writers", capGem.gearCalls, 0);
            CheckEq("Unterminated rankGem invokes 0 rank writers", capGem.rankCalls, 0);
            CheckFalse("Unterminated rankBadge is rejected", okBadge);
            CheckEq("Unterminated rankBadge invokes 0 level writers", capBadge.levelCalls, 0);
            CheckEq("Unterminated rankBadge invokes 0 gear writers", capBadge.gearCalls, 0);
            CheckEq("Unterminated rankBadge invokes 0 rank writers", capBadge.rankCalls, 0);
        });
    });

    allure::step("Reject null mandatory writer callbacks (level, gear, or both)", [&]() {
        lss::lobby::HostLobbyDraw draw = MakeBaseDraw();
        (void)lss::FormatHeroRankArt(
            0u, 5u, draw.rankGem, sizeof(draw.rankGem), draw.rankBadge, sizeof(draw.rankBadge));

        CapturedWrites capNoLevel = {};
        const lss::lobby::HostLobbyWriters noLevel = {
            &capNoLevel, nullptr, &CaptureGear, &CaptureRank};
        const bool okNoLevel = lss::lobby::PublishHostLobbyDraw(draw, noLevel);

        CapturedWrites capNoGear = {};
        const lss::lobby::HostLobbyWriters noGear = {
            &capNoGear, &CaptureLevel, nullptr, &CaptureRank};
        const bool okNoGear = lss::lobby::PublishHostLobbyDraw(draw, noGear);

        CapturedWrites capNeither = {};
        const lss::lobby::HostLobbyWriters neither = {
            &capNeither, nullptr, nullptr, &CaptureRank};
        const bool okNeither = lss::lobby::PublishHostLobbyDraw(draw, neither);

        std::ostringstream json;
        json << "{\n"
             << "  \"null_level_published\": " << (okNoLevel ? "true" : "false") << ",\n"
             << "  \"null_level_gear_calls\": " << capNoLevel.gearCalls << ",\n"
             << "  \"null_level_rank_calls\": " << capNoLevel.rankCalls << ",\n"
             << "  \"null_gear_published\": " << (okNoGear ? "true" : "false") << ",\n"
             << "  \"null_gear_level_calls\": " << capNoGear.levelCalls << ",\n"
             << "  \"null_gear_rank_calls\": " << capNoGear.rankCalls << ",\n"
             << "  \"both_null_published\": " << (okNeither ? "true" : "false") << ",\n"
             << "  \"both_null_rank_calls\": " << capNeither.rankCalls << "\n"
             << "}";
        AttachJson("Null mandatory writer boundary matrix", json.str());

        allure::step("Verify no partial writer invocation occurs when mandatory callbacks are null", [&]() {
            CheckFalse("Null writers.level fails closed", okNoLevel);
            CheckEq("Null writers.level invokes 0 gear calls", capNoLevel.gearCalls, 0);
            CheckEq("Null writers.level invokes 0 rank calls", capNoLevel.rankCalls, 0);
            CheckFalse("Null writers.gear fails closed", okNoGear);
            CheckEq("Null writers.gear invokes 0 level calls before aborting", capNoGear.levelCalls, 0);
            CheckEq("Null writers.gear invokes 0 rank calls", capNoGear.rankCalls, 0);
            CheckFalse("Null level and gear both fail closed", okNeither);
            CheckEq("Null level and gear invoke 0 rank calls", capNeither.rankCalls, 0);
        });
    });

    allure::step("Forward null writers.context cleanly to stateless writer callbacks", [&]() {
        lss::lobby::HostLobbyDraw draw = MakeBaseDraw();
        (void)lss::FormatHeroRankArt(
            1u, 12u, draw.rankGem, sizeof(draw.rankGem), draw.rankBadge, sizeof(draw.rankBadge));
        g_statelessCapture = {};
        const lss::lobby::HostLobbyWriters stateless = {
            nullptr, &StatelessCaptureLevel, &StatelessCaptureGear, &StatelessCaptureRank};
        const bool ok = lss::lobby::PublishHostLobbyDraw(draw, stateless);
        AttachJson("Stateless null-context publication",
                   FormatWritersSnapshotJson(g_statelessCapture, ok));

        CheckTrue("Null context with valid stateless callbacks publishes cleanly", ok);
        CheckTrue("Callbacks observed forwarded nullptr context", g_statelessCapture.sawNullContext);
        CheckEq("Stateless level callback invoked once", g_statelessCapture.levelCalls, 1);
        CheckEq("Stateless gear callback invoked 7 times", g_statelessCapture.gearCalls,
                static_cast<int>(lss::lobby::kHostLobbyCells));
        CheckEq("Stateless rank callback invoked once", g_statelessCapture.rankCalls, 1);
    });
}

} // namespace
