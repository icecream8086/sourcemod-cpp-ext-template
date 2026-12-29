#pragma once

// Tiny plain-assert harness shared by the L4D2 reference tests (no gtest, no
// external dependencies; one executable per test translation unit).

#include <iostream>
#include <string>
#include <string_view>

namespace l4d2_test
{

inline int g_checks = 0;
inline int g_failures = 0;

inline void ReportFailure(const char* file, int line, const std::string& message)
{
    ++g_failures;
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
}

} // namespace l4d2_test

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::l4d2_test::g_checks;                                                                                       \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            ::l4d2_test::ReportFailure(__FILE__, __LINE__, #expr);                                                     \
        }                                                                                                              \
    } while (false)

#define CHECK_EQ(actual, expected)                                                                                     \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::l4d2_test::g_checks;                                                                                       \
        const auto& actual_value_ = (actual);                                                                          \
        const auto& expected_value_ = (expected);                                                                      \
        if (!(actual_value_ == expected_value_))                                                                       \
        {                                                                                                              \
            ::l4d2_test::ReportFailure(__FILE__, __LINE__, std::string(#actual) + " == " + #expected);                 \
        }                                                                                                              \
    } while (false)

#define CHECK_OK(expr)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::l4d2_test::g_checks;                                                                                       \
        auto&& result_ = (expr);                                                                                       \
        if (!result_)                                                                                                  \
        {                                                                                                              \
            ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                             \
                                       std::string(#expr) + " failed: " + result_.error().message);                    \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR(expr, expected_kind)                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::l4d2_test::g_checks;                                                                                       \
        auto&& result_ = (expr);                                                                                       \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                             \
                                       std::string(#expr) + " unexpectedly succeeded");                               \
        }                                                                                                              \
        else if (result_.error().kind != (expected_kind))                                                              \
        {                                                                                                              \
            ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                             \
                                       std::string(#expr) + " wrong error kind: " + result_.error().message);          \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR_MSG(expr, expected_kind, expected_message)                                                           \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::l4d2_test::g_checks;                                                                                       \
        auto&& result_ = (expr);                                                                                       \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                             \
                                       std::string(#expr) + " unexpectedly succeeded");                               \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            ++::l4d2_test::g_checks;                                                                                   \
            if (result_.error().kind != (expected_kind))                                                               \
            {                                                                                                          \
                ::l4d2_test::ReportFailure(__FILE__, __LINE__, std::string(#expr) + " wrong error kind");             \
            }                                                                                                          \
            ++::l4d2_test::g_checks;                                                                                   \
            if (result_.error().message != (expected_message))                                                         \
            {                                                                                                          \
                ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                         \
                                           std::string(#expr) + " wrong error message: [" +                            \
                                               result_.error().message + "]");                                         \
            }                                                                                                          \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR_CONTAINS(expr, expected_kind, needle)                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
        ++::l4d2_test::g_checks;                                                                                       \
        auto&& result_ = (expr);                                                                                       \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                             \
                                       std::string(#expr) + " unexpectedly succeeded");                               \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            ++::l4d2_test::g_checks;                                                                                   \
            if (result_.error().kind != (expected_kind))                                                               \
            {                                                                                                          \
                ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                         \
                                           std::string(#expr) + " wrong error kind: " + result_.error().message);      \
            }                                                                                                          \
            ++::l4d2_test::g_checks;                                                                                   \
            if (result_.error().message.find(needle) == std::string::npos)                                             \
            {                                                                                                          \
                ::l4d2_test::ReportFailure(__FILE__, __LINE__,                                                         \
                                           std::string(#expr) + " missing [" + needle + "] in [" +                      \
                                               result_.error().message + "]");                                         \
            }                                                                                                          \
        }                                                                                                              \
    } while (false)

#define L4D2_TEST_RESULT(name)                                                                                         \
    do                                                                                                                 \
    {                                                                                                                  \
        std::cout << name << ": checks=" << ::l4d2_test::g_checks << " failures=" << ::l4d2_test::g_failures << '\n';   \
        if (::l4d2_test::g_failures != 0)                                                                              \
        {                                                                                                              \
            std::cout << name << ": FAIL\n";                                                                           \
            return 1;                                                                                                  \
        }                                                                                                              \
        std::cout << name << ": PASS\n";                                                                               \
        return 0;                                                                                                      \
    } while (false)
