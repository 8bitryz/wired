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
    wiredgram/wiredgram_archive_manager.cpp
    wiredgram/wiredgram_archive_manager.h
    wiredgram/wiredgram_deleted_archive.cpp
    wiredgram/wiredgram_deleted_archive.h
    wiredgram/wiredgram_edit_history.cpp
    wiredgram/wiredgram_edit_history.h
    wiredgram/wiredgram_expiring_media.cpp
    wiredgram/wiredgram_expiring_media.h
    wiredgram/wiredgram_files.cpp
    wiredgram/wiredgram_files.h
    wiredgram/wiredgram_ghost_mode.cpp
    wiredgram/wiredgram_ghost_mode.h
    wiredgram/wiredgram_hidden_participants.cpp
    wiredgram/wiredgram_hidden_participants.h
    wiredgram/wiredgram_hidden_participants_persistence.cpp
    wiredgram/wiredgram_hidden_participants_persistence.h
    wiredgram/wiredgram_icon_pack_archive.cpp
    wiredgram/wiredgram_icon_pack_archive.h
    wiredgram/wiredgram_icon_pack_bridge.cpp
    wiredgram/wiredgram_icon_pack_bridge.h
    wiredgram/wiredgram_icon_pack_manager.cpp
    wiredgram/wiredgram_icon_pack_manager.h
    wiredgram/wiredgram_local_database.cpp
    wiredgram/wiredgram_local_database.h
    wiredgram/wiredgram_local_premium.cpp
    wiredgram/wiredgram_local_premium.h
    wiredgram/wiredgram_material_you_controller.cpp
    wiredgram/wiredgram_material_you_controller.h
    wiredgram/wiredgram_material_you_palette.cpp
    wiredgram/wiredgram_material_you_palette.h
    wiredgram/wiredgram_material_you_settings.cpp
    wiredgram/wiredgram_material_you_settings.h
    wiredgram/wiredgram_os_appearance.cpp
    wiredgram/wiredgram_os_appearance.h
    wiredgram/wiredgram_profile_paths.cpp
    wiredgram/wiredgram_profile_paths.h
    wiredgram/wiredgram_registration_date.cpp
    wiredgram/wiredgram_registration_date.h
    wiredgram/wiredgram_settings.cpp
    wiredgram/wiredgram_settings.h
    wiredgram/wiredgram_wallpaper_seed.cpp
    wiredgram/wiredgram_wallpaper_seed.h
)

if (WIREDGRAM_STANDALONE_TESTS)
    foreach (src IN LISTS wiredgram_core_sources)
        target_sources(wiredgram_core PRIVATE "${src_loc}/${src}")
    endforeach()
    target_sources(wiredgram_core
    PRIVATE
        "${src_loc}/wiredgram/wiredgram_os_appearance_stub.cpp"
        "${src_loc}/wiredgram/wiredgram_wallpaper_seed_stub.cpp"
    )
    target_include_directories(wiredgram_core
    PUBLIC
        ${src_loc}
    )
    target_link_libraries(wiredgram_core
    PUBLIC
        wiredgram_standalone_base
    PRIVATE
        Qt6::Gui
        tdesktop::wiredgram_sqlite
        tdesktop::lib_material_color_utilities
        ZLIB::ZLIB
    )
else()
    init_non_host_target(wiredgram_core)
    nice_target_sources(wiredgram_core ${src_loc}
    PRIVATE
        ${wiredgram_core_sources}
        wiredgram/wiredgram_wallpaper_seed_crl.cpp
    )
    if (WIN32)
        nice_target_sources(wiredgram_core ${src_loc}
        PRIVATE
            wiredgram/wiredgram_os_appearance_win.cpp
            wiredgram/wiredgram_wallpaper_seed_win.cpp
        )
        target_link_libraries(wiredgram_core
        PRIVATE
            desktop-app::lib_crl
        )
    elseif (APPLE)
        nice_target_sources(wiredgram_core ${src_loc}
        PRIVATE
            wiredgram/wiredgram_os_appearance_mac.mm
            wiredgram/wiredgram_wallpaper_seed_mac.mm
        )
        target_link_libraries(wiredgram_core
        PRIVATE
            desktop-app::lib_crl
        )
    else()
        nice_target_sources(wiredgram_core ${src_loc}
        PRIVATE
            wiredgram/wiredgram_os_appearance_linux.cpp
            wiredgram/wiredgram_wallpaper_seed_linux.cpp
        )
        target_link_libraries(wiredgram_core
        PRIVATE
            desktop-app::lib_crl
            desktop-app::external_glib
        )
    endif()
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
        desktop-app::external_zlib
    )
endif()
