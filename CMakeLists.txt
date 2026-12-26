cmake_minimum_required(VERSION 3.16)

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

# The template's selling point is Clang's safety analysis. Make it explicit
# when the selected compiler does not carry the strict wrapper, instead of
# silently producing a weaker build.
if(NOT CMAKE_CXX_COMPILER MATCHES "clang\\+\\+-strict")
    message(WARNING
        "Strict profile is NOT active: compiler is '${CMAKE_CXX_COMPILER}'. "
        "Use clang++-strict (Clang 23) for -Wlifetime-safety and "
        "-Wunsafe-buffer-usage; see docs/TOOLCHAIN-MATRIX.md.")
endif()

# GCC can still compile the template, but without the Clang 23 safety checks.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(WARNING
        "GCC is not the supported compiler for this template. The L4D2 strict "
        "profile (Clang 23 -Wlifetime-safety and -Wunsafe-buffer-usage) is only "
        "active with clang++-strict; GCC builds are best-effort and do not "
        "provide the same safety guarantees.")
endif()

set(TEMPLATE_CXX_STANDARD "20" CACHE STRING
    "C++ standard for host code and the extension (17 | 20; 20 works with clang)")
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD "${TEMPLATE_CXX_STANDARD}")
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(TEMPLATE_BUILD_EXTENSION "Build the SourceMod extension target (needs SM/HL2 SDK)" ON)
option(TEMPLATE_BUILD_TESTS "Build host-side tests" ON)
option(TEMPLATE_BUILD_BENCH "Build host-side benchmark" ON)
option(TEMPLATE_EXT_ASYNC_LOG "Compile AsyncLog into the extension target" OFF)
option(TEMPLATE_EXT_ENGINE_BINDING
    "Compile the reference SourceMod engine binding into the extension" OFF)
option(TEMPLATE_EXT_HOOK_SDK
    "Link the prebuilt SafetyHook/Zydis hook SDK into template_binding" OFF)
set(TEMPLATE_HOOK_SDK_DIR "/opt/sm-cpp-hook-sdk" CACHE PATH
    "Prebuilt SafetyHook/Zydis SDK (headers + lib/linux32 + lib/linux64)")
option(TEMPLATE_DISABLE_AVX2 "Compile the AVX2 variant as scalar fallback" OFF)
option(TEMPLATE_ALLOW_UNSAFE_ISA_FLAGS "Allow -march=native/-mavx* in global flags" OFF)
option(TEMPLATE_WERROR "Treat host-side warnings as errors" ON)
option(TEMPLATE_LIFETIME_FULL
    "Enable Clang 23 lifetime inference + TU analysis (experimental, slower)" OFF)
set(TEMPLATE_SANITIZE "" CACHE STRING "Host-side sanitizers, e.g. address,undefined")
set(TEMPLATE_ARCH "native" CACHE STRING "Target arch: native | 32 | 64")
set(TEMPLATE_GLIBC_MAX "2.31" CACHE STRING "Maximum allowed GLIBC symbol version")
option(TEMPLATE_STATIC_LIBSTDCXX "Link libstdc++ statically (recommended for game extensions)" ON)
option(TEMPLATE_EXT_NEEDS_METAMOD
    "Extension defines SMEXT_CONF_METAMOD and therefore needs metamod-source headers" OFF)
set(TEMPLATE_ABI_UND_SYMBOL_PATTERN "" CACHE STRING
    "Regex of project-internal symbols that must be resolved in the extension (empty = off)")
set(TEMPLATE_EXT_AUTOLOAD_BASENAME "template" CACHE STRING
    "Base name of the generated <name>.autoload file (SourceMod loads it before plugins)")
set(TEMPLATE_EXT_GAME "" CACHE STRING
    "Extension game suffix (default: l4d2 for 32-bit, cs2 for 64-bit)")
option(TEMPLATE_EXT_AUTOLOAD
    "Generate <name>.autoload next to the extension so SourceMod auto-loads it" ON)
set(TEMPLATE_SM_API_MAX "0" CACHE STRING
    "Reject SM headers whose extension API exceeds this (0 = disabled; L4D2/SM1.12 = 8)")

set(SM_SDK_DIR "" CACHE PATH "SourceMod source tree (contains public/ and sourcepawn/)")
set(HL2SDK_DIR "" CACHE PATH "hl2sdk-l4d2 source tree")
set(MMSOURCE_DIR "" CACHE PATH "metamod-source source tree")

if(TEMPLATE_EXT_HOOK_SDK AND NOT TEMPLATE_EXT_ENGINE_BINDING)
    message(FATAL_ERROR
        "TEMPLATE_EXT_HOOK_SDK=ON requires TEMPLATE_EXT_ENGINE_BINDING=ON "
        "(the hook SDK is linked into template_binding).")
endif()

# --------------------------------------------------------------- arch/ABI
set(TEMPLATE_TARGET_FLAGS "")
if(TEMPLATE_ARCH STREQUAL "32")
    set(TEMPLATE_TARGET_FLAGS "-m32")
    add_compile_definitions(TEMPLATE_EXPECT_POINTER_BITS=32)
elseif(TEMPLATE_ARCH STREQUAL "64")
    add_compile_definitions(TEMPLATE_EXPECT_POINTER_BITS=64)
elseif(NOT TEMPLATE_ARCH STREQUAL "native")
    message(FATAL_ERROR "TEMPLATE_ARCH must be native, 32 or 64 (got '${TEMPLATE_ARCH}')")
endif()
if(NOT "${TEMPLATE_TARGET_FLAGS}" STREQUAL "")
    add_compile_options(${TEMPLATE_TARGET_FLAGS})
    add_link_options(${TEMPLATE_TARGET_FLAGS})
endif()

# Baseline ISA: distro compilers may default to x86-64-v3 (AVX2). Force the
# baseline path to stay VEX-free; per-function target attributes still enable
# AVX2 inside the annotated function.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
    add_compile_options(-mno-avx -mno-avx2 -mno-avx512f)
endif()

# Safety: global ISA flags make every function AVX2-only and crash old CPUs.
if(NOT TEMPLATE_ALLOW_UNSAFE_ISA_FLAGS)
    foreach(_flags_var CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_RELEASE
                       CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELWITHDEBINFO)
        if("${${_flags_var}}" MATCHES "-march=native|-mtune=native|-mavx|-msse4")
            message(FATAL_ERROR
                "Unsafe global ISA flag in ${_flags_var}: '${${_flags_var}}'.\n"
                "Use per-function target attributes (docs/ISA.md); set "
                "TEMPLATE_ALLOW_UNSAFE_ISA_FLAGS=ON only if you really mean it.")
        endif()
    endforeach()
endif()

if(NOT "${TEMPLATE_SANITIZE}" STREQUAL "")
    message(STATUS "Host sanitizers enabled: ${TEMPLATE_SANITIZE}")
    if(TEMPLATE_STATIC_LIBSTDCXX)
        message(STATUS "Sanitizers require shared libstdc++; forcing TEMPLATE_STATIC_LIBSTDCXX=OFF")
        set(TEMPLATE_STATIC_LIBSTDCXX OFF CACHE BOOL
            "Link libstdc++ statically (recommended for game extensions)" FORCE)
    endif()
    add_compile_options(-fsanitize=${TEMPLATE_SANITIZE} -fno-omit-frame-pointer
        -fno-sanitize-recover=all)
    add_link_options(-fsanitize=${TEMPLATE_SANITIZE})
endif()

# Fortified libc calls are only meaningful in optimized, non-sanitized builds.
if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU"
   AND "${TEMPLATE_SANITIZE}" STREQUAL ""
   AND CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
    add_compile_definitions(_FORTIFY_SOURCE=3)
endif()

function(template_warnings target)
    if(TEMPLATE_WERROR)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # Verify STRICT_NONBLOCKING / STRICT_NONALLOCATING annotations on our
        # code; unsupported compilers see the macros expand to nothing.
        target_compile_options(${target} PRIVATE -Wfunction-effects)
        if(TEMPLATE_LIFETIME_FULL)
            # Opt-in Clang 23 extras: infer annotations across calls and run
            # the TU-end analysis. Stable profile keeps only -Wlifetime-safety.
            target_compile_options(${target} PRIVATE
                "SHELL:-Xclang -flifetime-safety-inference -Xclang -fexperimental-lifetime-safety-tu-analysis")
        endif()
    endif()
endfunction()

# Project sources are span/buffer-safe and stay that way: Clang's
# -Wunsafe-buffer-usage is enforced on our code (never on vendored headers,
# which are included with SYSTEM). GCC does not know the flag.
set(TEMPLATE_UNSAFE_BUFFER_FLAGS "")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(TEMPLATE_UNSAFE_BUFFER_FLAGS "-Wunsafe-buffer-usage")
endif()

function(template_bounds_enforced)
    if(TEMPLATE_UNSAFE_BUFFER_FLAGS)
        set_source_files_properties(${ARGN}
            PROPERTIES COMPILE_OPTIONS "${TEMPLATE_UNSAFE_BUFFER_FLAGS}")
    endif()
endfunction()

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

if(TEMPLATE_DISABLE_AVX2)
    target_compile_definitions(template_base PRIVATE TEMPLATE_DISABLE_AVX2=1)
endif()

if(TEMPLATE_BUILD_TESTS)
    enable_testing()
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

    # Test-only dependency: GoogleTest/gMock are vendored so offline and
    # `--network none` builds work, and they are never linked into the
    # extension or shipped. gtest 1.12 predates the strict profile, so its own
    # targets keep warnings non-fatal; our test TU still gets -Werror.
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK ON CACHE BOOL "" FORCE)
    add_subdirectory(third_party/googletest EXCLUDE_FROM_ALL)
    foreach(_gtest_target gtest gtest_main gmock gmock_main)
        if(TARGET ${_gtest_target})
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
    target_link_libraries(third_party_tests PRIVATE pthread)
    # This TU exists to compile vendored headers; their buffers are not ours.
    template_warnings(third_party_tests)
    add_test(NAME third_party COMMAND third_party_tests)

    add_executable(async_log_tests tests/test_async_log.cpp)
    target_link_libraries(async_log_tests PRIVATE template_async_log)
    template_bounds_enforced(tests/test_async_log.cpp)
    template_warnings(async_log_tests)
    add_test(NAME async_log COMMAND async_log_tests)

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

    add_executable(scope_exit_tests tests/test_scope_exit.cpp)
    target_link_libraries(scope_exit_tests PRIVATE template_contracts)
    template_bounds_enforced(tests/test_scope_exit.cpp)
    template_warnings(scope_exit_tests)
    add_test(NAME scope_exit COMMAND scope_exit_tests)

    add_executable(build_info_tests tests/test_build_info.cpp)
    target_include_directories(build_info_tests PRIVATE src/binding)
    target_compile_features(build_info_tests PRIVATE cxx_std_20)
    template_bounds_enforced(tests/test_build_info.cpp)
    template_warnings(build_info_tests)
    add_test(NAME build_info COMMAND build_info_tests)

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

    add_custom_target(check_isa
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/audit_isa.sh
                $<TARGET_FILE:template_tests>
        DEPENDS template_tests
        COMMENT "Auditing baseline functions for ISA instructions")
endif()

if(TEMPLATE_BUILD_BENCH)
    add_executable(template_bench bench/bench_distance.cpp)
    target_include_directories(template_bench PRIVATE third_party/nanobench)
    target_link_libraries(template_bench PRIVATE template_base)
    # nanobench is vendored; a benchmark must build even when a new warning
    # fires inside the harness.
    target_compile_options(template_bench PRIVATE -Wno-error)
endif()

# --------------------------------------------------------- formal verification
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_custom_target(verify
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_dispatch.py
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_completeness.py
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_distance.py
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/verify/verify_sort.py
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Running Z3 formal checks (requires z3-solver)")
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
        if(TEMPLATE_STATIC_LIBSTDCXX)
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

        if(TEMPLATE_EXT_ENGINE_BINDING)
            if(TEMPLATE_EXT_HOOK_SDK)
                # Prebuilt SafetyHook + Zydis wheel layer. The headers/libs
                # are consumed only by template_binding (C++23 for SafetyHook),
                # never by kernel/platform targets.
                set(_template_hook_arch "64")
                if(TEMPLATE_ARCH STREQUAL "32" OR
                   (TEMPLATE_ARCH STREQUAL "native" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8))
                    set(_template_hook_arch "32")
                endif()
                set(_template_hook_lib_dir
                    "${TEMPLATE_HOOK_SDK_DIR}/lib/linux${_template_hook_arch}")
                if(NOT EXISTS "${TEMPLATE_HOOK_SDK_DIR}/include/safetyhook.hpp")
                    message(FATAL_ERROR
                        "TEMPLATE_EXT_HOOK_SDK=ON but ${TEMPLATE_HOOK_SDK_DIR}/include/safetyhook.hpp is missing.\n"
                        "Build the hook layer: bash scripts/build-hook-sdk-image.sh")
                endif()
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
            endif()

            # Only this target may include engine/SDK headers or touch engine
            # globals. It links contracts only; domain modules never see it.
            add_library(template_binding STATIC
                src/binding/sourcemod_engine_binding.cpp)
            target_link_libraries(template_binding PUBLIC template_contracts)
            target_include_directories(template_binding PRIVATE
                include src src/binding)
            target_include_directories(template_binding SYSTEM PRIVATE
                "${SM_SDK_DIR}/public"
                "${SM_SDK_DIR}/public/amtl"
                "${SM_SDK_DIR}/public/amtl/amtl"
                "${SM_SDK_DIR}/public/sourcepawn"
                "${SM_SDK_DIR}/sourcepawn/include"
                "${HL2SDK_DIR}/public"
                "${HL2SDK_DIR}/public/engine"
                "${HL2SDK_DIR}/public/tier1"
                "${HL2SDK_DIR}/public/game/server")
            target_compile_definitions(template_binding PRIVATE
                TEMPLATE_EXT_ENGINE_BINDING=1)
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
            template_bounds_enforced(src/binding/sourcemod_engine_binding.cpp)
            template_warnings(template_binding)
        endif()

        add_library(template_ext SHARED
            src/extension/extension.cpp
            src/extension/composition_root.cpp
            "${SM_SDK_DIR}/public/smsdk_ext.cpp")
        # The extension is an adapter over the runtime aggregate. It gets the
        # kernel and platform implementations once, as static libraries with
        # hidden visibility, instead of recompiling the core translation units.
        target_link_libraries(template_ext PRIVATE template_runtime)
        if(TEMPLATE_EXT_ENGINE_BINDING)
            target_compile_definitions(template_ext PRIVATE
                TEMPLATE_EXT_ENGINE_BINDING=1)
            target_link_libraries(template_ext PRIVATE template_binding)
        endif()
        # SDK glue is third-party code: keep -Werror for our sources only.
        set_source_files_properties("${SM_SDK_DIR}/public/smsdk_ext.cpp"
            PROPERTIES COMPILE_OPTIONS "-Wno-error")
        # SourcePawn hands the native an untyped `const cell_t *params`; the
        # single raw-pointer read is isolated by a local pragma in extension.cpp
        # (documented exemption). All other project sources stay enforced.
        template_bounds_enforced(
            src/extension/composition_root.cpp
            src/extension/extension.cpp)
        if(TEMPLATE_EXT_ASYNC_LOG)
            target_link_libraries(template_ext PRIVATE template_async_log)
        endif()
        # The extension is C++20 like the downstream projects, and gets the
        # same warning profile as host code (SDK headers stay -isystem).
        target_compile_features(template_ext PRIVATE cxx_std_20)
        template_warnings(template_ext)
        target_include_directories(template_ext PRIVATE
            include include/extension src src/extension)
        if(TEMPLATE_EXT_ENGINE_BINDING)
            target_include_directories(template_ext PRIVATE src/binding)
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
        target_compile_options(template_ext PRIVATE
            ${TEMPLATE_TARGET_FLAGS} -fPIC -fvisibility=hidden -pthread)
        target_link_options(template_ext PRIVATE
            ${TEMPLATE_TARGET_FLAGS} -shared -static-libgcc ${TEMPLATE_STDCXX_FLAG}
            -pthread -Wl,--strip-debug)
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
    else()
        message(STATUS "SM/HL2/MM SDK not found - extension target skipped "
                       "(set SM_SDK_DIR/HL2SDK_DIR/MMSOURCE_DIR)")
    endif()
endif()
