include_guard(GLOBAL)

set(_template_msvc_frontend FALSE)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR
   CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    set(_template_msvc_frontend TRUE)
endif()

if(_template_msvc_frontend AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "The MSVC frontend is only supported through clang-cl (Clang 23). "
        "Use cmake/toolchains/clang-cl-strict.cmake on Windows.")
endif()
if(_template_msvc_frontend AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS "23.0")
    message(FATAL_ERROR
        "Windows host-only support requires Clang 23 clang-cl; found "
        "${CMAKE_CXX_COMPILER_VERSION}.")
endif()
if(_template_msvc_frontend AND TEMPLATE_LIFETIME_FULL)
    message(FATAL_ERROR
        "TEMPLATE_LIFETIME_FULL is currently supported only with the Linux "
        "clang++ strict wrapper; disable it in the Windows host preset.")
endif()

# clang-cl accepts the Clang warning options directly. Probe the required
# strict warnings before applying them so a weaker/misconfigured clang-cl
# cannot silently produce a non-strict Windows build.
set(_template_clang_cl_strict_flags
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    -Wnon-virtual-dtor -Woverloaded-virtual
    -Wdangling -Wdangling-gsl -Wreturn-stack-address
    -Warray-bounds -Warray-bounds-pointer-arithmetic
    -Wconditional-uninitialized
    -Wfunction-effects -Wlifetime-safety
    # clang-cl's -Wall enables the C-style missing-prototypes warning for C++
    # test helpers that intentionally live outside headers.
    -Wno-missing-prototypes
    # clang-cl's MSVC-compatibility warning presets differ from clang++:
    # -Wpedantic/-Wall pull in C++98 compatibility and struct-padding noise
    # that are not meaningful under -std:c++20.
    -Wno-c++98-compat -Wno-c++98-compat-pedantic -Wno-padded)
if(_template_msvc_frontend)
    include(CheckCXXCompilerFlag)
    foreach(_flag IN LISTS _template_clang_cl_strict_flags)
        string(MAKE_C_IDENTIFIER "TEMPLATE_FLAG_${_flag}" _flag_var)
        check_cxx_compiler_flag("${_flag}" "${_flag_var}")
        if(NOT ${_flag_var})
            message(FATAL_ERROR
                "clang-cl does not accept required strict flag '${_flag}'. "
                "Install Clang 23 (LLVM 23) and rebuild.")
        endif()
    endforeach()
    list(APPEND _template_clang_cl_strict_flags -fcf-protection=full)
endif()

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

function(template_warnings target)
    template_apply_platform_options(${target})
    if(_template_msvc_frontend)
        target_compile_options(${target} PRIVATE ${_template_clang_cl_strict_flags})
        if(TEMPLATE_WERROR)
            target_compile_options(${target} PRIVATE -Werror)
        else()
            # The strict wrapper already carries -Werror on Unix; append the
            # override after all other flags so TEMPLATE_WERROR=OFF is real.
            target_compile_options(${target} PRIVATE -Wno-error)
        endif()
        return()
    endif()

    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    if(TEMPLATE_WERROR)
        target_compile_options(${target} PRIVATE -Werror)
    else()
        target_compile_options(${target} PRIVATE -Wno-error)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # Verify STRICT_NONBLOCKING / STRICT_NONALLOCATING annotations on our
        # code; unsupported compilers see the macros expand to nothing.
        target_compile_options(${target} PRIVATE -Wfunction-effects)
        if(TEMPLATE_LIFETIME_FULL)
            target_compile_options(${target} PRIVATE
                "SHELL:-Xclang -flifetime-safety-inference -Xclang -fexperimental-lifetime-safety-tu-analysis")
        endif()
    endif()
endfunction()
