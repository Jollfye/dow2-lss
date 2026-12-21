#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "allure_test_helpers.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace lss { namespace test {

namespace {

std::vector<std::string>& MutableArgs() {
    static std::vector<std::string> args;
    return args;
}

std::vector<std::wstring>& MutableWideArgs() {
    static std::vector<std::wstring> args;
    return args;
}

std::vector<CliHandler>& MutableHandlers() {
    static std::vector<CliHandler> handlers;
    return handlers;
}

} // namespace

const std::vector<std::string>& ExtraArgs() {
    return MutableArgs();
}

const std::vector<std::wstring>& ExtraWideArgs() {
    return MutableWideArgs();
}

void RegisterCliHandler(CliHandler handler) {
    if (handler) {
        MutableHandlers().push_back(handler);
    }
}

} } // namespace lss::test

int main(int argc, char** argv) {
    auto& extras = const_cast<std::vector<std::string>&>(lss::test::ExtraArgs());
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.rfind("--gtest_", 0) == 0 || arg.rfind("--allure-results=", 0) == 0) {
            continue;
        }
        extras.emplace_back(arg);
    }

    int wideArgc = 0;
    if (LPWSTR* wideArgv = CommandLineToArgvW(GetCommandLineW(), &wideArgc)) {
        auto& wextras = const_cast<std::vector<std::wstring>&>(lss::test::ExtraWideArgs());
        for (int i = 1; i < wideArgc; ++i) {
            const std::wstring_view arg(wideArgv[i]);
            if (arg.rfind(L"--gtest_", 0) == 0 || arg.rfind(L"--allure-results=", 0) == 0) {
                continue;
            }
            wextras.emplace_back(arg);
        }
        LocalFree(wideArgv);
    }

    for (lss::test::CliHandler handler : lss::test::MutableHandlers()) {
        const int rc = handler(extras);
        if (rc >= 0) {
            return rc;
        }
    }

    for (const auto& entry : lss::test::Registry()) {
        entry.fn();
    }

    const int failures = lss::test::StandaloneFailureCount();
    if (failures > 0) {
        std::fprintf(stderr, "Standalone test failures: %d\n", failures);
        return 1;
    }
    return 0;
}
