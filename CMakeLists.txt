cmake_minimum_required(VERSION 3.20)
project(perennis_desktop LANGUAGES C CXX)

enable_testing()

add_library(perennis_runtime STATIC
    runtime/src/crc32.cpp
    runtime/src/container.cpp
    runtime/src/memory_arenas.cpp
    runtime/src/effect_index.cpp
    runtime/src/control_mapper.cpp
    runtime/src/preset_store.cpp
    runtime/src/plugin_loader.cpp
    runtime/src/audio_engine.cpp
    runtime/src/host_runtime.cpp
)

target_include_directories(perennis_runtime PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/sdk/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include"
)

set_target_properties(perennis_runtime PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
)

target_compile_options(perennis_runtime PRIVATE
    -Wall
    -Wextra
    -Werror
    -fno-exceptions
    -fno-rtti
)

# Build the 4 example plugins for desktop DSP testing
set(PERENNIS_BUILD_TARGET "desktop" CACHE STRING "" FORCE)
add_subdirectory(plugins)

function(perennis_add_test TEST_NAME SRC_FILE)
    add_executable(${TEST_NAME} "${SRC_FILE}")
    target_link_libraries(${TEST_NAME} PRIVATE perennis_runtime ${ARGN})
    set_target_properties(${TEST_NAME} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED YES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests"
    )
    target_compile_options(${TEST_NAME} PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
endfunction()

perennis_add_test(test_container_and_crc    tests/test_container_and_crc.cpp)
perennis_add_test(test_memory_arenas        tests/test_memory_arenas.cpp)
perennis_add_test(test_control_mapper       tests/test_control_mapper.cpp)
perennis_add_test(test_audio_engine         tests/test_audio_engine.cpp)
perennis_add_test(test_effect_index         tests/test_effect_index.cpp)
perennis_add_test(test_plugins_dsp          tests/test_plugins_dsp.cpp          perennis_desktop_plugins)
perennis_add_test(test_completedfx_dsp      tests/test_completedfx_dsp.cpp      perennis_desktop_plugins)
perennis_add_test(test_wav_harness          tests/test_wav_harness.cpp          perennis_desktop_plugins)
perennis_add_test(test_hardening_and_faults tests/test_hardening_and_faults.cpp perennis_desktop_plugins)

add_executable(perennis-render tools/perennis-render/main.cpp)
target_link_libraries(perennis-render PRIVATE perennis_runtime perennis_desktop_plugins)
set_target_properties(perennis-render PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
)
target_compile_options(perennis-render PRIVATE -Wall -Wextra -Werror)
