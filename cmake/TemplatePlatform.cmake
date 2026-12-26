include_guard(GLOBAL)

# Platform/architecture flags are applied per project target, never to the
# vendored gtest targets. Link flags are directory-wide because every
# executable must match the selected architecture.
set(TEMPLATE_TARGET_FLAGS "")
if(NOT _template_msvc_frontend)
    if(TEMPLATE_ARCH STREQUAL "32")
        set(TEMPLATE_TARGET_FLAGS "-m32")
    elseif(TEMPLATE_ARCH STREQUAL "64")
        set(TEMPLATE_TARGET_FLAGS "-m64")
    endif()
endif()
if(TEMPLATE_TARGET_FLAGS)
    add_link_options(${TEMPLATE_TARGET_FLAGS})
endif()

function(template_apply_arch_options target)
    if(_template_msvc_frontend)
        return()
    endif()
    if(TEMPLATE_TARGET_FLAGS)
        target_compile_options(${target} PRIVATE ${TEMPLATE_TARGET_FLAGS})
    endif()
endfunction()

function(template_apply_platform_options target)
    if(_template_msvc_frontend)
        return()
    endif()
    template_apply_arch_options(${target})
    # Baseline ISA: distro compilers may default to x86-64-v3 (AVX2). Force the
    # baseline path to stay VEX-free; per-function target attributes still
    # enable AVX2 inside the annotated function.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
        target_compile_options(${target} PRIVATE
            -mno-avx -mno-avx2 -mno-avx512f)
    endif()
endfunction()
