cmake_minimum_required(VERSION 3.20)

set(PERENNIS_BUILD_TARGET "arm" CACHE STRING "Build target: arm (.elf + .prx) or desktop (static lib)")

if(PERENNIS_BUILD_TARGET STREQUAL "arm" AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PerennisPluginToolchain.cmake" CACHE FILEPATH "")
endif()

project(perennis_plugins LANGUAGES C CXX)

set(PERENNIS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

if(PERENNIS_BUILD_TARGET STREQUAL "arm")
    if(NOT DEFINED PYTHON3_EXECUTABLE)
        find_program(PYTHON3_EXECUTABLE python3 REQUIRED)
    endif()
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PerennisPlugin.cmake")

    perennis_add_arm_plugin(plugin_gain
        OUTPUT_NAME gain
        MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/gain/plugin.json"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/gain/gain_plugin.cpp"
    )

    perennis_add_arm_plugin(plugin_filter
        OUTPUT_NAME filter
        MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/filter/plugin.json"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/filter/filter_plugin.cpp"
    )

    perennis_add_arm_plugin(plugin_delay
        OUTPUT_NAME delay
        MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/delay/plugin.json"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/delay/delay_plugin.cpp"
    )

    perennis_add_arm_plugin(plugin_reverb
        OUTPUT_NAME reverb
        MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/reverb/plugin.json"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/reverb/reverb_plugin.cpp"
    )

    perennis_add_arm_plugin(plugin_tesseract
        OUTPUT_NAME tesseract
        MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/tesseract/plugin.json"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tesseract/tesseract_plugin.cpp"
    )

    perennis_add_arm_plugin(plugin_mobius_phaser
        OUTPUT_NAME mobius_phaser
        MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/mobius_phaser/plugin.json"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mobius_phaser/mobius_phaser_plugin.cpp"
    )

    perennis_add_arm_plugin(plugin_sierpinski
        OUTPUT_NAME sierpinski
        MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/sierpinski/plugin.json"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/sierpinski/sierpinski_plugin.cpp"
    )
else()
    function(perennis_add_desktop_plugin_obj LIB_NAME SRC_FILE DESKTOP_SYM)
        add_library(${LIB_NAME} OBJECT "${SRC_FILE}")
        target_include_directories(${LIB_NAME} PRIVATE "${PERENNIS_ROOT}/sdk/include")
        target_compile_definitions(${LIB_NAME} PRIVATE PERENNIS_PLUGIN_DESKTOP_SYMBOL=${DESKTOP_SYM})
        target_compile_options(${LIB_NAME} PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
        set_target_properties(${LIB_NAME} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
    endfunction()

    perennis_add_desktop_plugin_obj(obj_plugin_gain          "${CMAKE_CURRENT_SOURCE_DIR}/gain/gain_plugin.cpp"                   perennis_desktop_entry_gain)
    perennis_add_desktop_plugin_obj(obj_plugin_filter        "${CMAKE_CURRENT_SOURCE_DIR}/filter/filter_plugin.cpp"               perennis_desktop_entry_filter)
    perennis_add_desktop_plugin_obj(obj_plugin_delay         "${CMAKE_CURRENT_SOURCE_DIR}/delay/delay_plugin.cpp"                 perennis_desktop_entry_delay)
    perennis_add_desktop_plugin_obj(obj_plugin_reverb        "${CMAKE_CURRENT_SOURCE_DIR}/reverb/reverb_plugin.cpp"               perennis_desktop_entry_reverb)
    perennis_add_desktop_plugin_obj(obj_plugin_tesseract     "${CMAKE_CURRENT_SOURCE_DIR}/tesseract/tesseract_plugin.cpp"         perennis_desktop_entry_tesseract)
    perennis_add_desktop_plugin_obj(obj_plugin_mobius_phaser "${CMAKE_CURRENT_SOURCE_DIR}/mobius_phaser/mobius_phaser_plugin.cpp" perennis_desktop_entry_mobius_phaser)
    perennis_add_desktop_plugin_obj(obj_plugin_sierpinski    "${CMAKE_CURRENT_SOURCE_DIR}/sierpinski/sierpinski_plugin.cpp"       perennis_desktop_entry_sierpinski)

    add_library(perennis_desktop_plugins STATIC
        $<TARGET_OBJECTS:obj_plugin_gain>
        $<TARGET_OBJECTS:obj_plugin_filter>
        $<TARGET_OBJECTS:obj_plugin_delay>
        $<TARGET_OBJECTS:obj_plugin_reverb>
        $<TARGET_OBJECTS:obj_plugin_tesseract>
        $<TARGET_OBJECTS:obj_plugin_mobius_phaser>
        $<TARGET_OBJECTS:obj_plugin_sierpinski>
    )
endif()
