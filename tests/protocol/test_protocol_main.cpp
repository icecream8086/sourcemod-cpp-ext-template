// Entry point for the template_protocol host tests. Every other
// tests/protocol/test_protocol_*.cpp registers its PROTOCOL_TEST cases in the
// inline registry provided by protocol_test_support.h.

#include "protocol_test_support.h"

int main()
{
    return protocol_test::RunAll();
}
