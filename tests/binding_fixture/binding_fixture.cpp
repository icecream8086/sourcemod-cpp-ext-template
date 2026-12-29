// Private "downstream binding" implementation compiled by the fixture.
// Only this translation unit sees the fake hook SDK headers through
// template_hook_sdk's SYSTEM INTERFACE include directory.
#include "binding_fixture.h"

#include <safetyhook.hpp>
#include <Zydis.h>

namespace template_ext::binding_fixture
{

int HookSdkProbe() noexcept
{
    return safetyhook::fixture_abi_version() + fixture_zydis_abi_version();
}

} // namespace template_ext::binding_fixture
