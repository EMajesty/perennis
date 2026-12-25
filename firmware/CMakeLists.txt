cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED LIBDAISY_DIR)
    if(DEFINED ENV{LIBDAISY_DIR})
        set(LIBDAISY_DIR "$ENV{LIBDAISY_DIR}")
    else()
        message(FATAL_ERROR "LIBDAISY_DIR must be set (either via -DLIBDAISY_DIR=... or environment / nix develop)")
    endif()
endif()

# Use libDaisy's Cortex-M7 toolchain autodetect (propagates ENV{CMAKE_C_COMPILER} into try_compile)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    include("${LIBDAISY_DIR}/cmake/toolchains/autodetect.cmake")
endif()

project(perennis_host LANGUAGES C CXX ASM)

set(PERENNIS_HOST_STORAGE "qspi" CACHE STRING "Host storage layout: qspi (DaisyBootloader) or flash (128KB internal)")
set(PERENNIS_HW_PROFILE "generic" CACHE STRING "Hardware profile: generic or terrarium")
option(PERENNIS_ENABLE_ADC_CONTROLS "Enable ADC knob polling (disable on bare Seed without pots wired)" OFF)

add_subdirectory("${LIBDAISY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/libDaisy" EXCLUDE_FROM_ALL)

# Relax -Werror on upstream libDaisy when compiled with newer GCC (e.g. GCC 15.x)
if(TARGET daisy)
    target_compile_options(daisy PRIVATE -Wno-error)
endif()

if(PERENNIS_HOST_STORAGE STREQUAL "qspi")
    set(PERENNIS_HOST_LDS "${CMAKE_CURRENT_SOURCE_DIR}/linker/perennis_host_qspi.lds")
    target_compile_definitions(daisy PRIVATE BOOT_APP)
elseif(PERENNIS_HOST_STORAGE STREQUAL "flash")
    set(PERENNIS_HOST_LDS "${CMAKE_CURRENT_SOURCE_DIR}/linker/perennis_host_flash.lds")
else()
    message(FATAL_ERROR "Unsupported PERENNIS_HOST_STORAGE: ${PERENNIS_HOST_STORAGE}")
endif()

set(PERENNIS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

set(PERENNIS_RUNTIME_SOURCES
    "${PERENNIS_ROOT}/runtime/src/crc32.cpp"
    "${PERENNIS_ROOT}/runtime/src/container.cpp"
    "${PERENNIS_ROOT}/runtime/src/memory_arenas.cpp"
    "${PERENNIS_ROOT}/runtime/src/effect_index.cpp"
    "${PERENNIS_ROOT}/runtime/src/preset_store.cpp"
    "${PERENNIS_ROOT}/runtime/src/control_mapper.cpp"
    "${PERENNIS_ROOT}/runtime/src/plugin_loader.cpp"
    "${PERENNIS_ROOT}/runtime/src/audio_engine.cpp"
    "${PERENNIS_ROOT}/runtime/src/host_runtime.cpp"
)

add_executable(perennis_host
    src/main.cpp
    src/daisy_platform.cpp
    src/daisy_storage.cpp
    ${PERENNIS_RUNTIME_SOURCES}
)

target_include_directories(perennis_host PRIVATE
    "${PERENNIS_ROOT}/sdk/include"
    "${PERENNIS_ROOT}/runtime/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(perennis_host PRIVATE daisy)

if(PERENNIS_HW_PROFILE STREQUAL "terrarium")
    target_compile_definitions(perennis_host PRIVATE PERENNIS_HW_PROFILE_TERRARIUM)
endif()
if(PERENNIS_ENABLE_ADC_CONTROLS)
    target_compile_definitions(perennis_host PRIVATE PERENNIS_ENABLE_ADC_CONTROLS)
endif()

set_target_properties(perennis_host PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    SUFFIX ".elf"
    LINK_DEPENDS "${PERENNIS_HOST_LDS}"
)

target_compile_options(perennis_host PRIVATE
    -Wall
    -Wextra
    -fno-exceptions
    -fno-rtti
    -fno-threadsafe-statics
    $<$<CONFIG:Release>:-O2>
    $<$<CONFIG:Debug>:-Og -ggdb3>
)

target_link_options(perennis_host PRIVATE
    "LINKER:-T,${PERENNIS_HOST_LDS}"
    "LINKER:-Map=${CMAKE_CURRENT_BINARY_DIR}/perennis_host.map"
    "LINKER:--gc-sections"
    "LINKER:--print-memory-usage"
    "LINKER:--warn-common"
)

add_custom_command(TARGET perennis_host POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary -S
            $<TARGET_FILE:perennis_host>
            "${CMAKE_CURRENT_BINARY_DIR}/perennis_host.bin"
    COMMAND ${CMAKE_OBJCOPY} -O ihex -S
            $<TARGET_FILE:perennis_host>
            "${CMAKE_CURRENT_BINARY_DIR}/perennis_host.hex"
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:perennis_host>
    COMMENT "Generating perennis_host.bin and perennis_host.hex"
    VERBATIM
)
