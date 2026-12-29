#include "binding_fixture.h"

int main()
{
    // Synthetic stub versions are 23 (safetyhook) + 7 (Zydis).
    return template_ext::binding_fixture::HookSdkProbe() == 30 ? 0 : 1;
}
