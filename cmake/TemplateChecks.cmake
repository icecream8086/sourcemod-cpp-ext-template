include_guard(GLOBAL)

function(template_add_check_all)
    set(_template_test_targets "")
    foreach(_candidate IN ITEMS
            template_tests smoke_dispatch template_path_tests smoke_edge
            third_party_tests async_log_tests contract_tests worker_pool_tests
            scope_exit_tests build_info_tests template_gtest_smoke)
        if(TARGET ${_candidate})
            list(APPEND _template_test_targets ${_candidate})
        endif()
    endforeach()
    add_custom_target(check_all
        COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        DEPENDS ${_template_test_targets}
        COMMENT "Running host tests and all applicable template checks")
    foreach(_dep IN ITEMS check_isa verify check_glibc check_abi check_package)
        if(TARGET ${_dep})
            add_dependencies(check_all ${_dep})
        endif()
    endforeach()
endfunction()
