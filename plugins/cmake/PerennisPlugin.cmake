# Reusable CMake macro for building a Perennis native ARM Cortex-M7 plugin (.elf -> .prx)

function(perennis_add_arm_plugin TARGET_NAME)
    cmake_parse_arguments(ARG "" "MANIFEST;OUTPUT_NAME" "SOURCES" ${ARGN})
    if(NOT ARG_OUTPUT_NAME)
        set(ARG_OUTPUT_NAME "${TARGET_NAME}")
    endif()

    set(PLUGIN_LDS "${PERENNIS_ROOT}/sdk/linker/perennis_plugin_stm32h750.ld")
    set(PKG_TOOL "${PERENNIS_ROOT}/tools/perennis-pkg/perennis_pkg.py")

    add_executable(${TARGET_NAME} ${ARG_SOURCES})

    target_include_directories(${TARGET_NAME} PRIVATE
        "${PERENNIS_ROOT}/sdk/include"
    )

    target_compile_definitions(${TARGET_NAME} PRIVATE
        PERENNIS_PLUGIN_ARM_TARGET=1
    )

    set_target_properties(${TARGET_NAME} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED YES
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        SUFFIX ".elf"
        OUTPUT_NAME "${ARG_OUTPUT_NAME}"
        LINK_DEPENDS "${PLUGIN_LDS}"
    )

    target_compile_options(${TARGET_NAME} PRIVATE
        -mcpu=cortex-m7
        -mthumb
        -mfpu=fpv5-d16
        -mfloat-abi=hard
        -O3
        -Wall
        -Wextra
        -ffunction-sections
        -fdata-sections
        -fno-exceptions
        -fno-rtti
        -fno-threadsafe-statics
        -fno-use-cxa-atexit
        -fno-unwind-tables
        -fsingle-precision-constant
    )

    # Standalone fixed-overlay link: NO startup files, NO libDaisy, NO heap/syscalls.
    # Only minimal libm / libgcc / libc_nano functions actually referenced by DSP math.
    target_link_options(${TARGET_NAME} PRIVATE
        -mcpu=cortex-m7
        -mthumb
        -mfpu=fpv5-d16
        -mfloat-abi=hard
        -nostartfiles
        --specs=nano.specs
        "LINKER:-T,${PLUGIN_LDS}"
        "LINKER:-Map=${CMAKE_CURRENT_BINARY_DIR}/${ARG_OUTPUT_NAME}.map"
        "LINKER:--gc-sections"
        "LINKER:--unresolved-symbols=report-all"
        "LINKER:--print-memory-usage"
        "LINKER:--no-warn-rwx-segments"
    )

    target_link_libraries(${TARGET_NAME} PRIVATE m c_nano gcc)

    set(PRX_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${ARG_OUTPUT_NAME}.prx")

    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND "${PYTHON3_EXECUTABLE}" "${PKG_TOOL}" pack
                --elf "$<TARGET_FILE:${TARGET_NAME}>"
                --manifest "${ARG_MANIFEST}"
                --output "${PRX_OUTPUT}"
                --objcopy "${CMAKE_OBJCOPY}"
                --nm "${CMAKE_NM}"
        BYPRODUCTS "${PRX_OUTPUT}"
        COMMENT "Packaging ${ARG_OUTPUT_NAME}.prx"
        VERBATIM
    )
endfunction()
