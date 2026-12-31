cmake_minimum_required(VERSION 3.25)

# Strict mode is the standard build: require clang++-strict (Clang 23). An
# explicit -DCMAKE_TOOLCHAIN_FILE or -DCMAKE_CXX_COMPILER still opts out, but
# the default never silently falls back to a weaker compiler.
if(NOT CMAKE_TOOLCHAIN_FILE AND NOT CMAKE_CXX_COMPILER)
    find_program(TEMPLATE_DEFAULT_STRICT_CXX NAMES clang++-strict)
    if(TEMPLATE_DEFAULT_STRICT_CXX)
        set(CMAKE_TOOLCHAIN_FILE
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/toolchains/clang-strict.cmake"
            CACHE FILEPATH "Default L4D2 strict toolchain" FORCE)
    else()
        message(FATAL_ERROR
            "clang++-strict (Clang 23) is required: strict mode is the standard build.\n"
            "Install scripts/clang-strict.sh as clang++-strict in PATH, or use the "
            "standard image:\n"
            "  bash scripts/build-dev-image.sh && bash scripts/dev-shell.sh\n"
            "To opt out explicitly (not recommended; no lifetime/bounds checks), pass "
            "-DCMAKE_CXX_COMPILER=... or -DCMAKE_TOOLCHAIN_FILE=...")
    endif()
endif()

project(sourcemod_cpp_ext_template LANGUAGES CXX)

# Static-analysis gates read the Ninja compile database. Presets already set
# this to ON; keep direct `cmake -S . -B ...` configurations equally
# analyzable without overriding an explicit user OFF.
if(NOT DEFINED CMAKE_EXPORT_COMPILE_COMMANDS
   OR "${CMAKE_EXPORT_COMPILE_COMMANDS}" STREQUAL "")
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
        "Export compile_commands.json for static analysis" FORCE)
endif()

# The template's selling point is Clang's safety analysis. Make it explicit
# when the selected compiler does not carry the strict wrapper, instead of
# silently producing a weaker build.
if(NOT CMAKE_CXX_COMPILER MATCHES "clang\\+\\+-strict")
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(STATUS
            "Windows host-only strict profile: clang-cl ${CMAKE_CXX_COMPILER_VERSION}")
    else()
        message(WARNING
            "Strict profile is NOT active: compiler is '${CMAKE_CXX_COMPILER}'. "
            "Use clang++-strict (Clang 23) for -Wlifetime-safety and "
            "-Wunsafe-buffer-usage; see docs/TOOLCHAIN-MATRIX.md.")
    endif()
endif()

# GCC can still compile the template, but without the Clang 23 safety checks.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(WARNING
        "GCC is not the supported compiler for this template. The L4D2 strict "
        "profile (Clang 23 -Wlifetime-safety and -Wunsafe-buffer-usage) is only "
        "active with clang++-strict; GCC builds are best-effort and do not "
        "provide the same safety guarantees.")
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(CTest)
include(cmake/TemplateOptions.cmake)
include(cmake/TemplateCompiler.cmake)
include(cmake/TemplatePlatform.cmake)
include(cmake/TemplateHardening.cmake)
include(cmake/TemplateChecks.cmake)
template_initialize_hardening()

# Optional upper interaction/ MVC layer: an example skeleton, not a
# production library. Default OFF; no production target links it and
# template_runtime/template_ext never see it unless a downstream consumer opts
# in explicitly. The test target compiles interaction/example directly, so no
# interaction library target exists.
option(TEMPLATE_BUILD_INTERACTION
    "Build the opt-in interaction-layer example test (default OFF; no production target)"
    OFF)

# ---------------------------------------------------------------- host code
find_package(Threads REQUIRED)

# Stable cross-module vocabulary: Result/Error, keys and ports. This target
# stays dependency-free (header-only plus tl::expected) and never links an
# adapter, the runtime aggregate or the SourceMod extension.
add_library(template_contracts INTERFACE)
target_include_directories(template_contracts INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(template_contracts SYSTEM INTERFACE
    third_party/tl_expected/include)
target_compile_features(template_contracts INTERFACE cxx_std_20)

# Kernel/domain: ISA primitives and dispatch. It depends only on contracts and
# must never include spdlog, SourceMod SDK headers or platform adapters.
add_library(template_base STATIC
    src/dispatch.cpp
    src/base/isa/distance_scalar.cpp
    src/isa/avx2/distance_avx2.cpp)
target_link_libraries(template_base PUBLIC template_contracts)
set_target_properties(template_base PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
template_bounds_enforced(
    src/dispatch.cpp
    src/base/isa/distance_scalar.cpp
    src/isa/avx2/distance_avx2.cpp)
template_warnings(template_base)

# Platform adapters: bounded executor and filesystem clock. Business modules
# depend on the ports (executor.h/clock.h), not on these targets.
add_library(template_platform STATIC src/platform/worker_pool.cpp)
target_link_libraries(template_platform PUBLIC
    template_contracts Threads::Threads)
set_target_properties(template_platform PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
template_bounds_enforced(src/platform/worker_pool.cpp)
template_warnings(template_platform)

# Reusable asynchronous file logger, one EventSink adapter. It is a separate
# target so an extension that does not log does not pull in
# std::thread/spdlog/ABI requirements.
add_library(template_async_log STATIC src/platform/async_log.cpp)
target_include_directories(template_async_log SYSTEM PRIVATE
    third_party/spdlog/include)
target_link_libraries(template_async_log PUBLIC
    template_contracts Threads::Threads)
set_target_properties(template_async_log PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
template_bounds_enforced(src/platform/async_log.cpp)
template_warnings(template_async_log)

# Test/extension aggregate: kernel modules plus the selected adapters. Domain
# targets never link this aggregate; only tests and the composition root do.
add_library(template_runtime INTERFACE)
target_link_libraries(template_runtime INTERFACE
    template_base
    template_platform)

# SDK-free hot-path protocol kernel: strong IDs, session/resource generations,
# handles/epoch, ticketed completions and commit gates. It only depends on the
# standard library and template_contracts (Result/Error); no SDK, hook, worker
# pool or logger dependency is allowed here.
add_library(template_protocol STATIC src/runtime/protocol/protocol.cpp)
target_link_libraries(template_protocol PUBLIC template_contracts)
set_target_properties(template_protocol PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
template_bounds_enforced(src/runtime/protocol/protocol.cpp)
template_warnings(template_protocol)

# SDK-free ingress runtime: capability checks, install transactions, hook
# tokens and safe-point dispatch. Providers live behind a private seam; it
# does not include SourceMod/engine/hook headers or create runtime .so files.
add_library(template_ingress STATIC src/runtime/ingress/ingress_runtime.cpp)
target_link_libraries(template_ingress PUBLIC template_contracts)
target_include_directories(template_ingress PRIVATE
    src/runtime)
set_target_properties(template_ingress PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
template_bounds_enforced(src/runtime/ingress/ingress_runtime.cpp)
template_warnings(template_ingress)

# SDK-free core of the zero-hook SourceMod host-callback provider. The
# SourceMod SDK adapter is compiled only into the optional template_binding
# target; the provider core itself stays testable on any host.
add_library(template_ingress_host STATIC
    src/binding/ingress/host_callback_provider.cpp)
target_link_libraries(template_ingress_host PUBLIC template_ingress)
target_include_directories(template_ingress_host PRIVATE
    src src/runtime)
set_target_properties(template_ingress_host PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
template_bounds_enforced(src/binding/ingress/host_callback_provider.cpp)
template_warnings(template_ingress_host)

# SDK-free fixed-column hot world (C++20; six columns, fixed
# command buffers, per-tick arena, tick-bucket timer pool and observer table).
# It links only template_contracts + template_protocol and is never linked
# into template_runtime/template_ext/template_binding/template_l4d2_reference.
add_library(template_hot STATIC
    src/hot/world_hot.cpp
    src/hot/tick_pipeline.cpp
    src/hot/command_buffer.cpp
    src/hot/timer_wheel.cpp
    src/hot/cold/world_hot_create.cpp
    src/hot/cold/hot_error_format.cpp)
target_link_libraries(template_hot PUBLIC template_contracts template_protocol)
target_include_directories(template_hot PRIVATE src/hot)
set_target_properties(template_hot PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
template_bounds_enforced(
    src/hot/world_hot.cpp
    src/hot/tick_pipeline.cpp
    src/hot/command_buffer.cpp
    src/hot/timer_wheel.cpp
    src/hot/cold/world_hot_create.cpp
    src/hot/cold/hot_error_format.cpp)
template_warnings(template_hot)

if(TEMPLATE_DISABLE_AVX2)
    target_compile_definitions(template_base PRIVATE TEMPLATE_DISABLE_AVX2=1)
endif()

if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    # Architecture tests are source-tree gates: target graph, include
    # direction and composition-root-only calls. The self-test proves a
    # broken rule cannot silently pass. CI runs ctest, so both are blocking.
    add_test(NAME template_module_boundaries
        COMMAND Python3::Interpreter
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_module_boundaries.py)
    add_test(NAME template_architecture_self_test
        COMMAND Python3::Interpreter
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_module_boundaries.py
                --self-test)
    add_test(NAME third_party_manifest
        COMMAND Python3::Interpreter
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_third_party.py)
    # Hook SDK decoupling gate: child configure/build runs use a throwaway
    # fake SDK in the system temp directory, not this build tree.
    add_test(NAME hook_sdk_decouple
        COMMAND Python3::Interpreter
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_hook_sdk_decouple.py)
    set_tests_properties(hook_sdk_decouple PROPERTIES SKIP_RETURN_CODE 77)

    # Test-only dependency: GoogleTest/gMock are vendored so offline and
    # `--network none` builds work, and they are never linked into the
    # extension or shipped. gtest 1.12 predates the strict profile, so its own
    # targets keep warnings non-fatal; our test TU still gets -Werror.
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK ON CACHE BOOL "" FORCE)
    add_subdirectory(third_party/googletest EXCLUDE_FROM_ALL)
    foreach(_gtest_target gtest gtest_main gmock gmock_main)
        if(TARGET ${_gtest_target})
            # Test-only third-party code must match the selected architecture,
            # but keeps its own warning profile.
            template_apply_arch_options(${_gtest_target})
            target_compile_options(${_gtest_target} PRIVATE -Wno-error)
        endif()
    endforeach()

    add_executable(template_tests tests/test_distance.cpp)
    target_link_libraries(template_tests PRIVATE template_base)
    template_bounds_enforced(tests/test_distance.cpp)
    template_warnings(template_tests)
    add_test(NAME distance COMMAND template_tests)

    add_executable(smoke_dispatch tests/smoke_dispatch.cpp)
    target_link_libraries(smoke_dispatch PRIVATE template_base)
    template_bounds_enforced(tests/smoke_dispatch.cpp)
    template_warnings(smoke_dispatch)
    add_test(NAME smoke_dispatch COMMAND smoke_dispatch)
    set_tests_properties(smoke_dispatch PROPERTIES LABELS "smoke;isa")

    add_executable(template_path_tests tests/test_paths.cpp)
    target_link_libraries(template_path_tests PRIVATE template_base)
    template_bounds_enforced(tests/test_paths.cpp)
    template_warnings(template_path_tests)
    add_test(NAME template_paths COMMAND template_path_tests)

    add_executable(smoke_edge tests/smoke_edge.cpp)
    target_link_libraries(smoke_edge PRIVATE template_base)
    template_bounds_enforced(tests/smoke_edge.cpp)
    template_warnings(smoke_edge)
    add_test(NAME smoke_edge COMMAND smoke_edge)
    set_tests_properties(smoke_edge PROPERTIES LABELS "smoke;isa")

    add_executable(third_party_tests tests/test_third_party.cpp)
    target_include_directories(third_party_tests SYSTEM PRIVATE
        third_party/readerwriterqueue
        third_party/spscqueue
        third_party/tinyfsm
        third_party/spdlog/include)
    target_compile_features(third_party_tests PRIVATE cxx_std_20)
    target_link_libraries(third_party_tests PRIVATE Threads::Threads)
    # This TU exists to compile vendored headers; their buffers are not ours.
    template_warnings(third_party_tests)
    add_test(NAME third_party COMMAND third_party_tests)

    add_executable(async_log_tests tests/test_async_log.cpp)
    target_link_libraries(async_log_tests PRIVATE template_async_log)
    template_bounds_enforced(tests/test_async_log.cpp)
    template_warnings(async_log_tests)
    add_test(NAME async_log COMMAND async_log_tests)

    add_executable(log_sink_core_tests tests/logging/test_log_sink_core.cpp)
    target_link_libraries(log_sink_core_tests PRIVATE template_contracts)
    template_bounds_enforced(tests/logging/test_log_sink_core.cpp)
    template_warnings(log_sink_core_tests)
    add_test(NAME log_sink_core COMMAND log_sink_core_tests)

    add_executable(composite_sink_tests tests/logging/test_composite_sink.cpp)
    target_link_libraries(composite_sink_tests PRIVATE template_contracts)
    template_bounds_enforced(tests/logging/test_composite_sink.cpp)
    template_warnings(composite_sink_tests)
    add_test(NAME composite_sink COMMAND composite_sink_tests)

    # Compiles the real binding translation unit against the fake SDK, so no
    # SourceMod/HL2SDK installation is needed.
    add_executable(sourcemod_log_sink_host_tests
        tests/logging/test_sourcemod_log_sink_host.cpp)
    target_link_libraries(sourcemod_log_sink_host_tests PRIVATE
        template_contracts Threads::Threads)
    target_include_directories(sourcemod_log_sink_host_tests PRIVATE
        include src/binding)
    target_include_directories(sourcemod_log_sink_host_tests SYSTEM PRIVATE
        tests/logging/fake_sdk)
    template_bounds_enforced(tests/logging/test_sourcemod_log_sink_host.cpp)
    template_warnings(sourcemod_log_sink_host_tests)
    add_test(NAME sourcemod_log_sink_host
        COMMAND sourcemod_log_sink_host_tests)

    add_executable(convar_tests
        tests/convar/test_convar_main.cpp
        tests/convar/test_convar_port.cpp
        tests/convar/test_convar_lease.cpp)
    target_link_libraries(convar_tests PRIVATE template_contracts)
    target_include_directories(convar_tests PRIVATE tests/convar)
    template_bounds_enforced(
        tests/convar/test_convar_main.cpp
        tests/convar/test_convar_port.cpp
        tests/convar/test_convar_lease.cpp)
    template_warnings(convar_tests)
    add_test(NAME convar_port COMMAND convar_tests)

    # Real SourceModConVarBinding lazy-init/retry state machine compiled
    # against a minimal fake classic Source 1 ICvar/ConVar SDK on the host.
    add_executable(convar_binding_host_tests
        tests/convar/test_convar_binding_lazy.cpp)
    target_link_libraries(convar_binding_host_tests PRIVATE
        template_contracts Threads::Threads)
    target_include_directories(convar_binding_host_tests PRIVATE
        tests/convar tests/convar/fake_sdk src/binding)
    target_compile_definitions(convar_binding_host_tests PRIVATE
        TEMPLATE_EXT_GAME_L4D2=1)
    template_bounds_enforced(tests/convar/test_convar_binding_lazy.cpp)
    template_warnings(convar_binding_host_tests)
    add_test(NAME convar_binding_host COMMAND convar_binding_host_tests)

    add_executable(contract_tests tests/test_contracts.cpp)
    target_link_libraries(contract_tests PRIVATE template_contracts)
    template_bounds_enforced(tests/test_contracts.cpp)
    template_warnings(contract_tests)
    add_test(NAME contracts COMMAND contract_tests)

    add_executable(worker_pool_tests tests/test_worker_pool.cpp)
    target_link_libraries(worker_pool_tests PRIVATE template_platform)
    template_bounds_enforced(tests/test_worker_pool.cpp)
    template_warnings(worker_pool_tests)
    add_test(NAME worker_pool COMMAND worker_pool_tests)

    # Strong types: compile-time layout / no-default-state
    # contracts plus StrongId, BuildId, PathType and protocol-view runtime
    # boundaries. Header-only value types; no new production target.
    add_executable(strong_type_tests tests/test_strong_types.cpp)
    target_link_libraries(strong_type_tests PRIVATE
        template_ingress template_protocol)
    template_bounds_enforced(tests/test_strong_types.cpp)
    template_warnings(strong_type_tests)
    add_test(NAME strong_types COMMAND strong_type_tests)

    add_executable(scope_exit_tests tests/test_scope_exit.cpp)
    target_link_libraries(scope_exit_tests PRIVATE template_contracts)
    template_bounds_enforced(tests/test_scope_exit.cpp)
    template_warnings(scope_exit_tests)
    add_test(NAME scope_exit COMMAND scope_exit_tests)

    # Thin-shell session gate / observers / leases plus the SDK-free
    # SourceMod plugin bridge core.
    add_executable(shell_session_tests
        tests/shell_session/test_shell_session.cpp
        tests/support/alloc_counter.cpp)
    target_link_libraries(shell_session_tests PRIVATE template_contracts)
    target_include_directories(shell_session_tests PRIVATE
        src/binding tests/support)
    template_bounds_enforced(
        tests/shell_session/test_shell_session.cpp
        tests/support/alloc_counter.cpp)
    template_warnings(shell_session_tests)
    add_test(NAME shell_session COMMAND shell_session_tests)

    # Hot-path protocol kernel tests: header-only template exercised by six
    # TUs covering session/resources, handles/epoch, jobs/tickets, commit
    # gates and formal-model defect regressions.
    add_executable(protocol_kernel_tests
        tests/protocol/test_protocol_main.cpp
        tests/protocol/test_protocol_session.cpp
        tests/protocol/test_protocol_handles.cpp
        tests/protocol/test_protocol_jobs.cpp
        tests/protocol/test_protocol_commit.cpp
        tests/protocol/test_protocol_defects.cpp
        tests/support/alloc_counter.cpp)
    target_link_libraries(protocol_kernel_tests PRIVATE template_protocol)
    target_include_directories(protocol_kernel_tests PRIVATE
        tests/protocol tests/support)
    template_bounds_enforced(
        tests/protocol/test_protocol_main.cpp
        tests/protocol/test_protocol_session.cpp
        tests/protocol/test_protocol_handles.cpp
        tests/protocol/test_protocol_jobs.cpp
        tests/protocol/test_protocol_commit.cpp
        tests/protocol/test_protocol_defects.cpp
        tests/support/alloc_counter.cpp)
    template_warnings(protocol_kernel_tests)
    add_test(NAME protocol_kernel COMMAND protocol_kernel_tests)

    # Hot world: fixed-column SoA, command double buffer, tick
    # pipeline, timers/arena/observers and S1/S2 scenarios. template_ingress is
    # linked only into this test target for the ingress dispatch integration;
    # template_hot itself never depends on ingress.
    add_executable(template_hot_tests
        tests/hot/test_hot_main.cpp
        tests/hot/test_hot_public_header.cpp
        tests/hot/test_hot_create_layout.cpp
        tests/hot/test_hot_tick.cpp
        tests/hot/test_hot_timers.cpp
        tests/hot/test_hot_scenarios.cpp
        tests/support/alloc_counter.cpp)
    target_link_libraries(template_hot_tests PRIVATE
        template_hot template_protocol template_ingress)
    target_include_directories(template_hot_tests PRIVATE
        tests/hot tests/support src/runtime tests/ingress)
    template_bounds_enforced(
        tests/hot/test_hot_main.cpp
        tests/hot/test_hot_public_header.cpp
        tests/hot/test_hot_create_layout.cpp
        tests/hot/test_hot_tick.cpp
        tests/hot/test_hot_timers.cpp
        tests/hot/test_hot_scenarios.cpp
        tests/support/alloc_counter.cpp)
    template_warnings(template_hot_tests)
    add_test(NAME hot_world COMMAND template_hot_tests)

    # SDK-free ingress runtime with Synthetic/Fake provider coverage.
    add_executable(ingress_runtime_tests
        tests/ingress/test_ingress_runtime.cpp)
    target_link_libraries(ingress_runtime_tests PRIVATE template_ingress)
    target_include_directories(ingress_runtime_tests PRIVATE
        src/runtime tests/ingress)
    template_bounds_enforced(tests/ingress/test_ingress_runtime.cpp)
    template_warnings(ingress_runtime_tests)
    add_test(NAME ingress_runtime COMMAND ingress_runtime_tests)

    # Public ingress header must compile without the private provider seam.
    add_executable(ingress_public_header_tests
        tests/ingress/test_public_header.cpp)
    target_link_libraries(ingress_public_header_tests PRIVATE template_ingress)
    template_bounds_enforced(tests/ingress/test_public_header.cpp)
    template_warnings(ingress_public_header_tests)
    add_test(NAME ingress_public_header COMMAND ingress_public_header_tests)

    # Zero-hook host callback provider core (fake host port, no SourceMod SDK).
    add_executable(host_callback_provider_tests
        tests/ingress_host/test_host_callback_provider.cpp)
    target_link_libraries(host_callback_provider_tests PRIVATE template_ingress_host)
    target_include_directories(host_callback_provider_tests PRIVATE
        src src/runtime tests/ingress tests/ingress_host)
    template_bounds_enforced(tests/ingress_host/test_host_callback_provider.cpp)
    template_warnings(host_callback_provider_tests)
    add_test(NAME ingress_host_provider COMMAND host_callback_provider_tests)

    # SDK-free portion of the EngineIngress vertical slice: real
    # protocol kernel + real IngressRuntime + real HostCallbackProvider with
    # the SDK-free fake host port. Always built with the host tests; hook-sdk
    # builds additionally register the full slice with the real typed inline
    # SafetyHookProvider below (ingress_vertical_slice).
    add_executable(ingress_vertical_host_tests
        tests/ingress_vertical/test_vertical_host_part.cpp)
    target_link_libraries(ingress_vertical_host_tests PRIVATE
        template_ingress_host template_protocol template_ingress)
    target_include_directories(ingress_vertical_host_tests PRIVATE
        include src src/runtime tests/ingress_host tests/ingress_vertical)
    template_bounds_enforced(
        tests/ingress_vertical/test_vertical_host_part.cpp)
    template_warnings(ingress_vertical_host_tests)
    add_test(NAME ingress_vertical_host COMMAND ingress_vertical_host_tests)

    # The build-id helper parses ELF notes and is Linux-only.
    if(UNIX AND NOT APPLE)
        add_executable(build_info_tests tests/test_build_info.cpp)
        target_include_directories(build_info_tests PRIVATE src/binding)
        target_compile_features(build_info_tests PRIVATE cxx_std_20)
        template_bounds_enforced(tests/test_build_info.cpp)
        template_warnings(build_info_tests)
        add_test(NAME build_info COMMAND build_info_tests)
    endif()

    add_executable(template_gtest_smoke tests/test_gtest_smoke.cpp)
    target_link_libraries(template_gtest_smoke PRIVATE
        template_base GTest::gmock_main)
    target_include_directories(template_gtest_smoke SYSTEM PRIVATE
        third_party/googletest/googletest/include
        third_party/googletest/googlemock/include)
    template_bounds_enforced(tests/test_gtest_smoke.cpp)
    template_warnings(template_gtest_smoke)
    add_test(NAME gtest_smoke COMMAND template_gtest_smoke)
    set_tests_properties(gtest_smoke PROPERTIES LABELS "smoke;gtest")

    if(UNIX AND NOT APPLE)
        add_custom_target(check_isa
            COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/audit_isa.sh
                    $<TARGET_FILE:template_tests>
            DEPENDS template_tests
            COMMENT "Auditing baseline functions for ISA instructions")
    endif()
endif()

# Optional interaction-layer example: tests/interaction compiles the
# header-only MVC skeleton plus interaction/example/*.cpp directly into a
# test-only executable. There is deliberately no production STATIC target and
# no link edge from template_ext/template_runtime/binding.
if(BUILD_TESTING AND TEMPLATE_BUILD_INTERACTION)
    add_executable(template_interaction_tests
        tests/interaction/test_interaction_example.cpp
        interaction/example/status_example.cpp)
    target_include_directories(template_interaction_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(template_interaction_tests PRIVATE template_contracts)
    template_bounds_enforced(
        tests/interaction/test_interaction_example.cpp
        interaction/example/status_example.cpp)
    template_warnings(template_interaction_tests)
    add_test(NAME interaction_example COMMAND template_interaction_tests)
endif()

if(TEMPLATE_BUILD_BENCH)
    add_executable(template_bench bench/bench_distance.cpp)
    target_include_directories(template_bench PRIVATE third_party/nanobench)
    target_link_libraries(template_bench PRIVATE template_base)
    # nanobench is vendored; a benchmark must build even when a new warning
    # fires inside the harness.
    template_warnings(template_bench)
    target_compile_options(template_bench PRIVATE -Wno-error)
endif()

# Hot-path benchmark harness (test/bench-only; default OFF).
# It is not linked into template_runtime/template_ext/template_binding or any
# release package; default host builds and the default CTest set are
# unchanged. Out-of-tree builds are recommended; build output should not be
# written into the repository.
if(TEMPLATE_BUILD_HOT_BENCH)
    add_executable(template_hot_bench
        bench/hot/bench_hot_main.cpp
        bench/hot/hot_bench_stats.cpp
        bench/hot/layout_manifest.cpp
        bench/hot/workloads_ingress.cpp
        bench/hot/workloads_protocol.cpp
        bench/hot/workloads_tick_world.cpp
        tests/support/alloc_counter.cpp)
    target_include_directories(template_hot_bench SYSTEM PRIVATE
        third_party/nanobench)
    target_include_directories(template_hot_bench PRIVATE
        bench/hot
        tests/support
        src/runtime
        tests/ingress)
    target_link_libraries(template_hot_bench PRIVATE
        template_hot
        template_protocol
        template_ingress
        template_contracts)
    template_bounds_enforced(
        bench/hot/bench_hot_main.cpp
        bench/hot/hot_bench_stats.cpp
        bench/hot/layout_manifest.cpp
        bench/hot/workloads_ingress.cpp
        bench/hot/workloads_protocol.cpp
        bench/hot/workloads_tick_world.cpp
        tests/support/alloc_counter.cpp)
    template_warnings(template_hot_bench)
    # Vendored nanobench is included by the harness TU; keep the bench target
    # buildable even if a new warning fires in the vendored header.
    target_compile_options(template_hot_bench PRIVATE -Wno-error)
    if(BUILD_TESTING)
        # Generator expression: the optional bench target is deliberately not
        # part of the always-on _template_test_targets list in TemplateChecks
        # (it only exists when TEMPLATE_BUILD_HOT_BENCH=ON), so the static
        # gate enumerator must not treat it as an unconditional test target.
        add_test(NAME hot_bench_smoke COMMAND $<TARGET_FILE:template_hot_bench> --smoke)
    endif()
endif()

# --------------------------------------------------------- formal verification
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    execute_process(
        COMMAND ${Python3_EXECUTABLE} -c "import z3"
        RESULT_VARIABLE _template_z3_available
        OUTPUT_QUIET ERROR_QUIET)
    if(_template_z3_available EQUAL 0)
        add_custom_target(verify
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_dispatch.py
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_completeness.py
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_distance.py
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_sort.py
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            COMMENT "Running Z3 formal checks (requires z3-solver)")
    else()
        message(STATUS "Python3 found but z3-solver is missing; verify target disabled")
    endif()
endif()

# ------------------------------------------------ optional hook SDK asset
# Prebuilt SafetyHook + Zydis wheel layer. This is an independent static asset
# target, not a sub-component of template_binding: downstream custom
# binding/ingress providers may link template_hook_sdk explicitly with
# TEMPLATE_EXT_ENGINE_BINDING=OFF and even TEMPLATE_BUILD_EXTENSION=OFF.
# Only explicit consumers receive the headers/archives; nothing is added via
# global include_directories() and no extra runtime .so is introduced.
if(TEMPLATE_EXT_HOOK_SDK)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR
            "TEMPLATE_EXT_HOOK_SDK is supported only on Linux: the prebuilt "
            "SafetyHook/Zydis archives are ELF static libraries under "
            "lib/linux32 and lib/linux64.")
    endif()
    set(_template_hook_arch "64")
    if(TEMPLATE_ARCH STREQUAL "32" OR
       (TEMPLATE_ARCH STREQUAL "native" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8))
        set(_template_hook_arch "32")
    endif()
    set(_template_hook_lib_dir
        "${TEMPLATE_HOOK_SDK_DIR}/lib/linux${_template_hook_arch}")
    foreach(_hook_header safetyhook.hpp Zydis.h)
        if(NOT EXISTS "${TEMPLATE_HOOK_SDK_DIR}/include/${_hook_header}")
            message(FATAL_ERROR
                "TEMPLATE_EXT_HOOK_SDK=ON but ${TEMPLATE_HOOK_SDK_DIR}/include/${_hook_header} is missing.\n"
                "Build the hook layer: bash scripts/build-hook-sdk-image.sh")
        endif()
    endforeach()
    foreach(_hook_lib safetyhook Zydis)
        if(NOT EXISTS "${_template_hook_lib_dir}/lib${_hook_lib}.a")
            message(FATAL_ERROR
                "TEMPLATE_EXT_HOOK_SDK=ON but ${_template_hook_lib_dir}/lib${_hook_lib}.a is missing.\n"
                "Build the hook layer for this arch: bash scripts/build-hook-sdk-image.sh")
        endif()
    endforeach()
    add_library(template_hook_sdk INTERFACE)
    target_include_directories(template_hook_sdk SYSTEM INTERFACE
        "${TEMPLATE_HOOK_SDK_DIR}/include")
    target_link_libraries(template_hook_sdk INTERFACE
        "${_template_hook_lib_dir}/libsafetyhook.a"
        "${_template_hook_lib_dir}/libZydis.a")

    # Typed inline ingress provider built on the pinned SafetyHook/Zydis static
    # asset. It is an independent binding library (not tied to the reference
    # template_binding) and only adds this provider when the hook SDK is on.
    add_library(template_ingress_safetyhook STATIC
        src/binding/ingress/safetyhook_provider.cpp)
    target_link_libraries(template_ingress_safetyhook PUBLIC template_ingress)
    target_link_libraries(template_ingress_safetyhook PRIVATE
        template_hook_sdk Threads::Threads ${CMAKE_DL_LIBS})
    target_include_directories(template_ingress_safetyhook PRIVATE
        include src src/runtime)
    set_target_properties(template_ingress_safetyhook PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    target_compile_options(template_ingress_safetyhook PRIVATE -pthread)
    template_bounds_enforced(src/binding/ingress/safetyhook_provider.cpp)
    template_warnings(template_ingress_safetyhook)

    # L4D2 reference binding: real gamedata slice, BuildID/ELF gate
    # and the CBaseEntity::TakeDamage plan on the typed SafetyHookProvider.
    # Independent binding-side static library; template_ext/template_runtime
    # never link it by default. Consumers need include+src+src/runtime.
    add_library(template_l4d2_reference STATIC
        src/binding/l4d2/l4d2_gamedata.cpp
        src/binding/l4d2/l4d2_elf.cpp
        src/binding/l4d2/l4d2_reference.cpp)
    target_link_libraries(template_l4d2_reference
        PUBLIC template_ingress_safetyhook
        PRIVATE template_ingress)
    target_include_directories(template_l4d2_reference PRIVATE
        include src src/runtime)
    set_target_properties(template_l4d2_reference PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    target_compile_options(template_l4d2_reference PRIVATE -pthread)
    template_bounds_enforced(
        src/binding/l4d2/l4d2_gamedata.cpp
        src/binding/l4d2/l4d2_elf.cpp
        src/binding/l4d2/l4d2_reference.cpp)
    template_warnings(template_l4d2_reference)

    # Real inline-hook tests; ASan is incompatible with inline detours on this
    # toolchain (even a minimal SafetyHook program), so these tests are
    # registered only for non-sanitizer host builds. Both host architectures
    # (x86_64 with lib/linux64, i386 with lib/linux32 and -m32) are supported;
    # the architecture flags and archive directory are selected by
    # TEMPLATE_ARCH above.
    if(BUILD_TESTING AND TEMPLATE_SANITIZE STREQUAL "")
        add_executable(safetyhook_provider_tests
            tests/ingress_hook/safetyhook_provider_test.cpp)
        target_link_libraries(safetyhook_provider_tests PRIVATE
            template_ingress_safetyhook template_ingress)
        target_include_directories(safetyhook_provider_tests PRIVATE
            include src src/runtime tests/ingress)
        set_target_properties(safetyhook_provider_tests PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF)
        target_compile_options(safetyhook_provider_tests PRIVATE -pthread)
        template_bounds_enforced(tests/ingress_hook/safetyhook_provider_test.cpp)
        template_warnings(safetyhook_provider_tests)
        add_test(NAME ingress_safetyhook_provider
            COMMAND safetyhook_provider_tests)

        # 32-bit integer signature variant. It also proves that the single
        # fixed slot registry is shared across the U64 and U32 signatures
        # (cross-signature target/hook-point conflicts and one capacity limit).
        add_executable(safetyhook_provider_u32_tests
            tests/ingress_hook/safetyhook_provider_u32_test.cpp)
        target_link_libraries(safetyhook_provider_u32_tests PRIVATE
            template_ingress_safetyhook template_ingress)
        target_include_directories(safetyhook_provider_u32_tests PRIVATE
            include src src/runtime tests/ingress)
        set_target_properties(safetyhook_provider_u32_tests PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF)
        target_compile_options(safetyhook_provider_u32_tests PRIVATE -pthread)
        template_bounds_enforced(tests/ingress_hook/safetyhook_provider_u32_test.cpp)
        template_warnings(safetyhook_provider_u32_tests)
        add_test(NAME ingress_safetyhook_provider_u32
            COMMAND safetyhook_provider_u32_tests)

        # Void-return pointer signature (L4D2 TakeDamage ABI), real inline
        # detour on host fixture functions; no game/server required.
        add_executable(safetyhook_provider_void_ptr_tests
            tests/ingress_hook/safetyhook_provider_void_ptr_test.cpp)
        target_link_libraries(safetyhook_provider_void_ptr_tests PRIVATE
            template_ingress_safetyhook template_ingress)
        target_include_directories(safetyhook_provider_void_ptr_tests PRIVATE
            include src src/runtime tests/ingress)
        set_target_properties(safetyhook_provider_void_ptr_tests PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF)
        target_compile_options(safetyhook_provider_void_ptr_tests PRIVATE -pthread)
        template_bounds_enforced(tests/ingress_hook/safetyhook_provider_void_ptr_test.cpp)
        template_warnings(safetyhook_provider_void_ptr_tests)
        add_test(NAME ingress_safetyhook_provider_void_ptr
            COMMAND safetyhook_provider_void_ptr_tests)

        # L4D2 reference binding: gamedata/ELF/BuildID gate + target plan.
        add_executable(l4d2_reference_data_tests
            tests/l4d2_reference/test_l4d2_reference_data.cpp)
        target_link_libraries(l4d2_reference_data_tests PRIVATE
            template_l4d2_reference template_ingress template_protocol)
        target_include_directories(l4d2_reference_data_tests PRIVATE
            include src src/runtime tests/l4d2_reference)
        target_compile_definitions(l4d2_reference_data_tests PRIVATE
            TEMPLATE_L4D2_GAMEDATA_FILE="${CMAKE_CURRENT_SOURCE_DIR}/gamedata/template.ext.l4d2.txt")
        set_target_properties(l4d2_reference_data_tests PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF)
        target_compile_options(l4d2_reference_data_tests PRIVATE -pthread)
        template_bounds_enforced(tests/l4d2_reference/test_l4d2_reference_data.cpp)
        template_warnings(l4d2_reference_data_tests)
        add_test(NAME l4d2_reference_data COMMAND l4d2_reference_data_tests)

        # L4D2 TakeDamage reference flow: real ProtocolKernel + real
        # IngressRuntime + real typed void inline detour on a host fixture
        # with a fake L4D2Environment (positive path only on Linux i386).
        add_executable(l4d2_take_damage_reference_tests
            tests/l4d2_reference/test_l4d2_take_damage_reference.cpp)
        target_link_libraries(l4d2_take_damage_reference_tests PRIVATE
            template_l4d2_reference template_ingress template_protocol)
        target_include_directories(l4d2_take_damage_reference_tests PRIVATE
            include src src/runtime tests/l4d2_reference)
        target_compile_definitions(l4d2_take_damage_reference_tests PRIVATE
            TEMPLATE_L4D2_GAMEDATA_FILE="${CMAKE_CURRENT_SOURCE_DIR}/gamedata/template.ext.l4d2.txt")
        set_target_properties(l4d2_take_damage_reference_tests PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF)
        target_compile_options(l4d2_take_damage_reference_tests PRIVATE -pthread)
        template_bounds_enforced(tests/l4d2_reference/test_l4d2_take_damage_reference.cpp)
        template_warnings(l4d2_take_damage_reference_tests)
        add_test(NAME l4d2_take_damage_reference
            COMMAND l4d2_take_damage_reference_tests)

        # Full EngineIngress vertical slice: real protocol kernel,
        # IngressRuntime, HostCallbackProvider (SDK-free fake host port) and
        # typed SafetyHookProvider in one process. Requires the hook SDK and a
        # real inline detour, so it is not registered for sanitizer builds.
        add_executable(ingress_vertical_slice_tests
            tests/ingress_vertical/test_vertical_slice.cpp)
        target_link_libraries(ingress_vertical_slice_tests PRIVATE
            template_ingress_safetyhook
            template_ingress_host
            template_protocol
            template_ingress)
        target_include_directories(ingress_vertical_slice_tests PRIVATE
            include src src/runtime tests/ingress_host tests/ingress_vertical)
        set_target_properties(ingress_vertical_slice_tests PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF)
        target_compile_options(ingress_vertical_slice_tests PRIVATE -pthread)
        template_bounds_enforced(
            tests/ingress_vertical/test_vertical_slice.cpp)
        template_warnings(ingress_vertical_slice_tests)
        add_test(NAME ingress_vertical_slice
            COMMAND ingress_vertical_slice_tests)

        # The prebuilt i386 SafetyHook relocator does not rewrite Clang's PIC
        # call-to-next-instruction thunk (`call 0; pop reg; add got`) when that
        # thunk falls in the overwritten prologue of a PIE/PIC test function.
        # Real 32-bit game code is non-PIC, so build the fixture translation
        # units of the 32-bit hook tests as non-PIC/non-PIE (the provider,
        # runtime and hook archives stay unchanged/PIC, and the x86_64 build
        # is untouched). The fixtures still execute real inline detours.
        if(_template_hook_arch STREQUAL "32")
            foreach(_template_hook_test IN ITEMS
                    safetyhook_provider_tests
                    safetyhook_provider_u32_tests
                    safetyhook_provider_void_ptr_tests
                    l4d2_reference_data_tests
                    l4d2_take_damage_reference_tests
                    ingress_vertical_slice_tests)
                target_compile_options(${_template_hook_test} PRIVATE
                    -fno-pic -fno-pie)
                target_link_options(${_template_hook_test} PRIVATE -no-pie)
            endforeach()
        endif()
    endif()

    # Test-only downstream binding consumer; EXCLUDE_FROM_ALL so ordinary
    # extension builds keep the hook SDK as an opt-in static asset.
    add_subdirectory(tests/binding_fixture)
endif()

# ------------------------------------------------------------- SM extension
if(TEMPLATE_BUILD_EXTENSION)
    find_path(SM_SDK_HEADER smsdk_ext.h
        PATHS "${SM_SDK_DIR}/public" "${SM_SDK_DIR}/public/sourcepawn"
        NO_DEFAULT_PATH)
    find_path(HL2SDK_HEADER tier1.h
        PATHS "${HL2SDK_DIR}/public/tier1" "${HL2SDK_DIR}/public"
        NO_DEFAULT_PATH)
    if(TEMPLATE_EXT_NEEDS_METAMOD)
        find_path(MMSOURCE_HEADER ISmmPlugin.h
            PATHS "${MMSOURCE_DIR}/core" "${MMSOURCE_DIR}/core/sourcehook"
            NO_DEFAULT_PATH)
    endif()

    if(SM_SDK_HEADER AND HL2SDK_HEADER AND
       (NOT TEMPLATE_EXT_NEEDS_METAMOD OR MMSOURCE_HEADER))
        if(TEMPLATE_SM_API_MAX GREATER 0 AND EXISTS "${SM_SDK_DIR}/public/IExtensionSys.h")
            file(STRINGS "${SM_SDK_DIR}/public/IExtensionSys.h" _sm_api_lines
                REGEX "^#define[ \t]+SMINTERFACE_EXTENSIONAPI_VERSION[ \t]+[0-9]+")
            if(_sm_api_lines)
                list(GET _sm_api_lines 0 _sm_api_line)
                string(REGEX MATCH "[0-9]+" _sm_api_version "${_sm_api_line}")
                if(_sm_api_version GREATER TEMPLATE_SM_API_MAX)
                    message(FATAL_ERROR
                        "SourceMod SDK extension API ${_sm_api_version} exceeds "
                        "TEMPLATE_SM_API_MAX=${TEMPLATE_SM_API_MAX}.\n"
                        "Use headers matching the target server (L4D2/SM1.12 needs 1.12 headers), "
                        "or raise TEMPLATE_SM_API_MAX only if you know the server supports it.")
                endif()
            else()
                message(WARNING "Could not parse SMINTERFACE_EXTENSIONAPI_VERSION from "
                                "${SM_SDK_DIR}/public/IExtensionSys.h")
            endif()
        endif()

        set(TEMPLATE_STDCXX_FLAG "")
        if(NOT WIN32 AND TEMPLATE_STATIC_LIBSTDCXX)
            set(_template_stdcxx_arch_flag "")
            if(TEMPLATE_ARCH STREQUAL "32")
                set(_template_stdcxx_arch_flag "-m32")
            elseif(TEMPLATE_ARCH STREQUAL "64")
                set(_template_stdcxx_arch_flag "-m64")
            endif()
            execute_process(
                COMMAND ${CMAKE_CXX_COMPILER} ${_template_stdcxx_arch_flag} -print-file-name=libstdc++.a
                OUTPUT_VARIABLE _template_stdcxx_a
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
            if(NOT IS_ABSOLUTE "${_template_stdcxx_a}" OR NOT EXISTS "${_template_stdcxx_a}")
                file(GLOB _template_stdcxx_candidates
                    "/usr/lib/gcc/*/*/${TEMPLATE_ARCH}/libstdc++.a"
                    "/usr/lib/gcc/*/*/libstdc++.a")
                if(_template_stdcxx_candidates)
                    list(GET _template_stdcxx_candidates 0 _template_stdcxx_a)
                endif()
            endif()
            if(IS_ABSOLUTE "${_template_stdcxx_a}" AND EXISTS "${_template_stdcxx_a}")
                get_filename_component(_template_stdcxx_dir "${_template_stdcxx_a}" DIRECTORY)
                list(APPEND TEMPLATE_STDCXX_FLAG "-static-libstdc++" "-L${_template_stdcxx_dir}")
            else()
                message(FATAL_ERROR
                    "TEMPLATE_STATIC_LIBSTDCXX=ON but libstdc++.a was not found.\n"
                    "Install the 32-bit static C++ runtime (e.g. libstdc++-static.i686), "
                    "or set TEMPLATE_STATIC_LIBSTDCXX=OFF explicitly (NOT recommended for L4D2).")
            endif()
        endif()

        if(TEMPLATE_EXT_GAME STREQUAL "")
            if(TEMPLATE_ARCH STREQUAL "64")
                set(_template_effective_game "cs2")
            else()
                set(_template_effective_game "l4d2")
            endif()
        else()
            set(_template_effective_game "${TEMPLATE_EXT_GAME}")
        endif()
        if(_template_effective_game STREQUAL "cs2")
            set(_template_ext_game_macro TEMPLATE_EXT_GAME_CS2=1)
        elseif(_template_effective_game STREQUAL "l4d2")
            set(_template_ext_game_macro TEMPLATE_EXT_GAME_L4D2=1)
        else()
            set(_template_ext_game_macro "")
        endif()

        if(TEMPLATE_EXT_ENGINE_BINDING)
            # Only this target may include engine/SDK headers or touch engine
            # globals. It links contracts only; domain modules never see it.
            add_library(template_binding STATIC
                src/binding/sourcemod_engine_binding.cpp
                src/binding/ingress/sourcemod_host_callback.cpp
                src/binding/sourcemod_plugin_bridge.cpp
                src/binding/sourcemod_convar_binding.cpp
                src/binding/sourcemod_log_sink.cpp)
            target_link_libraries(template_binding PUBLIC template_contracts)
            target_link_libraries(template_binding PRIVATE
                template_ingress_host)
            target_include_directories(template_binding PRIVATE
                include src src/binding src/runtime)
            target_include_directories(template_binding SYSTEM PRIVATE
                "${SM_SDK_DIR}/public"
                "${SM_SDK_DIR}/public/amtl"
                "${SM_SDK_DIR}/public/amtl/amtl"
                "${SM_SDK_DIR}/public/sourcepawn"
                "${SM_SDK_DIR}/sourcepawn/include"
                "${HL2SDK_DIR}/public"
                "${HL2SDK_DIR}/public/engine"
                "${HL2SDK_DIR}/public/tier1"
                "${HL2SDK_DIR}/public/tier0"
                "${HL2SDK_DIR}/public/mathlib"
                "${HL2SDK_DIR}/public/vstdlib"
                "${HL2SDK_DIR}/public/game/server")
            target_compile_definitions(template_binding PRIVATE
                TEMPLATE_EXT_ENGINE_BINDING=1)
            if(NOT _template_ext_game_macro STREQUAL "")
                target_compile_definitions(template_binding PRIVATE
                    ${_template_ext_game_macro})
            endif()
            if(TEMPLATE_EXT_HOOK_SDK)
                target_link_libraries(template_binding PRIVATE template_hook_sdk)
                target_compile_definitions(template_binding PRIVATE
                    TEMPLATE_EXT_HOOK_SDK=1)
                # SafetyHook headers use C++23 std::expected; only the binding
                # TU is raised, the extension/kernel remain C++20.
                set_target_properties(template_binding PROPERTIES
                    CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
            endif()
            target_compile_options(template_binding PRIVATE
                ${TEMPLATE_TARGET_FLAGS} -pthread)
            template_bounds_enforced(
                src/binding/sourcemod_engine_binding.cpp
                src/binding/ingress/sourcemod_host_callback.cpp
                src/binding/sourcemod_plugin_bridge.cpp
                src/binding/sourcemod_convar_binding.cpp
                src/binding/sourcemod_log_sink.cpp)
            template_warnings(template_binding)
        endif()

        add_library(template_ext SHARED
            src/extension/extension.cpp
            src/extension/composition_root.cpp
            "${SM_SDK_DIR}/public/smsdk_ext.cpp")
        # sm exts info metadata comes from the CMake cache (TemplateOptions).
        # If any field is empty or still the template default, signal a
        # placeholder so smsdk_ext.cpp (compiled with -Wno-error) prints a
        # visible compile warning without failing strict -Werror builds.
        set(_template_ext_unfilled "")
        if(TEMPLATE_EXT_NAME STREQUAL "" OR TEMPLATE_EXT_NAME STREQUAL "${_TEMPLATE_EXT_DEFAULT_NAME}")
            list(APPEND _template_ext_unfilled NAME)
        endif()
        if(TEMPLATE_EXT_VERSION STREQUAL "" OR TEMPLATE_EXT_VERSION STREQUAL "${_TEMPLATE_EXT_DEFAULT_VERSION}")
            list(APPEND _template_ext_unfilled VERSION)
        endif()
        if(TEMPLATE_EXT_AUTHOR STREQUAL "" OR TEMPLATE_EXT_AUTHOR STREQUAL "${_TEMPLATE_EXT_DEFAULT_AUTHOR}")
            list(APPEND _template_ext_unfilled AUTHOR)
        endif()
        if(TEMPLATE_EXT_URL STREQUAL "" OR TEMPLATE_EXT_URL STREQUAL "${_TEMPLATE_EXT_DEFAULT_URL}")
            list(APPEND _template_ext_unfilled URL)
        endif()
        if(TEMPLATE_EXT_DESCRIPTION STREQUAL "" OR TEMPLATE_EXT_DESCRIPTION STREQUAL "${_TEMPLATE_EXT_DEFAULT_DESCRIPTION}")
            list(APPEND _template_ext_unfilled DESCRIPTION)
        endif()
        if(TEMPLATE_EXT_LOGTAG STREQUAL "" OR TEMPLATE_EXT_LOGTAG STREQUAL "${_TEMPLATE_EXT_DEFAULT_LOGTAG}")
            list(APPEND _template_ext_unfilled LOGTAG)
        endif()
        if(TEMPLATE_EXT_LICENSE STREQUAL "" OR TEMPLATE_EXT_LICENSE STREQUAL "${_TEMPLATE_EXT_DEFAULT_LICENSE}")
            list(APPEND _template_ext_unfilled LICENSE)
        endif()
        target_compile_definitions(template_ext PRIVATE
            "SMEXT_CONF_NAME=\"${TEMPLATE_EXT_NAME}\""
            "SMEXT_CONF_VERSION=\"${TEMPLATE_EXT_VERSION}\""
            "SMEXT_CONF_AUTHOR=\"${TEMPLATE_EXT_AUTHOR}\""
            "SMEXT_CONF_URL=\"${TEMPLATE_EXT_URL}\""
            "SMEXT_CONF_DESCRIPTION=\"${TEMPLATE_EXT_DESCRIPTION}\""
            "SMEXT_CONF_LOGTAG=\"${TEMPLATE_EXT_LOGTAG}\""
            "SMEXT_CONF_LICENSE=\"${TEMPLATE_EXT_LICENSE}\"")
        if(_template_ext_unfilled)
            target_compile_definitions(template_ext PRIVATE
                TEMPLATE_EXT_SM_EXTS_INFO_PLACEHOLDER=1)
        endif()
        # The extension is an adapter over the runtime aggregate. It gets the
        # kernel and platform implementations once, as static libraries with
        # hidden visibility, instead of recompiling the core translation units.
        target_link_libraries(template_ext PRIVATE template_runtime)
        if(TEMPLATE_EXT_ENGINE_BINDING)
            target_compile_definitions(template_ext PRIVATE
                TEMPLATE_EXT_ENGINE_BINDING=1
                "TEMPLATE_EXT_DEFAULT_SHELL_PLUGIN=\"${TEMPLATE_EXT_SHELL_PLUGIN}\"")
            if(TEMPLATE_EXT_CONVAR_BINDING)
                target_compile_definitions(template_ext PRIVATE
                    TEMPLATE_EXT_CONVAR_BINDING=1)
            endif()
            target_link_libraries(template_ext PRIVATE template_binding)
        endif()
        # SDK glue is third-party code: keep -Werror for our sources only.
        set_source_files_properties("${SM_SDK_DIR}/public/smsdk_ext.cpp"
            PROPERTIES COMPILE_OPTIONS "-Wno-error"
                       COMPILE_DEFINITIONS "TEMPLATE_EXT_SM_EXTS_INFO_WARN_TU=1")
        # SourcePawn hands the native an untyped `const cell_t *params`; the
        # single raw-pointer read is isolated by a local pragma in extension.cpp
        # (documented exemption). All other project sources stay enforced.
        template_bounds_enforced(
            src/extension/composition_root.cpp
            src/extension/extension.cpp)
        if(TEMPLATE_EXT_ASYNC_LOG)
            target_link_libraries(template_ext PRIVATE template_async_log)
            # The composition root constructs AsyncLog only when this macro is
            # defined; OFF builds keep async_log.h/spdlog out of template_ext.
            target_compile_definitions(template_ext PRIVATE
                TEMPLATE_EXT_HAS_ASYNC_LOG=1)
        endif()
        # The extension is C++20 like the downstream projects, and gets the
        # same warning profile as host code (SDK headers stay -isystem).
        target_compile_features(template_ext PRIVATE cxx_std_20)
        template_warnings(template_ext)
        target_include_directories(template_ext PRIVATE
            include include/extension src src/extension)
        if(TEMPLATE_EXT_ENGINE_BINDING)
            # composition_root.cpp includes the SDK-free host-callback provider
            # header, which pulls the private provider seam from src/runtime.
            target_include_directories(template_ext PRIVATE
                src/binding src/runtime)
        endif()
        # SDK / third-party headers are not ours to fix: keep them out of the
        # project's warning profile (template rule: SDK code is -isystem).
        target_include_directories(template_ext SYSTEM PRIVATE
            "${SM_SDK_DIR}/public"
            "${SM_SDK_DIR}/public/amtl"
            "${SM_SDK_DIR}/public/amtl/amtl"
            "${SM_SDK_DIR}/public/sourcepawn"
            "${SM_SDK_DIR}/sourcepawn/include"
            "${HL2SDK_DIR}/public"
            "${HL2SDK_DIR}/public/engine"
            "${HL2SDK_DIR}/public/tier1"
            "${HL2SDK_DIR}/public/game/server")
        if(TEMPLATE_EXT_NEEDS_METAMOD)
            target_include_directories(template_ext SYSTEM PRIVATE
                "${MMSOURCE_DIR}/core"
                "${MMSOURCE_DIR}/core/sourcehook")
        endif()
        if(WIN32)
            # Functional Windows L4D2 (32-bit, MSVC ABI) profile. The pinned
            # L4D2 HL2SDK ships import libraries under lib/public/*.lib.
            target_compile_definitions(template_ext PRIVATE
                _CRT_SECURE_NO_WARNINGS
                _CRT_NONSTDC_NO_DEPRECATE
                _ITERATOR_DEBUG_LEVEL=0
                NOMINMAX)
            set(_template_hl2_win_lib_dir "${HL2SDK_DIR}/lib/public")
            target_link_directories(template_ext PRIVATE "${_template_hl2_win_lib_dir}")
            foreach(_hl2_lib tier0 tier1 vstdlib mathlib)
                if(EXISTS "${_template_hl2_win_lib_dir}/${_hl2_lib}.lib")
                    target_link_libraries(template_ext PRIVATE
                        "${_template_hl2_win_lib_dir}/${_hl2_lib}.lib")
                endif()
            endforeach()
        else()
            set(_template_ext_is_32 FALSE)
            if(TEMPLATE_ARCH STREQUAL "32" OR
               (TEMPLATE_ARCH STREQUAL "native" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8))
                set(_template_ext_is_32 TRUE)
            endif()
            set(_template_ext_libgcc_flag "-static-libgcc")
            set(_template_ext_glibc_compat FALSE)
            if(_template_ext_is_32 AND TEMPLATE_STATIC_LIBSTDCXX)
                # 32-bit L4D2 artifact must stay within GLIBC_2.31, while the
                # Debian 12 image's static libstdc++/libgcc were built against
                # glibc 2.36:
                #   * link shared libgcc_s.so.1 (accepted by check_abi for
                #     32-bit) instead of libgcc_eh.a, whose unwinder references
                #     _dl_find_object@GLIBC_2.35 and pthread_once@GLIBC_2.34;
                #   * with --exclude-libs the unreferenced libstdc++ functions
                #     (notably random_device in cow-string-inst.o pulling
                #     arc4random@GLIBC_2.36) are dropped by --gc-sections;
                #   * the hidden compat definition in
                #     cmake/compat/glibc_single_threaded_32.cpp resolves
                #     __libc_single_threaded@GLIBC_2.32 locally.
                set(_template_ext_libgcc_flag "-shared-libgcc")
                set(_template_ext_glibc_compat TRUE)
            endif()
            target_compile_options(template_ext PRIVATE
                ${TEMPLATE_TARGET_FLAGS} -fPIC -fvisibility=hidden -pthread)
            target_link_options(template_ext PRIVATE
                ${TEMPLATE_TARGET_FLAGS} -shared ${_template_ext_libgcc_flag} ${TEMPLATE_STDCXX_FLAG}
                -pthread -Wl,--strip-debug)
            if(_template_ext_glibc_compat)
                target_sources(template_ext PRIVATE
                    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/compat/glibc_single_threaded_32.cpp")
                target_link_options(template_ext PRIVATE
                    -Wl,--gc-sections -Wl,--exclude-libs,ALL)
            endif()
            set(_template_hl2_lib_dir "${HL2SDK_DIR}/lib/linux")
            if(TEMPLATE_ARCH STREQUAL "64" AND EXISTS "${HL2SDK_DIR}/lib/linux64")
                set(_template_hl2_lib_dir "${HL2SDK_DIR}/lib/linux64")
            endif()
            target_link_directories(template_ext PRIVATE "${_template_hl2_lib_dir}")
            if(TEMPLATE_ARCH STREQUAL "64" AND
               EXISTS "${_template_hl2_lib_dir}/mathlib.a")
                # CS2/64-bit SDK: tier1 is not shipped as a static library; tier0
                # and steam_api are shared stubs resolved by the game at runtime.
                foreach(_hl2_lib mathlib.a libtier0.so libsteam_api.so)
                    if(EXISTS "${_template_hl2_lib_dir}/${_hl2_lib}")
                        target_link_libraries(template_ext PRIVATE
                            "${_template_hl2_lib_dir}/${_hl2_lib}")
                    endif()
                endforeach()
                target_link_libraries(template_ext PRIVATE dl m pthread)
            elseif(EXISTS "${_template_hl2_lib_dir}/tier1_i486.a")
                target_link_libraries(template_ext PRIVATE
                    "${_template_hl2_lib_dir}/tier1_i486.a" dl m pthread)
            else()
                target_link_libraries(template_ext PRIVATE tier1 dl m pthread)
            endif()
            # Tier0/vstdlib are provided by the game; explicit NEEDED entries keep
            # ConColorMsg/ConMsg resolvable when the extension loads.
            foreach(_tier_lib tier0_srv vstdlib_srv)
                if(EXISTS "${_template_hl2_lib_dir}/lib${_tier_lib}.so")
                    target_link_libraries(template_ext PRIVATE
                        "${_template_hl2_lib_dir}/lib${_tier_lib}.so")
                endif()
            endforeach()
        endif()
        if(TEMPLATE_EXT_GAME STREQUAL "")
            if(TEMPLATE_ARCH STREQUAL "64")
                set(TEMPLATE_EXT_GAME "cs2")
            else()
                set(TEMPLATE_EXT_GAME "l4d2")
            endif()
        endif()
        set_target_properties(template_ext PROPERTIES
            PREFIX "" OUTPUT_NAME "template.ext.2.${TEMPLATE_EXT_GAME}")

        # A SourceMod extension is only auto-loaded when an empty
        # <name>.autoload sits next to the .so; otherwise plugins load first
        # and report "Native ... was not found".
        if(TEMPLATE_EXT_AUTOLOAD)
            add_custom_command(TARGET template_ext POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E touch
                    "$<TARGET_FILE_DIR:template_ext>/${TEMPLATE_EXT_AUTOLOAD_BASENAME}.autoload"
                COMMENT "Creating ${TEMPLATE_EXT_AUTOLOAD_BASENAME}.autoload")
        endif()

        if(WIN32)
            # Windows has no ELF/GLIBC gate; verify the PE format, static CRT
            # imports, required SourceMod export and adjacent autoload marker.
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
            add_custom_target(check_package
                COMMAND Python3::Interpreter
                    ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_windows_extension.py
                    --dll $<TARGET_FILE:template_ext>
                    --autoload $<TARGET_FILE_DIR:template_ext>/${TEMPLATE_EXT_AUTOLOAD_BASENAME}.autoload
                    --arch ${TEMPLATE_ARCH}
                DEPENDS template_ext
                COMMENT "Checking Windows extension PE, CRT imports, exports and autoload")
        else()
            add_custom_target(check_glibc
                COMMAND ${CMAKE_COMMAND}
                    -DSO=$<TARGET_FILE:template_ext>
                    -DGLIBC_MAX=${TEMPLATE_GLIBC_MAX}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_glibc.cmake
                DEPENDS template_ext
                COMMENT "Checking GLIBC symbol ceiling")

            if(TEMPLATE_ARCH STREQUAL "32" OR TEMPLATE_ARCH STREQUAL "64")
                set(_template_abi_arch "${TEMPLATE_ARCH}")
            else()
                set(_template_abi_arch "auto")
            endif()
            add_custom_target(check_abi
                COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_extension_abi.sh
                    $<TARGET_FILE:template_ext> ${_template_abi_arch} ${TEMPLATE_GLIBC_MAX} "${TEMPLATE_ABI_UND_SYMBOL_PATTERN}"
                DEPENDS template_ext
                COMMENT "Checking extension ABI (ELF class, libstdc++, tier0/vstdlib, GLIBC)")

            add_custom_target(check_package
                COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_engine_access.sh
                COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_native_abi.sh
                COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_extension_artifacts.sh
                    $<TARGET_FILE:template_ext> ${_template_abi_arch} ${TEMPLATE_GLIBC_MAX} "${TEMPLATE_ABI_UND_SYMBOL_PATTERN}"
                DEPENDS template_ext
                COMMENT "Checking extension artifact + autoload + ABI")
        endif()

    else()
        message(STATUS "SM/HL2/MM SDK not found - extension target skipped "
                       "(set SM_SDK_DIR/HL2SDK_DIR/MMSOURCE_DIR)")
    endif()
endif()

# Unified local/CI verification entry: builds host tests, runs ctest and
# attaches every applicable check target (ISA, Z3, extension ABI/package).
template_add_check_all()
