# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

cmake_minimum_required(VERSION 3.25...3.31)

project(WiredGramTests LANGUAGES C CXX)

set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

enable_testing()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
find_package(Qt6 QUIET COMPONENTS Svg)
find_package(ZLIB REQUIRED)

get_filename_component(telegram_loc "${CMAKE_CURRENT_SOURCE_DIR}/../../.." REALPATH)
get_filename_component(src_loc "${telegram_loc}/SourceFiles" REALPATH)
get_filename_component(third_party_loc "${telegram_loc}/ThirdParty" REALPATH)

set(WIREDGRAM_STANDALONE_TESTS TRUE)

add_library(wiredgram_standalone_base STATIC
    wiredgram_standalone_assert.cpp
)
target_compile_features(wiredgram_standalone_base PUBLIC cxx_std_20)
target_include_directories(wiredgram_standalone_base
PUBLIC
    ${src_loc}
)
target_include_directories(wiredgram_standalone_base SYSTEM
PUBLIC
    ${telegram_loc}/lib_base
    ${telegram_loc}/lib_rpl
    ${telegram_loc}/ThirdParty/GSL/include
)
target_link_libraries(wiredgram_standalone_base
PUBLIC
    Qt6::Core
)

if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(wiredgram_standalone_base
    PUBLIC
        $<$<COMPILE_LANGUAGE:CXX>:-Wall>
        $<$<COMPILE_LANGUAGE:CXX>:-Wextra>
        $<$<COMPILE_LANGUAGE:CXX>:-Werror>
        $<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-parameter>
        $<$<COMPILE_LANGUAGE:CXX>:-Wno-switch>
        $<$<COMPILE_LANGUAGE:CXX>:-Wno-missing-field-initializers>
        $<$<COMPILE_LANGUAGE:CXX>:-Wno-sign-compare>
        $<$<COMPILE_LANGUAGE:CXX>:-Wno-deprecated>
    )
elseif (MSVC)
    target_compile_options(wiredgram_standalone_base
    PUBLIC
        $<$<COMPILE_LANGUAGE:CXX>:/W4>
        $<$<COMPILE_LANGUAGE:CXX>:/WX>
    )
endif()

include(${telegram_loc}/cmake/lib_material_color_utilities.cmake)
include(${telegram_loc}/cmake/wiredgram_core.cmake)
include(${telegram_loc}/cmake/wiredgram_tests.cmake)
