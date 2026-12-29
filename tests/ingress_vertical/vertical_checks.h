#pragma once

// Tiny plain-assert check harness shared by the EngineIngress vertical slice
// test executables (no gtest, no external dependencies; one TU per binary).

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

namespace vertical_test
{

inline int g_checks = 0;
inline int g_failures = 0;

inline void ReportFailure(const char *file, int line, const std::string &message)
{
    ++g_failures;
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
}

// Unwraps a test-observed optional without throwing: a missing value is a
// test failure and aborts the process deterministically (std::optional::value()
// would throw and could let an exception escape main).
template <typename T>
T RequireValue(const std::optional<T> &value, const char *what, const char *file, int line)
{
    if (!value.has_value())
    {
        ReportFailure(file, line, std::string("missing optional value: ") + what);
        std::abort();
    }
    return *value;
}

} // namespace vertical_test

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::vertical_test::g_checks;                                                                                   \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            ::vertical_test::ReportFailure(__FILE__, __LINE__, #expr);                                                 \
        }                                                                                                              \
    } while (false)

#define CHECK_EQ(actual, expected)                                                                                     \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::vertical_test::g_checks;                                                                                   \
        const auto &actual_value_ = (actual);                                                                          \
        const auto &expected_value_ = (expected);                                                                      \
        if (!(actual_value_ == expected_value_))                                                                       \
        {                                                                                                              \
            ::vertical_test::ReportFailure(__FILE__, __LINE__, std::string(#actual) + " == " + #expected);             \
        }                                                                                                              \
    } while (false)

#define CHECK_OK(expr)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::vertical_test::g_checks;                                                                                   \
        auto &&result_ = (expr);                                                                                       \
        if (!result_)                                                                                                  \
        {                                                                                                              \
            ::vertical_test::ReportFailure(__FILE__, __LINE__,                                                         \
                                           std::string(#expr) + " failed: " + result_.error().message);                \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR(expr, expected_kind)                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::vertical_test::g_checks;                                                                                   \
        auto &&result_ = (expr);                                                                                       \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ::vertical_test::ReportFailure(__FILE__, __LINE__, std::string(#expr) + " unexpectedly succeeded");       \
        }                                                                                                              \
        else if (result_.error().kind != (expected_kind))                                                              \
        {                                                                                                              \
            ::vertical_test::ReportFailure(__FILE__, __LINE__,                                                         \
                                           std::string(#expr) + " wrong error kind: " + result_.error().message);      \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR_MSG(expr, expected_kind, expected_message)                                                           \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::vertical_test::g_checks;                                                                                   \
        auto &&result_ = (expr);                                                                                       \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ::vertical_test::ReportFailure(__FILE__, __LINE__, std::string(#expr) + " unexpectedly succeeded");       \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            ++::vertical_test::g_checks;                                                                               \
            if (result_.error().kind != (expected_kind))                                                               \
            {                                                                                                          \
                ::vertical_test::ReportFailure(__FILE__, __LINE__, std::string(#expr) + " wrong error kind");         \
            }                                                                                                          \
            ++::vertical_test::g_checks;                                                                               \
            if (result_.error().message != (expected_message))                                                         \
            {                                                                                                          \
                ::vertical_test::ReportFailure(__FILE__, __LINE__,                                                     \
                                               std::string(#expr) + " wrong error message: [" +                       \
                                                   result_.error().message + "]");                                     \
            }                                                                                                          \
        }                                                                                                              \
    } while (false)

#define REQUIRE_VALUE(expr)                                                                                            \
    ::vertical_test::RequireValue((expr), #expr, __FILE__, __LINE__)

#define VERTICAL_MAIN_RESULT(name)                                                                                     \
    do                                                                                                                 \
    {                                                                                                                  \
        std::cout << name ": checks=" << ::vertical_test::g_checks << " failures=" << ::vertical_test::g_failures       \
                  << '\n';                                                                                             \
        if (::vertical_test::g_failures != 0)                                                                          \
        {                                                                                                              \
            std::cout << name ": FAIL\n";                                                                              \
            return 1;                                                                                                  \
        }                                                                                                              \
        std::cout << name ": PASS\n";                                                                                  \
        return 0;                                                                                                      \
    } while (false)
