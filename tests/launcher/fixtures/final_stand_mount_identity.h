// Test-only input for the installer's borrowed Final Stand patch. No game files are required.
#ifndef LSS_PACKAGE_LIFECYCLE_FIXTURE
#error This authored mount identity is exclusively for the installer lifecycle test.
#endif

struct MountFileIdentity { unsigned bytes; const char* sha256; };
struct FinalStandDataFile { const wchar_t* path; MountFileIdentity identity; };
struct LocalScenario { const char* lobbyMapKey; const char* scenarioKey; };

// SHA-256 of the literal "fixture game identity\n" in package_lifecycle_test.cpp.
constexpr MountFileIdentity kGameExecutable = {
    22, "33CAF48D5D5370892529EBCB84CD6B6FA6F7EE045E825A588E0F9B2D49E33931"};
constexpr FinalStandDataFile kFinalStandDataFiles[] = {{L"finalstand.config", {}}};

// Only the upstream-input reader and the PE32 file check are used by this test.
constexpr MountFileIdentity kProfiler{}, kLastStandPatch{}, kOriginalDescriptor{},
    kDirectDescriptor{}, kDirectConfig{}, kAddonArchive{}, kLocalAddonArchive{};
constexpr FinalStandDataFile kLocalScenarioArchive{};
constexpr LocalScenario kLocalScenarios[] = {{nullptr, nullptr}};
