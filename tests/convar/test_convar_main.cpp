// Entry point for the ConVar port host tests. The other tests/convar/*.cpp
// translation units register their CONVAR_TEST cases in the inline registry
// provided by convar_test_support.h.

#include "convar_test_support.h"

int main()
{
    return convar_test::RunAll();
}
