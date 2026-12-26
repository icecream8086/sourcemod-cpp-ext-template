include_guard(GLOBAL)

set(TEMPLATE_SUPPORTED_SANITIZERS
    address undefined integer float-divide-by-zero float-cast-overflow
    implicit-conversion implicit-integer-sign-change implicit-signed-integer-truncation
    implicit-unsigned-integer-truncation unsigned-integer-overflow
    nullability leak thread memory fuzzer fuzzer-no-link coverage)

function(template_initialize_hardening)
    if(NOT "${TEMPLATE_SANITIZE}" STREQUAL "")
        if(_template_msvc_frontend)
            message(FATAL_ERROR
                "TEMPLATE_SANITIZE is not supported by the Windows host-only build yet.")
        endif()
        message(STATUS "Host sanitizers enabled: ${TEMPLATE_SANITIZE}")
        string(REPLACE "," ";" _sanitizers "${TEMPLATE_SANITIZE}")
        foreach(_sanitizer IN LISTS _sanitizers)
            if(NOT _sanitizer IN_LIST TEMPLATE_SUPPORTED_SANITIZERS)
                message(FATAL_ERROR
                    "Unknown TEMPLATE_SANITIZE entry '${_sanitizer}'. "
                    "Allowed: ${TEMPLATE_SUPPORTED_SANITIZERS}")
            endif()
        endforeach()
        if(TEMPLATE_STATIC_LIBSTDCXX)
            message(STATUS "Sanitizers require shared libstdc++; forcing TEMPLATE_STATIC_LIBSTDCXX=OFF")
            set(TEMPLATE_STATIC_LIBSTDCXX OFF CACHE BOOL
                "Link libstdc++ statically (recommended for game extensions)" FORCE)
        endif()
        add_compile_options(-fsanitize=${TEMPLATE_SANITIZE} -fno-omit-frame-pointer
            -fno-sanitize-recover=all)
        add_link_options(-fsanitize=${TEMPLATE_SANITIZE})
    endif()

    # Fortified libc calls are only meaningful in optimized, non-sanitized
    # builds. Use a generator expression so multi-config generators work too.
    if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU"
       AND TEMPLATE_SANITIZE STREQUAL "")
        add_compile_definitions("$<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:_FORTIFY_SOURCE=3>")
    endif()
endfunction()
