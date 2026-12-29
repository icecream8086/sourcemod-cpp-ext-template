#include "test_hot_support.h"

bool hot_test_public_header_self_check() noexcept;

int main()
{
    ++hot_test::CheckCount();
    if (!hot_test_public_header_self_check())
    {
        hot_test::Fail(__FILE__, __LINE__,
                       "public header self check failed");
    }
    return hot_test::RunAll();
}
