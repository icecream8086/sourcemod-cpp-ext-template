#pragma once

// Minimal hand-written test harness for the SDK-free ConVar port tests.
// Mirrors the CHECK/CHECK_EQ/CHECK_OK/CHECK_ERR style used by the ingress
// host tests; no gtest, engine SDK or shared library is required.

#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace convar_test
{

struct TestCase
{
    const char *name;
    void (*run)();
};

inline std::vector<TestCase> &Registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

inline int &Checks()
{
    static int value = 0;
    return value;
}

inline int &Failures()
{
    static int value = 0;
    return value;
}

struct Registrar
{
    Registrar(const char *name, void (*run)())
    {
        Registry().push_back(TestCase{name, run});
    }
};

inline void ReportFailure(const char *file, int line, const std::string &message)
{
    ++Failures();
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
}

inline int RunAll()
{
    for (const TestCase &test : Registry())
    {
        const int checks_before = Checks();
        const int failures_before = Failures();
        test.run();
        const int checks = Checks() - checks_before;
        const int failures = Failures() - failures_before;
        if (failures == 0)
        {
            std::cout << "[PASS] " << test.name << " (" << checks
                      << " checks)\n";
        }
        else
        {
            std::cout << "[FAIL] " << test.name << " (" << failures << '/'
                      << checks << " checks failed)\n";
        }
    }
    if (Failures() == 0)
    {
        std::cout << "all convar tests passed (" << Checks() << " checks)\n";
        return 0;
    }
    std::cerr << Failures() << " convar test check(s) failed\n";
    return 1;
}

} // namespace convar_test

#define CHECK(expr)                                                            \
    do                                                                         \
    {                                                                          \
        ++::convar_test::Checks();                                             \
        if (!(expr))                                                           \
        {                                                                      \
            ::convar_test::ReportFailure(__FILE__, __LINE__, #expr);           \
        }                                                                      \
    } while (false)

#define CHECK_EQ(actual, expected)                                             \
    do                                                                         \
    {                                                                          \
        ++::convar_test::Checks();                                             \
        const auto actual_value_ = (actual);                                   \
        const auto expected_value_ = (expected);                               \
        if (!(actual_value_ == expected_value_))                               \
        {                                                                      \
            ::convar_test::ReportFailure(                                      \
                __FILE__, __LINE__,                                            \
                std::string(#actual) + " == " + #expected);                    \
        }                                                                      \
    } while (false)

#define CHECK_OK(expr)                                                         \
    do                                                                         \
    {                                                                          \
        ++::convar_test::Checks();                                             \
        auto &&result_ = (expr);                                               \
        if (!result_)                                                          \
        {                                                                      \
            ::convar_test::ReportFailure(                                      \
                __FILE__, __LINE__,                                            \
                std::string(#expr) + " failed: " + result_.error().message);   \
        }                                                                      \
    } while (false)

#define CHECK_ERR(expr, expected_kind)                                         \
    do                                                                         \
    {                                                                          \
        ++::convar_test::Checks();                                             \
        auto &&result_ = (expr);                                               \
        if (result_)                                                           \
        {                                                                      \
            ::convar_test::ReportFailure(                                      \
                __FILE__, __LINE__,                                            \
                std::string(#expr) + " unexpectedly succeeded");               \
        }                                                                      \
        else if (result_.error().kind != (expected_kind))                      \
        {                                                                      \
            ::convar_test::ReportFailure(                                      \
                __FILE__, __LINE__,                                            \
                std::string(#expr) + " wrong error kind: " +                   \
                    result_.error().message);                                  \
        }                                                                      \
    } while (false)

#define CONVAR_TEST(name)                                                      \
    void name();                                                               \
    namespace                                                              \
    {                                                                          \
    const ::convar_test::Registrar name##_registrar(#name, &name);             \
    }                                                                          \
    void name()
