#pragma once

#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef LSS_USE_ALLURE
#include <allure-cpp.h>
#include <gtest/gtest.h>
#endif

namespace lss { namespace test {

using CliHandler = int (*)(const std::vector<std::string>& args);

const std::vector<std::string>& ExtraArgs();
const std::vector<std::wstring>& ExtraWideArgs();
void RegisterCliHandler(CliHandler handler);

inline std::string JsonEscape(std::string_view input) {
    std::ostringstream oss;
    for (unsigned char ch : input) {
        switch (ch) {
        case '"': oss << "\\\""; break;
        case '\\': oss << "\\\\"; break;
        case '\b': oss << "\\b"; break;
        case '\f': oss << "\\f"; break;
        case '\n': oss << "\\n"; break;
        case '\r': oss << "\\r"; break;
        case '\t': oss << "\\t"; break;
        default:
            if (ch < 0x20u) {
                char buf[7];
                buf[0] = '\\';
                buf[1] = 'u';
                buf[2] = '0';
                buf[3] = '0';
                static constexpr char kHex[] = "0123456789abcdef";
                buf[4] = kHex[(ch >> 4u) & 0x0Fu];
                buf[5] = kHex[ch & 0x0Fu];
                buf[6] = '\0';
                oss << buf;
            } else {
                oss << static_cast<char>(ch);
            }
            break;
        }
    }
    return oss.str();
}

inline bool IsJsonAsciiWhitespace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

inline std::string PrettyFormatJson(std::string_view input) {
    std::size_t start = 0;
    while (start < input.size() && IsJsonAsciiWhitespace(input[start])) {
        ++start;
    }
    std::size_t end = input.size();
    while (end > start && IsJsonAsciiWhitespace(input[end - 1])) {
        --end;
    }
    const std::string_view trimmed = input.substr(start, end - start);
    if (trimmed.empty() || (trimmed.front() != '{' && trimmed.front() != '[')) {
        return std::string(input);
    }

    std::string out;
    out.reserve(trimmed.size() + trimmed.size() / 2);

    bool inString = false;
    bool escaped = false;
    int depth = 0;

    for (std::size_t i = 0; i < trimmed.size(); ++i) {
        const char ch = trimmed[i];
        if (inString) {
            out.push_back(ch);
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                inString = false;
            }
            continue;
        }

        if (IsJsonAsciiWhitespace(ch)) {
            continue;
        }

        if (ch == '{' || ch == '[') {
            const char expectedCloser = (ch == '{') ? '}' : ']';
            std::size_t lookahead = i + 1;
            while (lookahead < trimmed.size() && IsJsonAsciiWhitespace(trimmed[lookahead])) {
                ++lookahead;
            }
            if (lookahead < trimmed.size() && trimmed[lookahead] == expectedCloser) {
                out.push_back(ch);
                out.push_back(expectedCloser);
                i = lookahead;
            } else {
                out.push_back(ch);
                out.push_back('\n');
                ++depth;
                out.append(static_cast<std::size_t>(depth) * 2, ' ');
            }
        } else if (ch == '}' || ch == ']') {
            if (depth <= 0) {
                return std::string(input);
            }
            --depth;
            out.push_back('\n');
            out.append(static_cast<std::size_t>(depth) * 2, ' ');
            out.push_back(ch);
        } else if (ch == ',') {
            out.append(",\n");
            out.append(static_cast<std::size_t>(depth) * 2, ' ');
        } else if (ch == ':') {
            out.append(": ");
        } else if (ch == '"') {
            inString = true;
            out.push_back('"');
        } else {
            out.push_back(ch);
        }
    }

    if (inString || depth != 0) {
        return std::string(input);
    }
    return out;
}

} } // namespace lss::test

#ifdef LSS_USE_ALLURE

namespace lss { namespace test {

inline void CheckTrue(std::string_view label, bool condition) {
    allure::step(label, [&]() {
        EXPECT_TRUE(condition);
    });
}

inline void CheckFalse(std::string_view label, bool condition) {
    allure::step(label, [&]() {
        EXPECT_FALSE(condition);
    });
}

template <typename A, typename B>
inline void CheckEq(std::string_view label, const A& actual, const B& expected) {
    allure::step(label, [&]() {
        EXPECT_EQ(actual, expected);
    });
}

template <typename A, typename B>
inline void CheckNe(std::string_view label, const A& actual, const B& unexpected) {
    allure::step(label, [&]() {
        EXPECT_NE(actual, unexpected);
    });
}

template <typename A, typename B>
inline void CheckGt(std::string_view label, const A& actual, const B& threshold) {
    allure::step(label, [&]() {
        EXPECT_GT(actual, threshold);
    });
}

template <typename A, typename B>
inline void CheckGe(std::string_view label, const A& actual, const B& threshold) {
    allure::step(label, [&]() {
        EXPECT_GE(actual, threshold);
    });
}

template <typename A, typename B>
inline void CheckLt(std::string_view label, const A& actual, const B& threshold) {
    allure::step(label, [&]() {
        EXPECT_LT(actual, threshold);
    });
}

template <typename A, typename B>
inline void CheckLe(std::string_view label, const A& actual, const B& threshold) {
    allure::step(label, [&]() {
        EXPECT_LE(actual, threshold);
    });
}

inline void AttachJson(std::string_view name, std::string_view jsonContent) {
    allure::attachJson(name, PrettyFormatJson(jsonContent));
}

inline void AttachText(std::string_view name, std::string_view content) {
    allure::attachText(name, content);
}

inline void CheckNear(std::string_view label, double actual, double expected, double absError) {
    allure::step(label, [&]() {
        EXPECT_NEAR(actual, expected, absError);
    });
}

} } // namespace lss::test

#else

// Fallback definitions used solely during native static-analysis builds
// (`LSS_ENABLE_NATIVE_LINT_CONTEXT=ON`), where third-party test packages are omitted.
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <type_traits>
#include <utility>

namespace allure {

class MetadataBuilder {
public:
    MetadataBuilder& name(std::string_view) { return *this; }
    MetadataBuilder& description(std::string_view) { return *this; }
    MetadataBuilder& descriptionHtml(std::string_view) { return *this; }
    MetadataBuilder& epic(std::string_view) { return *this; }
    MetadataBuilder& feature(std::string_view) { return *this; }
    MetadataBuilder& story(std::string_view) { return *this; }
    MetadataBuilder& severity(std::string_view) { return *this; }
    MetadataBuilder& owner(std::string_view) { return *this; }
    MetadataBuilder& tag(std::string_view) { return *this; }
    MetadataBuilder& label(std::string_view, std::string_view) { return *this; }
    MetadataBuilder& link(std::string_view, std::string_view, std::string_view = "custom") { return *this; }
    MetadataBuilder& parameter(std::string_view, std::string_view) { return *this; }
    MetadataBuilder& hiddenParameter(std::string_view, std::string_view) { return *this; }
    MetadataBuilder& maskedParameter(std::string_view, std::string_view) { return *this; }
};

inline MetadataBuilder suite() { return {}; }
inline MetadataBuilder test() { return {}; }

template <typename Func>
inline void step(std::string_view, Func&& func) {
    func();
}

inline void attachJson(std::string_view, std::string_view) {}
inline void attachText(std::string_view, std::string_view) {}

} // namespace allure

namespace lss { namespace test {

inline int& StandaloneFailureCount() {
    static int failures = 0;
    return failures;
}

class StandaloneTest {
public:
    virtual ~StandaloneTest() = default;
    static void SetUpTestSuite() {}
    static void TearDownTestSuite() {}
    virtual void SetUp() {}
    virtual void TearDown() {}
    virtual void TestBody() = 0;
};

struct StandaloneEntry {
    const char* suite;
    const char* name;
    void (*fn)();
};

inline std::vector<StandaloneEntry>& Registry() {
    static std::vector<StandaloneEntry> entries;
    return entries;
}

struct AssertStream {
    template <typename T>
    const AssertStream& operator<<(const T&) const noexcept {
        return *this;
    }
};

struct Voidify {
    void operator=(const AssertStream&) const noexcept {}
};

inline AssertStream CheckTrue(std::string_view label, bool condition) {
    if (!condition) {
        ++StandaloneFailureCount();
        std::fprintf(stderr, "FAIL %.*s\n", static_cast<int>(label.size()), label.data());
    }
    return {};
}

inline AssertStream CheckFalse(std::string_view label, bool condition) {
    return CheckTrue(label, !condition);
}

template <typename A, typename B>
inline AssertStream CheckEq(std::string_view label, const A& actual, const B& expected) {
    return CheckTrue(label, actual == expected);
}

template <typename A, typename B>
inline AssertStream CheckNe(std::string_view label, const A& actual, const B& unexpected) {
    return CheckTrue(label, actual != unexpected);
}

template <typename A, typename B>
inline AssertStream CheckGt(std::string_view label, const A& actual, const B& threshold) {
    return CheckTrue(label, actual > threshold);
}

template <typename A, typename B>
inline AssertStream CheckGe(std::string_view label, const A& actual, const B& threshold) {
    return CheckTrue(label, actual >= threshold);
}

template <typename A, typename B>
inline AssertStream CheckLt(std::string_view label, const A& actual, const B& threshold) {
    return CheckTrue(label, actual < threshold);
}

template <typename A, typename B>
inline AssertStream CheckLe(std::string_view label, const A& actual, const B& threshold) {
    return CheckTrue(label, actual <= threshold);
}

inline void AttachJson(std::string_view, std::string_view) {}
inline void AttachText(std::string_view, std::string_view) {}

inline AssertStream CheckNear(std::string_view label, double actual, double expected, double absError) {
    return CheckTrue(label, std::fabs(actual - expected) <= absError);
}

} } // namespace lss::test

namespace testing {
using Test = lss::test::StandaloneTest;

template <typename T>
struct TestParamInfo {
    T param;
    std::size_t index = 0;
};

struct PrintToStringParamName {
    template <typename T>
    std::string operator()(const TestParamInfo<T>& info) const {
        return std::to_string(info.index);
    }
};

template <typename T>
class TestWithParam : public lss::test::StandaloneTest {
public:
    using ParamType = T;

    static const T*& CurrentParamPtr() {
        static const T* ptr = nullptr;
        return ptr;
    }

    const T& GetParam() const {
        return *CurrentParamPtr();
    }
};

template <typename First, typename... Rest>
inline std::vector<std::decay_t<std::common_type_t<First, Rest...>>> Values(First&& first, Rest&&... rest) {
    return {std::forward<First>(first), std::forward<Rest>(rest)...};
}

template <typename Container>
inline auto ValuesIn(const Container& container) {
    using ValueType = std::decay_t<decltype(*std::begin(container))>;
    return std::vector<ValueType>(std::begin(container), std::end(container));
}

namespace internal {

template <typename FixtureClass>
struct ParamTestCase {
    const char* name;
    void (*run)();
};

template <typename FixtureClass>
inline std::vector<ParamTestCase<FixtureClass>>& ParamTestRegistry() {
    static std::vector<ParamTestCase<FixtureClass>> cases;
    return cases;
}

} // namespace internal

inline ::lss::test::AssertStream AddFailure(const char* what) {
    ++lss::test::StandaloneFailureCount();
    std::fprintf(stderr, "FAIL %s\n", what);
    return {};
}
} // namespace testing

#define EXPECT_TRUE(cond) ::lss::test::CheckTrue(#cond, static_cast<bool>(cond))
#define EXPECT_FALSE(cond) ::lss::test::CheckFalse(#cond, static_cast<bool>(cond))
#define EXPECT_EQ(a, b) ::lss::test::CheckEq(#a " == " #b, (a), (b))
#define EXPECT_NE(a, b) ::lss::test::CheckNe(#a " != " #b, (a), (b))
#define EXPECT_GT(a, b) ::lss::test::CheckGt(#a " > " #b, (a), (b))
#define EXPECT_GE(a, b) ::lss::test::CheckGe(#a " >= " #b, (a), (b))
#define EXPECT_LT(a, b) ::lss::test::CheckLt(#a " < " #b, (a), (b))
#define EXPECT_LE(a, b) ::lss::test::CheckLe(#a " <= " #b, (a), (b))
#define EXPECT_NEAR(a, b, err) ::lss::test::CheckNear(#a " ~= " #b, static_cast<double>(a), static_cast<double>(b), static_cast<double>(err))
#define EXPECT_STREQ(a, b) EXPECT_TRUE(std::strcmp((a), (b)) == 0)
#define EXPECT_STRNE(a, b) EXPECT_TRUE(std::strcmp((a), (b)) != 0)
#define ASSERT_TRUE(cond) if (static_cast<bool>(cond)) {} else return ::lss::test::Voidify() = ::testing::AddFailure(#cond)
#define ASSERT_FALSE(cond) if (!static_cast<bool>(cond)) {} else return ::lss::test::Voidify() = ::testing::AddFailure("!(" #cond ")")
#define ASSERT_EQ(a, b) ASSERT_TRUE((a) == (b))
#define ASSERT_NE(a, b) ASSERT_TRUE((a) != (b))
#define ASSERT_GT(a, b) ASSERT_TRUE((a) > (b))
#define ASSERT_GE(a, b) ASSERT_TRUE((a) >= (b))
#define ASSERT_LT(a, b) ASSERT_TRUE((a) < (b))
#define ASSERT_LE(a, b) ASSERT_TRUE((a) <= (b))
#define ASSERT_STREQ(a, b) ASSERT_TRUE(std::strcmp((a), (b)) == 0)
#define ASSERT_STRNE(a, b) ASSERT_TRUE(std::strcmp((a), (b)) != 0)
#define ADD_FAILURE() ::testing::AddFailure("ADD_FAILURE")
#define FAIL() return ::lss::test::Voidify() = ::testing::AddFailure("FAIL")
#define SUCCEED() ((void)0)

#define TEST_F(SuiteClass, TestName) \
    class SuiteClass##_##TestName : public SuiteClass { \
    public: \
        void TestBody() override; \
        static void RunCase() { \
            SuiteClass::SetUpTestSuite(); \
            SuiteClass##_##TestName inst; \
            inst.SetUp(); \
            inst.TestBody(); \
            inst.TearDown(); \
            SuiteClass::TearDownTestSuite(); \
        } \
    }; \
    static int SuiteClass##_##TestName##_Reg = ([]() { \
        ::lss::test::Registry().push_back({#SuiteClass, #TestName, &SuiteClass##_##TestName::RunCase}); \
        return 0; \
    })(); \
    void SuiteClass##_##TestName::TestBody()

#define TEST_P(FixtureClass, TestName) \
    class FixtureClass##_##TestName : public FixtureClass { \
    public: \
        void TestBody() override; \
        static void RunCase() { \
            FixtureClass::SetUpTestSuite(); \
            FixtureClass##_##TestName inst; \
            inst.SetUp(); \
            inst.TestBody(); \
            inst.TearDown(); \
            FixtureClass::TearDownTestSuite(); \
        } \
    }; \
    static int FixtureClass##_##TestName##_Reg = ([]() { \
        ::testing::internal::ParamTestRegistry<FixtureClass>().push_back( \
            {#TestName, &FixtureClass##_##TestName::RunCase}); \
        return 0; \
    })(); \
    void FixtureClass##_##TestName::TestBody()

#define INSTANTIATE_TEST_SUITE_P(Prefix, FixtureClass, ValuesExpr, ...) \
    static void Prefix##_##FixtureClass##_RunAll() { \
        const auto values = (ValuesExpr); \
        for (const auto& param : values) { \
            FixtureClass::CurrentParamPtr() = &param; \
            for (const auto& tc : ::testing::internal::ParamTestRegistry<FixtureClass>()) { \
                tc.run(); \
            } \
        } \
        FixtureClass::CurrentParamPtr() = nullptr; \
    } \
    static int Prefix##_##FixtureClass##_Reg = ([]() { \
        ::lss::test::Registry().push_back({#FixtureClass, #Prefix, &Prefix##_##FixtureClass##_RunAll}); \
        return 0; \
    })();

#define TEST(SuiteName, TestName) \
    static void SuiteName##_##TestName##_Run(); \
    static int SuiteName##_##TestName##_Reg = ([]() { \
        ::lss::test::Registry().push_back({#SuiteName, #TestName, &SuiteName##_##TestName##_Run}); \
        return 0; \
    })(); \
    static void SuiteName##_##TestName##_Run()

#endif
