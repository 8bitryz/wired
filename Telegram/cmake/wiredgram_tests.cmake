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

wiredgram_add_unit_test(test_wiredgram_hidden_participants
    SOURCES
        wiredgram/tests/test_wiredgram_hidden_participants.cpp
)

wiredgram_add_unit_test(test_wiredgram_hidden_participants_persistence
    SOURCES
        wiredgram/tests/test_wiredgram_hidden_participants_persistence.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_icon_seam
    SOURCES
        wiredgram/tests/test_wiredgram_icon_seam.cpp
    STANDALONE_LIBS
        Qt6::Gui
        Qt6::Widgets
    FULL_LIBS
        desktop-app::lib_ui
)

wiredgram_add_unit_test(test_wiredgram_icon_packs
    SOURCES
        wiredgram/tests/test_wiredgram_icon_packs.cpp
    STANDALONE_LIBS
        Qt6::Gui
        ZLIB::ZLIB
    FULL_LIBS
        Qt6::Gui
        desktop-app::external_zlib
)

wiredgram_add_unit_test(test_wiredgram_icon_runtime
    SOURCES
        wiredgram/wiredgram_icon_pack_runtime.cpp
        wiredgram/wiredgram_icon_pack_runtime.h
        wiredgram/wiredgram_icon_pack_preview.cpp
        wiredgram/tests/test_wiredgram_icon_runtime.cpp
    STANDALONE_LIBS
        Qt6::Gui
        Qt6::Widgets
        ZLIB::ZLIB
    FULL_LIBS
        desktop-app::lib_ui
        desktop-app::external_zlib
)
set_target_properties(test_wiredgram_icon_runtime PROPERTIES AUTORCC ON)
target_sources(test_wiredgram_icon_runtime
PRIVATE
    ${src_loc}/../Resources/qrc/telegram/wiredgram_icon_packs.qrc
)

wiredgram_add_unit_test(test_wiredgram_icon_pack_preview
    SOURCES
        wiredgram/wiredgram_icon_pack_preview.cpp
        wiredgram/wiredgram_icon_pack_preview.h
        wiredgram/wiredgram_icon_pack_runtime.cpp
        wiredgram/wiredgram_icon_pack_runtime.h
        wiredgram/tests/test_wiredgram_icon_pack_preview.cpp
    STANDALONE_LIBS
        Qt6::Gui
        Qt6::Widgets
        ZLIB::ZLIB
    FULL_LIBS
        desktop-app::lib_ui
        desktop-app::external_zlib
)
set_target_properties(test_wiredgram_icon_pack_preview PROPERTIES AUTORCC ON)
target_sources(test_wiredgram_icon_pack_preview
PRIVATE
    ${src_loc}/../Resources/qrc/telegram/wiredgram_icon_packs.qrc
)

wiredgram_add_unit_test(test_wiredgram_icon_pack_manager_ui
    SOURCES
        wiredgram/wiredgram_icon_pack_preview.cpp
        wiredgram/wiredgram_icon_pack_preview.h
        wiredgram/wiredgram_icon_pack_runtime.cpp
        wiredgram/wiredgram_icon_pack_runtime.h
        wiredgram/tests/test_wiredgram_icon_pack_manager_ui.cpp
    STANDALONE_LIBS
        Qt6::Gui
        Qt6::Widgets
        ZLIB::ZLIB
    FULL_LIBS
        desktop-app::lib_ui
        desktop-app::external_zlib
)
set_target_properties(test_wiredgram_icon_pack_manager_ui PROPERTIES AUTORCC ON)
target_sources(test_wiredgram_icon_pack_manager_ui
PRIVATE
    ${src_loc}/../Resources/qrc/telegram/wiredgram_icon_packs.qrc
)

foreach(runtime_test IN ITEMS test_wiredgram_icon_runtime test_wiredgram_icon_pack_preview test_wiredgram_icon_pack_manager_ui)
    if (WIREDGRAM_STANDALONE_TESTS)
        target_include_directories(${runtime_test} PRIVATE ${telegram_loc}/lib_lottie)
        target_sources(${runtime_test} PRIVATE ${telegram_loc}/lib_lottie/lottie/lottie_icon_override.cpp)
    else()
        target_link_libraries(${runtime_test} PRIVATE desktop-app::lib_lottie)
    endif()
endforeach()

foreach(icon_test IN ITEMS test_wiredgram_icon_seam test_wiredgram_icon_runtime test_wiredgram_icon_pack_preview test_wiredgram_icon_pack_manager_ui)
    if (WIREDGRAM_STANDALONE_TESTS)
        target_sources(${icon_test}
        PRIVATE
            ${telegram_loc}/lib_base/base/algorithm.cpp
            ${telegram_loc}/lib_ui/ui/style/style_core_icon_mask_ops.cpp
            ${telegram_loc}/lib_ui/ui/style/style_core_icon.cpp
            ${telegram_loc}/lib_ui/ui/style/style_core_color.cpp
            ${telegram_loc}/lib_ui/ui/image/svg_safety.cpp
            ${src_loc}/wiredgram/tests/wiredgram_icon_seam_host_support.cpp
        )
        target_precompile_headers(${icon_test}
        PRIVATE
            ${src_loc}/wiredgram/tests/wiredgram_icon_seam_pch.h
        )
        target_include_directories(${icon_test} SYSTEM
        PRIVATE
            ${telegram_loc}/lib_ui
            ${telegram_loc}/lib_crl
            ${src_loc}/wiredgram/tests/stubs
        )
        if (TARGET Qt6::Svg)
            target_compile_definitions(${icon_test} PRIVATE WIREDGRAM_HAS_QT_SVG=1)
            target_link_libraries(${icon_test} PRIVATE Qt6::Svg)
        else()
            target_include_directories(${icon_test} SYSTEM PRIVATE
                ${src_loc}/wiredgram/tests/svg_stub
            )
        endif()
    elseif (NOT DESKTOP_APP_USE_PACKAGED
        AND TARGET Qt${QT_VERSION_MAJOR}::QOffscreenIntegrationPlugin_init
        AND TARGET Qt${QT_VERSION_MAJOR}::QOffscreenIntegrationPlugin)
        target_link_libraries(${icon_test}
        PRIVATE
            $<TARGET_OBJECTS:Qt${QT_VERSION_MAJOR}::QOffscreenIntegrationPlugin_init>
            $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::QOffscreenIntegrationPlugin>
            desktop-app::external_qt
        )
    endif()
endforeach()

wiredgram_add_unit_test(test_wiredgram_solar_pack
    SOURCES
        wiredgram/tests/test_wiredgram_solar_pack.cpp
    STANDALONE_LIBS
        Qt6::Gui
        ZLIB::ZLIB
    FULL_LIBS
        desktop-app::lib_ui
        desktop-app::external_zlib
)
set_target_properties(test_wiredgram_solar_pack PROPERTIES AUTORCC ON)
target_sources(test_wiredgram_solar_pack
PRIVATE
    ${src_loc}/../Resources/qrc/telegram/wiredgram_icon_packs.qrc
)
if (WIREDGRAM_STANDALONE_TESTS)
    target_sources(test_wiredgram_solar_pack
    PRIVATE
        ${telegram_loc}/lib_ui/ui/image/svg_safety.cpp
    )
    target_compile_definitions(test_wiredgram_solar_pack
    PRIVATE
        WIREDGRAM_STANDALONE_SOLAR_TEST=1
    )
    target_include_directories(test_wiredgram_solar_pack SYSTEM
    PRIVATE
        ${telegram_loc}/lib_ui
    )
    if (TARGET Qt6::Svg)
        target_compile_definitions(test_wiredgram_solar_pack
        PRIVATE
            WIREDGRAM_HAS_QT_SVG=1
        )
        target_link_libraries(test_wiredgram_solar_pack PRIVATE Qt6::Svg)
    endif()
elseif (TARGET Qt${QT_VERSION_MAJOR}::Svg)
    target_compile_definitions(test_wiredgram_solar_pack
    PRIVATE
        WIREDGRAM_HAS_QT_SVG=1
    )
    target_link_libraries(test_wiredgram_solar_pack PRIVATE Qt${QT_VERSION_MAJOR}::Svg)
endif()

wiredgram_add_unit_test(test_wiredgram_account_safety
    SOURCES
        wiredgram/tests/test_wiredgram_account_safety.cpp
)

wiredgram_add_unit_test(test_wiredgram_archive_manager
    SOURCES
        wiredgram/tests/test_wiredgram_archive_manager.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_deleted_archive
    SOURCES
        wiredgram/tests/test_wiredgram_deleted_archive.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_edit_history
    SOURCES
        wiredgram/tests/test_wiredgram_edit_history.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_expiring_media
    SOURCES
        wiredgram/tests/test_wiredgram_expiring_media.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_ghost_mode
    SOURCES
        wiredgram/tests/test_wiredgram_ghost_mode.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_local_db
    SOURCES
        wiredgram/tests/test_wiredgram_local_db.cpp
    EXTRA_LIBS
        tdesktop::wiredgram_sqlite
)

wiredgram_add_unit_test(test_wiredgram_local_premium
    SOURCES
        wiredgram/tests/test_wiredgram_local_premium.cpp
)

wiredgram_add_unit_test(test_wiredgram_material_you_lifecycle
    SOURCES
        wiredgram/tests/test_wiredgram_material_you_lifecycle.cpp
)

wiredgram_add_unit_test(test_wiredgram_material_you_palette
    SOURCES
        wiredgram/tests/test_wiredgram_material_you_palette.cpp
    DEFINITIONS
        WIREDGRAM_TELEGRAM_ROOT="${src_loc}/.."
)

wiredgram_add_unit_test(test_wiredgram_material_you_service
    SOURCES
        wiredgram/tests/test_wiredgram_material_you_service.cpp
)

wiredgram_add_unit_test(test_wiredgram_profile_paths
    SOURCES
        wiredgram/tests/test_wiredgram_profile_paths.cpp
)

wiredgram_add_unit_test(test_wiredgram_registration_date
    SOURCES
        wiredgram/tests/test_wiredgram_registration_date.cpp
)

wiredgram_add_unit_test(test_wiredgram_settings
    SOURCES
        wiredgram/tests/test_wiredgram_settings.cpp
)

wiredgram_add_unit_test(test_wiredgram_wallpaper_seed
    SOURCES
        wiredgram/tests/test_wiredgram_wallpaper_seed.cpp
    STANDALONE_LIBS
        Qt6::Gui
    FULL_LIBS
        Qt6::Gui
)

if (NOT WIREDGRAM_STANDALONE_TESTS)
    target_compile_definitions(test_wiredgram_wallpaper_seed PRIVATE WIREDGRAM_TEST_CRL)
    target_link_libraries(test_wiredgram_wallpaper_seed PRIVATE desktop-app::lib_crl)
endif()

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
