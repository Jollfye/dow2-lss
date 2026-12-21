#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "allure_test_helpers.h"

#include <allure-cpp.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lss { namespace test {

namespace {

std::vector<std::string>& MutableExtraArgs() {
    static std::vector<std::string> args;
    return args;
}

std::vector<std::wstring>& MutableExtraWideArgs() {
    static std::vector<std::wstring> args;
    return args;
}

std::vector<CliHandler>& MutableCliHandlers() {
    static std::vector<CliHandler> handlers;
    return handlers;
}

std::string DefaultResultsDir() {
    if (const char* envDir = std::getenv("LSS_ALLURE_RESULTS_DIR")) {
        if (*envDir) {
            return envDir;
        }
    }
#ifdef LSS_PUBLIC_ROOT
    return (std::filesystem::path(LSS_PUBLIC_ROOT) / "out" / "allure-results").string();
#else
    return (std::filesystem::current_path() / "out" / "allure-results").string();
#endif
}

void CaptureWideArgs() {
    int wideArgc = 0;
    LPWSTR* wideArgv = CommandLineToArgvW(GetCommandLineW(), &wideArgc);
    if (!wideArgv) {
        return;
    }
    auto& out = MutableExtraWideArgs();
    for (int i = 1; i < wideArgc; ++i) {
        const std::wstring_view arg(wideArgv[i]);
        if (arg.rfind(L"--gtest_", 0) == 0 || arg.rfind(L"--allure-results=", 0) == 0) {
            continue;
        }
        out.emplace_back(arg);
    }
    LocalFree(wideArgv);
}

} // namespace

const std::vector<std::string>& ExtraArgs() {
    return MutableExtraArgs();
}

const std::vector<std::wstring>& ExtraWideArgs() {
    return MutableExtraWideArgs();
}

void RegisterCliHandler(CliHandler handler) {
    if (handler) {
        MutableCliHandlers().push_back(handler);
    }
}

} } // namespace lss::test

int main(int argc, char** argv) {
    std::string resultsDir;
    constexpr std::string_view kResultsPrefix = "--allure-results=";

    std::vector<char*> gtestArgv;
    gtestArgv.reserve(static_cast<size_t>(argc));
    gtestArgv.push_back(argv[0]);

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.rfind(kResultsPrefix, 0) == 0) {
            resultsDir = std::string(arg.substr(kResultsPrefix.size()));
        } else {
            gtestArgv.push_back(argv[i]);
        }
    }

    int gtestArgc = static_cast<int>(gtestArgv.size());
    ::testing::InitGoogleTest(&gtestArgc, gtestArgv.data());

    auto& extras = const_cast<std::vector<std::string>&>(lss::test::ExtraArgs());
    for (int i = 1; i < gtestArgc; ++i) {
        extras.emplace_back(gtestArgv[i]);
    }
    lss::test::CaptureWideArgs();

    for (lss::test::CliHandler handler : lss::test::MutableCliHandlers()) {
        const int rc = handler(extras);
        if (rc >= 0) {
            return rc;
        }
    }

    if (resultsDir.empty()) {
        resultsDir = lss::test::DefaultResultsDir();
    }

    std::error_code ec;
    const std::filesystem::path normalized = std::filesystem::path(resultsDir).lexically_normal();
    std::filesystem::create_directories(normalized, ec);

    allure::adapters::googletest::AllureGTest allure(normalized.generic_string());
    return RUN_ALL_TESTS();
}
