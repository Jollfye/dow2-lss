#pragma once

#include <string>
#include <vector>

namespace lss { namespace test {

struct LuaRunResult {
    bool passed = false;
    std::string errorMessage;
};

LuaRunResult RunLuaSuiteFile(
    const std::string& relativeScriptPath,
    const std::vector<std::string>& scriptArgs = {});

LuaRunResult RunLuaSuiteCase(
    const std::string& relativeScriptPath,
    const std::string& caseId,
    const std::vector<std::string>& scriptArgs = {});

std::string ResolvePublicPath(const std::string& relativePath);

} } // namespace lss::test
