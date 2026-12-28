# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

set(WIREDGRAM_TEST_TARGETS)

function(wiredgram_add_unit_test target_name)
    cmake_parse_arguments(
        WG_TEST
        ""
        ""
        "SOURCES;EXTRA_LIBS;STANDALONE_LIBS;FULL_LIBS;DEFINITIONS"
        ${ARGN}
    )

    add_executable(${target_name})

    if (WIREDGRAM_STANDALONE_TESTS)
        target_sources(${target_name}
        PRIVATE
            ${src_loc}/tests/test_named_checks.hpp
        )
        foreach (src IN LISTS WG_TEST_SOURCES)
            target_sources(${target_name} PRIVATE "${src_loc}/${src}")
        endforeach()
        target_include_directories(${target_name}
        PRIVATE
            ${src_loc}
        )
        target_link_libraries(${target_name}
        PRIVATE
            tdesktop::wiredgram_core
            wiredgram_standalone_base
            ${WG_TEST_EXTRA_LIBS}
            ${WG_TEST_STANDALONE_LIBS}
        )
        add_test(NAME ${target_name} COMMAND ${target_name})
    else()
        init_non_host_target(${target_name} "(tests)")
        nice_target_sources(${target_name} ${src_loc}
        PRIVATE
            tests/test_named_checks.hpp
            ${WG_TEST_SOURCES}
        )
        target_include_directories(${target_name}
        PRIVATE
            ${src_loc}
        )
        target_link_libraries(${target_name}
        PRIVATE
            tdesktop::wiredgram_core
            desktop-app::lib_base
            ${WG_TEST_EXTRA_LIBS}
            ${WG_TEST_FULL_LIBS}
        )
        set_target_properties(${target_name} PROPERTIES
            EXCLUDE_FROM_ALL TRUE
            EXCLUDE_FROM_DEFAULT_BUILD TRUE
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${target_name}
        )
    endif()

    if (WG_TEST_DEFINITIONS)
        target_compile_definitions(${target_name} PRIVATE ${WG_TEST_DEFINITIONS})
    endif()

    set(_targets "${WIREDGRAM_TEST_TARGETS}")
    list(APPEND _targets "${target_name}")
    set(WIREDGRAM_TEST_TARGETS "${_targets}" PARENT_SCOPE)
endfunction()

wiredgram_add_unit_test(test_wiredgram_harness
    SOURCES
        wiredgram/tests/test_wiredgram_harness.cpp
)

wiredgram_add_unit_test(test_wiredgram_account_safety
    SOURCES
        wiredgram/tests/test_wiredgram_account_safety.cpp
)

wiredgram_add_unit_test(test_wiredgram_local_db
    SOURCES
        wiredgram/tests/test_wiredgram_local_db.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_material_you_palette
    SOURCES
        wiredgram/tests/test_wiredgram_material_you_palette.cpp
    DEFINITIONS
        WIREDGRAM_TELEGRAM_ROOT="${src_loc}/.."
)

wiredgram_add_unit_test(test_wiredgram_profile_paths
    SOURCES
        wiredgram/tests/test_wiredgram_profile_paths.cpp
)

wiredgram_add_unit_test(test_wiredgram_settings
    SOURCES
        wiredgram/tests/test_wiredgram_settings.cpp
)

add_custom_target(wiredgram_tests
    DEPENDS ${WIREDGRAM_TEST_TARGETS}
)

set(_wiredgram_run_commands)
foreach (_test_target IN LISTS WIREDGRAM_TEST_TARGETS)
    list(APPEND _wiredgram_run_commands COMMAND $<TARGET_FILE:${_test_target}>)
endforeach()

add_custom_target(run_wiredgram_tests
    ${_wiredgram_run_commands}
    DEPENDS wiredgram_tests
    USES_TERMINAL
    COMMENT "Running WiredGram unit tests"
)

if (NOT WIREDGRAM_STANDALONE_TESTS)
    set_target_properties(wiredgram_tests run_wiredgram_tests PROPERTIES
        FOLDER "(tests)"
        EXCLUDE_FROM_ALL TRUE
        EXCLUDE_FROM_DEFAULT_BUILD TRUE
    )
endif()
