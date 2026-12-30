include_guard(GLOBAL)

# Standard CTest option is canonical. Keep the old TEMPLATE_BUILD_TESTS
# spelling working for existing build trees and scripts.
if(DEFINED TEMPLATE_BUILD_TESTS)
    message(DEPRECATION
        "TEMPLATE_BUILD_TESTS is deprecated; use BUILD_TESTING instead")
    if(NOT TEMPLATE_BUILD_TESTS)
        set(BUILD_TESTING OFF CACHE BOOL "Build host-side tests" FORCE)
    endif()
endif()

set(TEMPLATE_CXX_STANDARD "20" CACHE STRING "C++ standard for host code and the extension (must be 20)")
option(TEMPLATE_BUILD_EXTENSION "Build the SourceMod extension target (needs SM/HL2 SDK)" ON)
option(TEMPLATE_BUILD_BENCH "Build host-side benchmark" ON)
option(TEMPLATE_BUILD_HOT_BENCH
    "Build test-only hot-path benchmarks (bench/hot; default OFF)" OFF)
option(TEMPLATE_EXT_ASYNC_LOG "Compile AsyncLog into the extension target" OFF)
option(TEMPLATE_EXT_ENGINE_BINDING
    "Compile the reference SourceMod engine binding into the extension" OFF)
option(TEMPLATE_EXT_CONVAR_BINDING
    "Compile the SourceMod ConVar binding port (requires TEMPLATE_EXT_ENGINE_BINDING=ON; opt-in until loaded on target srcds)" OFF)
set(TEMPLATE_EXT_SHELL_PLUGIN "template_shell.smx" CACHE STRING
    "Thin Pawn shell filename tracked by SourceModPluginBridge")
option(TEMPLATE_EXT_HOOK_SDK
    "Expose the prebuilt SafetyHook/Zydis static SDK as template_hook_sdk" OFF)
set(TEMPLATE_HOOK_SDK_DIR "/opt/sm-cpp-hook-sdk" CACHE PATH
    "Prebuilt SafetyHook/Zydis SDK (headers + lib/linux32 + lib/linux64)")
option(TEMPLATE_DISABLE_AVX2 "Compile the AVX2 variant as scalar fallback" OFF)
option(TEMPLATE_ALLOW_UNSAFE_ISA_FLAGS "Allow -march=native/-mavx* in global flags" OFF)
option(TEMPLATE_WERROR "Treat project warnings as errors" ON)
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

# sm exts info metadata (also shown in SourceMod logs and error reports).
# Override these for a real extension; the URL is the GPL source location
# hint users will look for.
set(_TEMPLATE_EXT_DEFAULT_NAME "Template Extension")
set(_TEMPLATE_EXT_DEFAULT_VERSION "1.0.0")
set(_TEMPLATE_EXT_DEFAULT_AUTHOR "template")
set(_TEMPLATE_EXT_DEFAULT_URL "https://github.com/icecream8086/sourcemod-cpp-ext-template")
set(_TEMPLATE_EXT_DEFAULT_DESCRIPTION "SourceMod C++ extension template")
set(_TEMPLATE_EXT_DEFAULT_LOGTAG "TEMPLATE")
set(_TEMPLATE_EXT_DEFAULT_LICENSE "GPL")
set(TEMPLATE_EXT_NAME "${_TEMPLATE_EXT_DEFAULT_NAME}" CACHE STRING
    "Extension name reported by sm exts info")
set(TEMPLATE_EXT_VERSION "${_TEMPLATE_EXT_DEFAULT_VERSION}" CACHE STRING
    "Extension version reported by sm exts info")
set(TEMPLATE_EXT_AUTHOR "${_TEMPLATE_EXT_DEFAULT_AUTHOR}" CACHE STRING
    "Extension author reported by sm exts info")
set(TEMPLATE_EXT_URL "${_TEMPLATE_EXT_DEFAULT_URL}" CACHE STRING
    "Extension/source URL reported by sm exts info (GPL source location hint)")
set(TEMPLATE_EXT_DESCRIPTION "${_TEMPLATE_EXT_DEFAULT_DESCRIPTION}" CACHE STRING
    "Extension description reported by sm exts info")
set(TEMPLATE_EXT_LOGTAG "${_TEMPLATE_EXT_DEFAULT_LOGTAG}" CACHE STRING
    "Extension log tag reported by sm exts info")
set(TEMPLATE_EXT_LICENSE "${_TEMPLATE_EXT_DEFAULT_LICENSE}" CACHE STRING
    "Extension license reported by sm exts info")

set(SM_SDK_DIR "" CACHE PATH "SourceMod source tree (contains public/ and sourcepawn/)")
set(HL2SDK_DIR "" CACHE PATH "hl2sdk-l4d2 source tree")
set(MMSOURCE_DIR "" CACHE PATH "metamod-source source tree")

# Keep single-config generators deterministic: an unset build type previously
# silently disabled optimization, Fortify and sanitizer-friendly debug info.
get_property(_template_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _template_multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING
        "Choose Release, RelWithDebInfo or Debug" FORCE)
    message(STATUS "CMAKE_BUILD_TYPE was empty; defaulting to RelWithDebInfo")
endif()

if(NOT TEMPLATE_CXX_STANDARD STREQUAL "20")
    message(FATAL_ERROR
        "TEMPLATE_CXX_STANDARD must be 20: the template uses std::jthread, "
        "std::span and std::expected; C++17 is not a supported configuration.")
endif()
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD "${TEMPLATE_CXX_STANDARD}")
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT TEMPLATE_ARCH MATCHES "^(native|32|64)$")
    message(FATAL_ERROR
        "TEMPLATE_ARCH must be native, 32 or 64 (got '${TEMPLATE_ARCH}')")
endif()
if(WIN32 AND TEMPLATE_BUILD_EXTENSION AND NOT TEMPLATE_ARCH STREQUAL "32")
    message(FATAL_ERROR
        "The Windows extension target currently supports the 32-bit L4D2 layout "
        "only (TEMPLATE_ARCH=32). Use the windows-l4d2-32 preset or build host "
        "tests with TEMPLATE_BUILD_EXTENSION=OFF.")
endif()
if(WIN32 AND NOT TEMPLATE_BUILD_EXTENSION AND NOT TEMPLATE_ARCH STREQUAL "native")
    message(FATAL_ERROR
        "Windows host-only builds currently require TEMPLATE_ARCH=native.")
endif()
if(WIN32 AND TEMPLATE_EXT_ENGINE_BINDING)
    message(FATAL_ERROR
        "TEMPLATE_EXT_ENGINE_BINDING is not yet supported by the Windows "
        "extension target; disable it for the first Windows functional build.")
endif()
if(TEMPLATE_EXT_CONVAR_BINDING AND NOT TEMPLATE_EXT_ENGINE_BINDING)
    message(FATAL_ERROR
        "TEMPLATE_EXT_CONVAR_BINDING=ON requires TEMPLATE_EXT_ENGINE_BINDING=ON "
        "(the ConVar binding is compiled into template_binding).")
endif()
if(TEMPLATE_LIFETIME_FULL AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "TEMPLATE_LIFETIME_FULL=ON requires a Clang compiler (Clang 23 strict profile).")
endif()

if(TEMPLATE_ARCH STREQUAL "32")
    add_compile_definitions(TEMPLATE_EXPECT_POINTER_BITS=32)
elseif(TEMPLATE_ARCH STREQUAL "64")
    add_compile_definitions(TEMPLATE_EXPECT_POINTER_BITS=64)
endif()

# Safety: global ISA flags make every function AVX2-only and crash old CPUs.
if(NOT TEMPLATE_ALLOW_UNSAFE_ISA_FLAGS)
    foreach(_flags_var CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_RELEASE
                       CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELWITHDEBINFO)
        if("${${_flags_var}}" MATCHES
           "-march=|-mtune=native|-mavx|-msse4|/arch:[Aa][Vv][Xx]|-Xclang[ \t]+-target-cpu|-Xclang[ \t]+-mllvm|-target-cpu")
            message(FATAL_ERROR
                "Unsafe global ISA flag in ${_flags_var}: '${${_flags_var}}'.\n"
                "Use per-function target attributes (docs/ISA.md); set "
                "TEMPLATE_ALLOW_UNSAFE_ISA_FLAGS=ON only if you really mean it.")
        endif()
    endforeach()
endif()
