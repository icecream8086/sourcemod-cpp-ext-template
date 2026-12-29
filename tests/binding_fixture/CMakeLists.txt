# Test-only downstream binding consumer. Included by the root CMakeLists only
# when TEMPLATE_EXT_HOOK_SDK=ON, after template_hook_sdk has been validated and
# created. It intentionally links only template_hook_sdk: no template_binding,
# template_ext, or SourceMod SDK include/link dependencies are involved.
# Both targets are EXCLUDE_FROM_ALL; tests/test_hook_sdk_decouple.py builds and
# runs them with a synthetic SDK in a temporary directory.
add_library(template_binding_fixture STATIC EXCLUDE_FROM_ALL
    binding_fixture.cpp)
target_compile_features(template_binding_fixture PRIVATE cxx_std_20)
target_compile_definitions(template_binding_fixture PRIVATE
    TEMPLATE_EXT_HOOK_SDK=1)
target_link_libraries(template_binding_fixture PRIVATE template_hook_sdk)
template_warnings(template_binding_fixture)

# Tiny linked executable: resolves the fake SafetyHook/Zydis stub symbols and
# proves the static asset's archives are actually propagated and linked.
add_executable(template_binding_fixture_smoke EXCLUDE_FROM_ALL
    binding_fixture_smoke.cpp)
target_link_libraries(template_binding_fixture_smoke PRIVATE
    template_binding_fixture)
template_warnings(template_binding_fixture_smoke)
