# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

include(${CMAKE_CURRENT_LIST_DIR}/wiredgram_sqlite.cmake)

add_library(wiredgram_core STATIC)
add_library(tdesktop::wiredgram_core ALIAS wiredgram_core)

set(wiredgram_core_sources
    wiredgram/wiredgram_account_safety.cpp
    wiredgram/wiredgram_account_safety.h
    wiredgram/wiredgram_files.cpp
    wiredgram/wiredgram_files.h
    wiredgram/wiredgram_local_database.cpp
    wiredgram/wiredgram_local_database.h
    wiredgram/wiredgram_material_you_palette.cpp
    wiredgram/wiredgram_material_you_palette.h
    wiredgram/wiredgram_profile_paths.cpp
    wiredgram/wiredgram_profile_paths.h
    wiredgram/wiredgram_settings.cpp
    wiredgram/wiredgram_settings.h
)

if (WIREDGRAM_STANDALONE_TESTS)
    foreach (src IN LISTS wiredgram_core_sources)
        target_sources(wiredgram_core PRIVATE "${src_loc}/${src}")
    endforeach()
    target_include_directories(wiredgram_core
    PUBLIC
        ${src_loc}
    )
    target_link_libraries(wiredgram_core
    PUBLIC
        wiredgram_standalone_base
    PRIVATE
        tdesktop::wiredgram_sqlite
        tdesktop::lib_material_color_utilities
    )
else()
    init_non_host_target(wiredgram_core)
    nice_target_sources(wiredgram_core ${src_loc}
    PRIVATE
        ${wiredgram_core_sources}
    )
    target_include_directories(wiredgram_core
    PUBLIC
        ${src_loc}
    )
    target_link_libraries(wiredgram_core
    PUBLIC
        desktop-app::lib_base
    PRIVATE
        tdesktop::wiredgram_sqlite
        tdesktop::lib_material_color_utilities
    )
endif()
