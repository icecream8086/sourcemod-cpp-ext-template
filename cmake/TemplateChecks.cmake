include_guard(GLOBAL)

function(template_add_check_all)
    set(_template_test_targets "")
    foreach(_candidate IN ITEMS
            template_tests smoke_dispatch template_path_tests smoke_edge
            third_party_tests async_log_tests contract_tests worker_pool_tests
            strong_type_tests scope_exit_tests protocol_kernel_tests
            shell_session_tests log_sink_core_tests composite_sink_tests
            sourcemod_log_sink_host_tests convar_tests convar_binding_host_tests
            template_hot_tests
            ingress_runtime_tests ingress_public_header_tests
            host_callback_provider_tests ingress_vertical_host_tests
            build_info_tests template_gtest_smoke template_interaction_tests
            safetyhook_provider_tests safetyhook_provider_u32_tests
            safetyhook_provider_void_ptr_tests l4d2_reference_data_tests
            l4d2_take_damage_reference_tests ingress_vertical_slice_tests)
        if(TARGET ${_candidate})
            list(APPEND _template_test_targets ${_candidate})
        endif()
    endforeach()

    if(BUILD_TESTING)
        # clang-tidy gates: each scope reads the configured compile database
        # and cross-checks docs/architecture/TIDY-COVERAGE.json. A missing
        # clang-tidy binary is a hard, explicit error in run_clang_tidy.py;
        # the targets are always created so a missing tool cannot be mistaken
        # for "no check needed".
        find_program(TEMPLATE_CLANG_TIDY NAMES clang-tidy)
        set(_template_tidy_tool "")
        if(TEMPLATE_CLANG_TIDY)
            set(_template_tidy_tool --clang-tidy "${TEMPLATE_CLANG_TIDY}")
        endif()
        set(_template_tidy_script
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_clang_tidy.py")
        if(NOT Python3_EXECUTABLE)
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
            set(_template_tidy_script
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_clang_tidy.py")
        endif()
        add_custom_target(check_tidy_host
            COMMAND ${_template_tidy_script}
                    --scope host --build-dir "${CMAKE_BINARY_DIR}" ${_template_tidy_tool}
            WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
            COMMENT "Running clang-tidy for the host scope (warnings are errors)")
        if(TARGET template_binding)
            add_custom_target(check_tidy_binding
                COMMAND ${_template_tidy_script}
                        --scope binding --build-dir "${CMAKE_BINARY_DIR}" ${_template_tidy_tool}
                WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                COMMENT "Running clang-tidy for the binding/extension scope (warnings are errors)")
        endif()
        if(TARGET template_ingress_safetyhook AND TEMPLATE_EXT_HOOK_SDK)
            add_custom_target(check_tidy_hook
                COMMAND ${_template_tidy_script}
                        --scope hook --build-dir "${CMAKE_BINARY_DIR}" ${_template_tidy_tool}
                WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                COMMENT "Running clang-tidy for the hook/L4D2 scope (warnings are errors)")
        endif()
    endif()

    add_custom_target(check_all
        COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        DEPENDS ${_template_test_targets}
        COMMENT "Running host tests and all applicable template checks")
    foreach(_dep IN ITEMS check_isa verify check_glibc check_abi check_package
                              check_tidy_host check_tidy_binding check_tidy_hook)
        if(TARGET ${_dep})
            add_dependencies(check_all ${_dep})
        endif()
    endforeach()
endfunction()
