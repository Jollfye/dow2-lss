#pragma once

#include "allure_test_helpers.h"

#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace lss { namespace test {

inline std::string TraceToJsonArray(const std::vector<std::string>& items) {
    std::ostringstream oss;
    oss << '[';
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            oss << ',';
        }
        oss << '"' << JsonEscape(items[i]) << '"';
    }
    oss << ']';
    return oss.str();
}

inline void CheckTrace(
    std::string_view label,
    const std::vector<std::string>& actual,
    std::initializer_list<const char*> expected) {
    std::vector<std::string> wanted;
    wanted.reserve(expected.size());
    for (const char* value : expected) {
        wanted.emplace_back(value ? value : "");
    }
    allure::step(label, [&]() {
        if (actual != wanted) {
            std::ostringstream oss;
            oss << "{\"actual\":" << TraceToJsonArray(actual)
                << ",\"expected\":" << TraceToJsonArray(wanted) << "}";
            AttachJson("Observed vs expected call trace", oss.str());
        }
        EXPECT_EQ(actual, wanted);
    });
}

} } // namespace lss::test
