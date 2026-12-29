#pragma once

namespace template_ext::binding_fixture
{

// Returns the synthetic hook SDK version sum; see
// tests/test_hook_sdk_decouple.py for the stub archives.
[[nodiscard]] int HookSdkProbe() noexcept;

} // namespace template_ext::binding_fixture
