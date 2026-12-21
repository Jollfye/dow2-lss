#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"

#include <climits>
#include <cstdint>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

void WriteU32(unsigned char* buf, unsigned offset, unsigned value) {
    std::memcpy(buf + offset, &value, sizeof(value));
}

unsigned AddressOf(const void* ptr) {
    return static_cast<unsigned>(reinterpret_cast<uintptr_t>(ptr));
}

struct PartyMemoryFixture {
    std::vector<unsigned char> image;
    std::vector<unsigned char> manager;
    unsigned char account[lss::dow2::kAccountRecordStatusOffset + sizeof(unsigned)];
    unsigned char record[lss::dow2::kPartyGroupsCountOffset + sizeof(unsigned)];
    unsigned char link[lss::dow2::kPartyLinkLocalIsHostOffset + 1u];
    unsigned char group[lss::dow2::kGroupMembersCountOffset + sizeof(unsigned)];
    unsigned char members[3u * lss::dow2::kGroupMemberStride];
    unsigned char rows[3u * 0xC8u];
    unsigned char entries[lss::dow2::kPartyEntryStride];
    unsigned base;

    PartyMemoryFixture()
        : image(lss::dow2::kPartyManagerRva + sizeof(unsigned), 0u),
          manager(lss::dow2::kPartyServiceOffset + lss::dow2::kPartyRosterCountOffset + sizeof(unsigned), 0u),
          account{},
          record{},
          link{},
          group{},
          members{},
          rows{},
          entries{},
          base(AddressOf(image.data())) {
        using namespace lss::dow2;
        unsigned char* service = manager.data() + kPartyServiceOffset;
        unsigned char* user = manager.data() + kAccountServiceOffset;
        WriteU32(image.data(), kPartyManagerRva, AddressOf(manager.data()));
        WriteU32(service, 0u, base + kPartyServiceVtableRva);
        WriteU32(user, 0u, base + kAccountServiceVtableRva);
        WriteU32(user, kAccountSessionPtrOffset, AddressOf(account));
        WriteU32(user, kAccountRecordPtrOffset, AddressOf(account));
        WriteU32(account, kAccountRecordUidLoOffset, 51u);
    }

    void PopulateThreePlayerReorderedParty() {
        using namespace lss::dow2;
        unsigned char* service = manager.data() + kPartyServiceOffset;
        WriteU32(service, kPartyArrayOffset, AddressOf(entries));
        WriteU32(service, kPartyRosterCountOffset, 1u);
        WriteU32(entries, 0u, AddressOf(record));
        WriteU32(record, kPartyRecordStateOffset, kPartyRecordStateActive);
        WriteU32(record, kPartyRecordUidLoOffset, 42u);
        WriteU32(record, kPartyRecordLinkOffset, AddressOf(link));
        WriteU32(record, kPartyGroupsBeginOffset, AddressOf(group));
        WriteU32(record, kPartyGroupsCountOffset, 1u);
        WriteU32(group, kGroupMembersBeginOffset, AddressOf(members));
        WriteU32(group, kGroupMembersCountOffset, 3u);
        WriteU32(record, 0x1D8u, AddressOf(rows));
        WriteU32(record, 0x1E0u, 3u);
        for (unsigned i = 0u; i < 3u; ++i) {
            WriteU32(members, i * kGroupMemberStride + kGroupMemberUidLoOffset, 51u);
            WriteU32(members, i * kGroupMemberStride + kGroupMemberUidHiOffset, i + 1u);
            WriteU32(rows, i * 0xC8u + 8u, 51u);
            WriteU32(rows, i * 0xC8u + 12u, (i + 1u) % 3u + 1u);
        }
    }
};

struct AccountFixture {
    unsigned char manager[0x1B20];
    unsigned char record[0x80];
    unsigned dummySession;
    unsigned imageBase;
    unsigned managerAddr;
    unsigned recordAddr;
};

void InitAccountFixture(AccountFixture* f) {
    std::memset(f, 0, sizeof(*f));
    f->imageBase = 0x00400000u;
    f->dummySession = 1u;
    f->managerAddr = AddressOf(f->manager);
    f->recordAddr = AddressOf(f->record);

    const unsigned acctOff = lss::dow2::kAccountServiceOffset;
    WriteU32(f->manager, acctOff + 0u, f->imageBase + lss::dow2::kAccountServiceVtableRva);
    WriteU32(f->manager, acctOff + lss::dow2::kAccountSessionPtrOffset, AddressOf(&f->dummySession));
    WriteU32(f->manager, acctOff + lss::dow2::kAccountRecordPtrOffset, f->recordAddr);
    WriteU32(f->record, lss::dow2::kAccountRecordStatusOffset, 0u);
    WriteU32(f->record, lss::dow2::kAccountRecordUidLoOffset, 0x00B1F5EAu);
    WriteU32(f->record, lss::dow2::kAccountRecordUidHiOffset, 0u);
}

std::string FormatPartySnapshotJson(unsigned row,
                                    bool isLocal,
                                    const lss::dow2::NativeLastStandPartySnapshot& party) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"queried_row\": " << row << ",\n"
        << "  \"is_local_hero_row\": " << (isLocal ? "true" : "false") << ",\n"
        << "  \"service_valid\": " << (party.serviceValid ? "true" : "false") << ",\n"
        << "  \"has_party\": " << (party.hasParty ? "true" : "false") << ",\n"
        << "  \"local_is_host\": " << (party.localIsHost ? "true" : "false") << ",\n"
        << "  \"state\": " << party.state << ",\n"
        << "  \"party_record_count\": " << party.partyRecordCount << ",\n"
        << "  \"member_count\": " << party.memberCount << ",\n"
        << "  \"local_uid\": { \"lo\": " << party.localUidLo << ", \"hi\": " << party.localUidHi << " }\n"
        << "}";
    return oss.str();
}

std::string FormatAccountReadJson(const char* scenario,
                                  bool ok,
                                  unsigned lo,
                                  unsigned hi) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"scenario\": \"" << lss::test::JsonEscape(scenario) << "\",\n"
        << "  \"read_succeeded\": " << (ok ? "true" : "false") << ",\n"
        << "  \"uid_lo\": " << lo << ",\n"
        << "  \"uid_hi\": " << hi << "\n"
        << "}";
    return oss.str();
}

enum class AccountRejectionKind {
    WrongVtable,
    NullSessionPointer,
    NullRecordPointer,
    NonZeroStatus,
    ZeroUid,
    SentinelMaxUid,
    ZeroImageBase,
    ZeroManagerAddress
};

struct AccountRejectionCase {
    const char* paramName;
    const char* label;
    AccountRejectionKind kind;
};

inline void PrintTo(const AccountRejectionCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct AccountRejectionParamName {
    std::string operator()(const ::testing::TestParamInfo<AccountRejectionCase>& info) const {
        return info.param.paramName;
    }
};

class NativeAccountUidRejectionSuite : public ::testing::TestWithParam<AccountRejectionCase> {};

TEST(NativeLastStandPartySnapshotSuite, PrePartyEditorOwnsOnlyFirstHeroRow) {
    allure::test()
        .name("Pre-party hero editor owns only row 0")
        .description(
            "When the player opens the Hero Selection screen before joining a Last Stand party, "
            "only the first hero row belongs to the local player.\n\n"
            "**Technical terms:**\n\n"
            "1. `IsLocalNativeHeroMemberRow` — resolves whether a native Hero Selection row belongs to the local account.\n"
            "2. `kPartyManagerRva` — game image offset pointing to the native party manager instance.\n"
            "3. `partyRecordCount` — number of active party records reported by the native party service.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Party Snapshot Memory Reader")
        .story("Pre-party hero editor row ownership")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    PartyMemoryFixture fx;
    lss::dow2::NativeLastStandPartySnapshot row0Party = {};
    lss::dow2::NativeLastStandPartySnapshot row1Party = {};
    bool row0Local = false;
    bool row1Local = false;

    allure::step("Query local ownership for pre-party rows 0 and 1", [&]() {
        row0Local = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 0u, &row0Party);
        row1Local = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 1u, &row1Party);
        lss::test::AttachJson("Pre-party row 0 snapshot",
                              FormatPartySnapshotJson(0u, row0Local, row0Party));
    });

    allure::step("Verify only row 0 belongs to the local player before a party exists", [&]() {
        lss::test::CheckTrue("Row 0 is local in pre-party editor", row0Local);
        lss::test::CheckFalse("Row 1 is not local in pre-party editor", row1Local);
        lss::test::CheckTrue("Party service is marked valid", row0Party.serviceValid);
        lss::test::CheckFalse("No active party is present", row0Party.hasParty);
        lss::test::CheckEq("Party record count equals 0", row0Party.partyRecordCount, 0u);
    });
}

TEST(NativeLastStandPartySnapshotSuite, ThreePlayerPartyMatchesLocalHeroRowDespiteReorderedMovieRows) {
    allure::test()
        .name("3-player party matches each player to their movie row even when group order differs")
        .description(
            "In a 3-player Last Stand party, the Scaleform Hero Selection movie can display player "
            "rows in a different order than the underlying party group list. Each player must still "
            "be matched exclusively to the movie row carrying their own account identity.\n\n"
            "**Technical terms:**\n\n"
            "1. `IsLocalNativeHeroMemberRow` — matches the local account UID against the party-info hero row table.\n"
            "2. `kGroupMemberStride` — byte stride between member records inside the native party group.\n"
            "3. `localUidHi` — upper 32-bit word of the active local player's 64-bit account identifier.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Party Snapshot Memory Reader")
        .story("Multiplayer hero row matching across reordered movie rows")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    PartyMemoryFixture fx;
    fx.PopulateThreePlayerReorderedParty();

    for (unsigned player = 0u; player < 3u; ++player) {
        allure::step("Check movie row ownership from player " + std::to_string(player + 1u) + " perspective", [&]() {
            WriteU32(fx.account, lss::dow2::kAccountRecordUidHiOffset, player + 1u);
            fx.link[lss::dow2::kPartyLinkLocalIsHostOffset] = (player == 0u) ? 1u : 0u;

            for (unsigned row = 0u; row < 3u; ++row) {
                lss::dow2::NativeLastStandPartySnapshot party = {};
                const bool actual = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, row, &party);
                const bool expected = (player == (row + 1u) % 3u);
                if (expected) {
                    lss::test::AttachJson("Matched player row snapshot",
                                          FormatPartySnapshotJson(row, actual, party));
                }
                lss::test::CheckEq("Row " + std::to_string(row) + " ownership matches reordered identity",
                                   actual, expected);
                lss::test::CheckEq("Snapshot reports 3 party members", party.memberCount, 3u);
                lss::test::CheckEq("Snapshot reports localUidHi", party.localUidHi, player + 1u);
            }
        });
    }
}

TEST(NativeLastStandPartySnapshotSuite, UnresolvedOrAmbiguousPartyStateRefusesLocalHeroRow) {
    allure::test()
        .name("Unresolved, stale, duplicate, or empty movie rows fail closed")
        .description(
            "When the native party memory cannot uniquely identify which Hero Selection row belongs "
            "to the local player—such as an unrecognized account UID, a stale previously selected "
            "party, duplicate row identities, or unpopulated movie rows for a multi-player party—no "
            "row may be claimed as local.\n\n"
            "**Technical terms:**\n\n"
            "1. `kPartySelectedUidLoRva` — global RVA storing the currently selected party's low UID.\n"
            "2. `kPartyRecordUidLoOffset` — low UID offset within an active party record.\n"
            "3. `IsLocalNativeHeroMemberRow` — returns `false` on any ambiguous or inconsistent party state.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Party Snapshot Memory Reader")
        .story("Ambiguous and stale party records fail closed")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    PartyMemoryFixture fx;
    fx.PopulateThreePlayerReorderedParty();

    allure::step("Refuse all rows when local account UID does not match any movie row", [&]() {
        WriteU32(fx.account, lss::dow2::kAccountRecordUidHiOffset, 99u);
        lss::dow2::NativeLastStandPartySnapshot party = {};
        const bool r0 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 0u, &party);
        const bool r1 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 1u);
        const bool r2 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 2u);
        lss::test::AttachJson("Unresolved UID party snapshot", FormatPartySnapshotJson(0u, r0, party));
        lss::test::CheckFalse("Row 0 is refused for unresolved UID", r0);
        lss::test::CheckFalse("Row 1 is refused for unresolved UID", r1);
        lss::test::CheckFalse("Row 2 is refused for unresolved UID", r2);
    });

    allure::step("Refuse row when sole record belongs to a previously selected party", [&]() {
        WriteU32(fx.account, lss::dow2::kAccountRecordUidHiOffset, 2u);
        WriteU32(fx.image.data(), lss::dow2::kPartySelectedUidLoRva, 93u);
        lss::dow2::NativeLastStandPartySnapshot party = {};
        const bool r0 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 0u, &party);
        lss::test::AttachJson("Stale selected party snapshot", FormatPartySnapshotJson(0u, r0, party));
        lss::test::CheckFalse("Row 0 is refused when selected party UID differs", r0);
    });

    allure::step("Refuse rows when duplicate full identities appear in movie rows", [&]() {
        WriteU32(fx.image.data(), lss::dow2::kPartySelectedUidLoRva, 42u);
        WriteU32(fx.rows, 0xC8u + 12u, 2u);
        const bool r0 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 0u);
        const bool r1 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 1u);
        lss::test::CheckFalse("Row 0 is refused on duplicate identity", r0);
        lss::test::CheckFalse("Row 1 is refused on duplicate identity", r1);
    });

    allure::step("Refuse row when multi-player party has empty movie row table", [&]() {
        WriteU32(fx.record, 0x1E0u, 0u);
        lss::dow2::NativeLastStandPartySnapshot party = {};
        const bool r0 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 0u, &party);
        lss::test::AttachJson("Empty movie rows snapshot", FormatPartySnapshotJson(0u, r0, party));
        lss::test::CheckFalse("Row 0 is refused when movie rows are empty for 3 members", r0);
    });
}

TEST(NativeLastStandPartySnapshotSuite, SingleHostFallbackRequiresMatchingLocalHostIdentity) {
    allure::test()
        .name("Single-host party allows row 0 before movie rows populate only when host identity matches")
        .description(
            "When a host starts a single-player party before the Hero Selection movie populates "
            "its row table, row 0 may be claimed only if the sole party member matches the local "
            "host's account UID.\n\n"
            "**Technical terms:**\n\n"
            "1. `kGroupMembersCountOffset` — offset holding the active member count in a party group.\n"
            "2. `kPartyLinkLocalIsHostOffset` — byte flag indicating whether the local peer is party host.\n"
            "3. `IsLocalNativeHeroMemberRow` — validates `localUid == members[0]` when `heroRowCount == 0`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Party Snapshot Memory Reader")
        .story("Single-host hero row fallback before movie rows populate")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    PartyMemoryFixture fx;
    fx.PopulateThreePlayerReorderedParty();
    WriteU32(fx.record, 0x1E0u, 0u);
    WriteU32(fx.group, lss::dow2::kGroupMembersCountOffset, 1u);
    fx.link[lss::dow2::kPartyLinkLocalIsHostOffset] = 1u;

    allure::step("Refuse row 0 when single remaining member UID does not match local host", [&]() {
        WriteU32(fx.account, lss::dow2::kAccountRecordUidHiOffset, 2u);
        lss::dow2::NativeLastStandPartySnapshot party = {};
        const bool r0 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 0u, &party);
        lss::test::AttachJson("Mismatched single host snapshot", FormatPartySnapshotJson(0u, r0, party));
        lss::test::CheckFalse("Row 0 is refused when sole member UID != local host UID", r0);
    });

    allure::step("Allow only row 0 when single host matches sole member before movie rows populate", [&]() {
        WriteU32(fx.account, lss::dow2::kAccountRecordUidHiOffset, 1u);
        lss::dow2::NativeLastStandPartySnapshot party = {};
        const bool r0 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 0u, &party);
        const bool r1 = lss::dow2::IsLocalNativeHeroMemberRow(fx.base, 1u);
        lss::test::AttachJson("Matched single host snapshot", FormatPartySnapshotJson(0u, r0, party));
        lss::test::CheckTrue("Row 0 is owned by matching single host", r0);
        lss::test::CheckFalse("Row 1 is not owned by single host", r1);
    });
}

TEST(NativeLastStandPartySnapshotSuite, ValidAccountReadsLowAndHighUidWords) {
    allure::test()
        .name("Valid account record extracts 32-bit and 64-bit local account UIDs")
        .description(
            "Reading the local player's account identity from the native account service must "
            "extract both the low and high 32-bit UID words whenever the vtable, session, record, "
            "and status are valid.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadNativeLocalAccountUid` — validates account service pointers and reads `{uidLo, uidHi}`.\n"
            "2. `kAccountRecordUidLoOffset` — low 32-bit account UID field offset.\n"
            "3. `kAccountRecordUidHiOffset` — high 32-bit account UID field offset.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Party Snapshot Memory Reader")
        .story("Valid local account UID extraction")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    AccountFixture f;
    InitAccountFixture(&f);

    allure::step("Read valid account with zero high word", [&]() {
        unsigned lo = 0x11111111u;
        unsigned hi = 0x22222222u;
        const bool ok = lss::dow2::ReadNativeLocalAccountUid(f.imageBase, f.managerAddr, &lo, &hi);
        lss::test::AttachJson("32-bit UID read result", FormatAccountReadJson("32bit_uid", ok, lo, hi));
        lss::test::CheckTrue("ReadNativeLocalAccountUid returns true", ok);
        lss::test::CheckEq("Low UID word matches 0x00B1F5EA", lo, 0x00B1F5EAu);
        lss::test::CheckEq("High UID word matches 0", hi, 0u);
    });

    allure::step("Read valid 64-bit account UID with non-zero high word", [&]() {
        WriteU32(f.record, lss::dow2::kAccountRecordUidLoOffset, 0x01FC0270u);
        WriteU32(f.record, lss::dow2::kAccountRecordUidHiOffset, 0x01100001u);
        unsigned lo = 0u;
        unsigned hi = 0u;
        const bool ok = lss::dow2::ReadNativeLocalAccountUid(f.imageBase, f.managerAddr, &lo, &hi);
        lss::test::AttachJson("64-bit UID read result", FormatAccountReadJson("64bit_uid", ok, lo, hi));
        lss::test::CheckTrue("ReadNativeLocalAccountUid returns true for 64-bit UID", ok);
        lss::test::CheckEq("Low UID word matches 0x01FC0270", lo, 0x01FC0270u);
        lss::test::CheckEq("High UID word matches 0x01100001", hi, 0x01100001u);
    });
}

TEST_P(NativeAccountUidRejectionSuite, RejectsInvalidAccountStateAndZerosOutputs) {
    const AccountRejectionCase& tc = GetParam();
    allure::test()
        .name(std::string("Rejects invalid account state: ") + tc.label)
        .description(
            "If the native account service has an unexpected vtable, missing session or record "
            "pointer, non-zero error status, zero or sentinel `UINT_MAX` UID, or null base/manager "
            "addresses, the reader must fail safely and zero both UID outputs.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadNativeLocalAccountUid` — native account UID reader.\n"
            "2. `kAccountServiceVtableRva` — expected vtable RVA of the account service object.\n"
            "3. `kAccountRecordStatusOffset` — status dword required to be `0` for active records.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Party Snapshot Memory Reader")
        .story("Invalid local account state fails closed and zeros outputs")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp")
        .parameter("Failure mode", tc.label)
        .hiddenParameter("value", tc.paramName);

    AccountFixture f;
    InitAccountFixture(&f);
    unsigned imageBase = f.imageBase;
    unsigned managerAddr = f.managerAddr;

    allure::step(std::string("Configure invalid account state: ") + tc.label, [&]() {
        switch (tc.kind) {
        case AccountRejectionKind::WrongVtable:
            WriteU32(f.manager, lss::dow2::kAccountServiceOffset + 0u, f.imageBase + 0x1234u);
            break;
        case AccountRejectionKind::NullSessionPointer:
            WriteU32(f.manager, lss::dow2::kAccountServiceOffset + lss::dow2::kAccountSessionPtrOffset, 0u);
            break;
        case AccountRejectionKind::NullRecordPointer:
            WriteU32(f.manager, lss::dow2::kAccountServiceOffset + lss::dow2::kAccountRecordPtrOffset, 0u);
            break;
        case AccountRejectionKind::NonZeroStatus:
            WriteU32(f.record, lss::dow2::kAccountRecordStatusOffset, 1u);
            break;
        case AccountRejectionKind::ZeroUid:
            WriteU32(f.record, lss::dow2::kAccountRecordUidLoOffset, 0u);
            WriteU32(f.record, lss::dow2::kAccountRecordUidHiOffset, 0u);
            break;
        case AccountRejectionKind::SentinelMaxUid:
            WriteU32(f.record, lss::dow2::kAccountRecordUidLoOffset, UINT_MAX);
            WriteU32(f.record, lss::dow2::kAccountRecordUidHiOffset, UINT_MAX);
            break;
        case AccountRejectionKind::ZeroImageBase:
            imageBase = 0u;
            break;
        case AccountRejectionKind::ZeroManagerAddress:
            managerAddr = 0u;
            break;
        }
    });

    unsigned lo = 0x99u;
    unsigned hi = 0x88u;
    bool ok = true;

    allure::step("Attempt to read local account UID", [&]() {
        ok = lss::dow2::ReadNativeLocalAccountUid(imageBase, managerAddr, &lo, &hi);
        lss::test::AttachJson("Rejected account UID read result", FormatAccountReadJson(tc.paramName, ok, lo, hi));
    });

    allure::step("Verify reader fails closed and zeros both UID outputs", [&]() {
        lss::test::CheckFalse("ReadNativeLocalAccountUid returns false", ok);
        lss::test::CheckEq("Low UID output is zeroed", lo, 0u);
        lss::test::CheckEq("High UID output is zeroed", hi, 0u);
    });
}

const AccountRejectionCase kAccountRejectionCases[] = {
    {"wrong_vtable", "wrong vtable RVA", AccountRejectionKind::WrongVtable},
    {"null_session_ptr", "null session pointer", AccountRejectionKind::NullSessionPointer},
    {"null_record_ptr", "null record pointer", AccountRejectionKind::NullRecordPointer},
    {"nonzero_status", "non-zero account record status", AccountRejectionKind::NonZeroStatus},
    {"zero_uid", "all-zero UID", AccountRejectionKind::ZeroUid},
    {"sentinel_max_uid", "sentinel UINT_MAX UID", AccountRejectionKind::SentinelMaxUid},
    {"zero_image_base", "zero imageBase", AccountRejectionKind::ZeroImageBase},
    {"zero_manager_addr", "zero manager address", AccountRejectionKind::ZeroManagerAddress},
};

INSTANTIATE_TEST_SUITE_P(
    AccountRejectionShapes,
    NativeAccountUidRejectionSuite,
    ::testing::ValuesIn(kAccountRejectionCases),
    AccountRejectionParamName{});

} // namespace
