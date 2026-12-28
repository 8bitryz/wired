# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

add_library(lib_material_color_utilities STATIC)
add_library(tdesktop::lib_material_color_utilities ALIAS lib_material_color_utilities)

set(mcu_loc ${third_party_loc}/material-color-utilities)

set(mcu_sources
    cpp/blend/blend.cc
    cpp/blend/blend.h
    cpp/cam/cam.cc
    cpp/cam/cam.h
    cpp/cam/hct.cc
    cpp/cam/hct.h
    cpp/cam/hct_solver.cc
    cpp/cam/hct_solver.h
    cpp/cam/viewing_conditions.cc
    cpp/cam/viewing_conditions.h
    cpp/contrast/contrast.cc
    cpp/contrast/contrast.h
    cpp/dislike/dislike.cc
    cpp/dislike/dislike.h
    cpp/dynamiccolor/contrast_curve.h
    cpp/dynamiccolor/dynamic_color.cc
    cpp/dynamiccolor/dynamic_color.h
    cpp/dynamiccolor/dynamic_scheme.cc
    cpp/dynamiccolor/dynamic_scheme.h
    cpp/dynamiccolor/material_dynamic_colors.cc
    cpp/dynamiccolor/material_dynamic_colors.h
    cpp/dynamiccolor/tone_delta_pair.h
    cpp/dynamiccolor/variant.h
    cpp/palettes/core.h
    cpp/palettes/tones.cc
    cpp/palettes/tones.h
    cpp/quantize/celebi.cc
    cpp/quantize/celebi.h
    cpp/quantize/lab.cc
    cpp/quantize/lab.h
    cpp/quantize/wsmeans.cc
    cpp/quantize/wsmeans.h
    cpp/quantize/wu.cc
    cpp/quantize/wu.h
    cpp/scheme/scheme_content.cc
    cpp/scheme/scheme_content.h
    cpp/scheme/scheme_expressive.cc
    cpp/scheme/scheme_expressive.h
    cpp/scheme/scheme_fidelity.cc
    cpp/scheme/scheme_fidelity.h
    cpp/scheme/scheme_fruit_salad.cc
    cpp/scheme/scheme_fruit_salad.h
    cpp/scheme/scheme_monochrome.cc
    cpp/scheme/scheme_monochrome.h
    cpp/scheme/scheme_neutral.cc
    cpp/scheme/scheme_neutral.h
    cpp/scheme/scheme_rainbow.cc
    cpp/scheme/scheme_rainbow.h
    cpp/scheme/scheme_tonal_spot.cc
    cpp/scheme/scheme_tonal_spot.h
    cpp/scheme/scheme_vibrant.cc
    cpp/scheme/scheme_vibrant.h
    cpp/score/score.cc
    cpp/score/score.h
    cpp/temperature/temperature_cache.cc
    cpp/temperature/temperature_cache.h
    cpp/utils/utils.cc
    cpp/utils/utils.h
)

if (WIREDGRAM_STANDALONE_TESTS)
    foreach (src IN LISTS mcu_sources)
        target_sources(lib_material_color_utilities PRIVATE "${mcu_loc}/${src}")
    endforeach()
    target_compile_features(lib_material_color_utilities PUBLIC cxx_std_17)
else()
    init_target(lib_material_color_utilities "(external)")
    nice_target_sources(lib_material_color_utilities ${mcu_loc}
    PRIVATE
        ${mcu_sources}
    )
    target_compile_features(lib_material_color_utilities PUBLIC cxx_std_17)
endif()

target_include_directories(lib_material_color_utilities SYSTEM
PUBLIC
    ${mcu_loc}
)

if (MSVC)
    add_library(lib_material_color_utilities_warnings_off INTERFACE)
    target_compile_options(lib_material_color_utilities_warnings_off
    INTERFACE
        /W0
        /WX-
    )
    target_link_libraries(lib_material_color_utilities
    PRIVATE
        lib_material_color_utilities_warnings_off
    )
else()
    target_compile_options(lib_material_color_utilities PRIVATE -w)
endif()

if (NOT WIN32 AND NOT APPLE)
    target_link_libraries(lib_material_color_utilities PUBLIC m)
endif()
