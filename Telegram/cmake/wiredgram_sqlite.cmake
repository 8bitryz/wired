# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

if (TARGET wiredgram_sqlite)
    return()
endif()

add_library(wiredgram_sqlite STATIC)
add_library(tdesktop::wiredgram_sqlite ALIAS wiredgram_sqlite)

get_filename_component(
    wiredgram_sqlite_loc
    "${CMAKE_CURRENT_LIST_DIR}/../ThirdParty/sqlite"
    REALPATH
)

if (NOT WIREDGRAM_STANDALONE_TESTS)
    init_non_host_target(wiredgram_sqlite "(external)")
    nice_target_sources(wiredgram_sqlite ${wiredgram_sqlite_loc}
    PRIVATE
        sqlite3.c
        sqlite3.h
    )
else()
    target_sources(wiredgram_sqlite
    PRIVATE
        ${wiredgram_sqlite_loc}/sqlite3.c
        ${wiredgram_sqlite_loc}/sqlite3.h
    )
endif()

target_include_directories(wiredgram_sqlite SYSTEM
PUBLIC
    ${wiredgram_sqlite_loc}
)

target_compile_definitions(wiredgram_sqlite
PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_DQS=0
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_DEFAULT_WAL_SYNCHRONOUS=1
    SQLITE_DEFAULT_FOREIGN_KEYS=1
    SQLITE_OMIT_LOAD_EXTENSION=1
    SQLITE_OMIT_DEPRECATED=1
)

if (NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(wiredgram_sqlite PUBLIC Threads::Threads)
    if (NOT APPLE)
        target_link_libraries(wiredgram_sqlite PUBLIC m)
    endif()
endif()

if (MSVC)
    add_library(wiredgram_sqlite_warnings_off INTERFACE)
    target_compile_options(wiredgram_sqlite_warnings_off
    INTERFACE
        /W0
        /WX-
    )
    target_link_libraries(wiredgram_sqlite
    PRIVATE
        wiredgram_sqlite_warnings_off
    )
else()
    target_compile_options(wiredgram_sqlite PRIVATE -w)
endif()
