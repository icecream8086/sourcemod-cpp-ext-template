#include "template_ext/lifetime.hpp"
#include "template_ext/scope_exit.h"

#include <cstdio>
#include <iostream>

namespace
{
int g_Failures = 0;

void Check(bool condition, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << what << '\n';
        ++g_Failures;
    }
}
} // namespace

int main()
{
    // Normal scope exit runs the cleanup.
    {
        int rolled_back = 0;
        {
            auto guard = template_ext::MakeScopeExit(
                [&rolled_back]() noexcept { ++rolled_back; });
            Check(rolled_back == 0, "cleanup does not run while armed");
        }
        Check(rolled_back == 1, "cleanup runs at scope exit");
    }

    // Release commits: cleanup must not run.
    {
        int rolled_back = 0;
        {
            auto guard = template_ext::MakeScopeExit(
                [&rolled_back]() noexcept { ++rolled_back; });
            guard.Release();
            guard.Release();
        }
        Check(rolled_back == 0, "released guard does not run");
    }

    // Stack unwinding still runs the rollback.
    {
        int rolled_back = 0;
        int caught_value = 0;
        try
        {
            auto guard = template_ext::MakeScopeExit(
                [&rolled_back]() noexcept { ++rolled_back; });
            (void)guard;
            throw 1;
        }
        catch (int value)
        {
            caught_value = value;
        }
        Check(caught_value == 1, "the exception reaches its handler");
        Check(rolled_back == 1, "rollback runs during exception unwind");
    }

    // Multiple guards run in reverse construction order (LIFO).
    {
        int first = 0;
        int second = 0;
        {
            auto a = template_ext::MakeScopeExit(
                [&]() noexcept { first = second * 10 + 1; });
            auto b = template_ext::MakeScopeExit(
                [&]() noexcept { second = 2; });
            (void)a;
            (void)b;
        }
        Check(first == 21 && second == 2, "guards run in LIFO order");
    }

    // The old include path still provides the contract-level macros.
    int lifetime_marker = 0;
#if defined(STRICT_LIFETIMEBOUND) && defined(STRICT_LIFETIME_CAPTURE_BY_THIS) && \
    defined(STRICT_NOESCAPE) && defined(STRICT_NONBLOCKING) && \
    defined(STRICT_NONALLOCATING)
    lifetime_marker = 1;
#endif
    Check(lifetime_marker == 1, "lifetime macro header is available");

    if (g_Failures != 0)
    {
        std::printf("%d failure(s)\n", g_Failures);
        return 1;
    }
    std::printf("scope exit tests passed\n");
    return 0;
}
