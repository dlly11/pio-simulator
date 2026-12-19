# SPDX-License-Identifier: MIT
add_library(unity STATIC "${_unity}")
target_include_directories(unity PUBLIC
    "${PROJECT_SOURCE_DIR}/third_party/unity/src" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_CONFIG_H)

function(pio_unit_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE pio_sim unity)
    pio_sim_warnings(${name})
    if(PIO_SIM_STRICT)
        target_compile_definitions(${name} PRIVATE PIO_SIM_STRICT=1)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

foreach(t debug observe logic protocol host chip_trace disasm resources gpio clk programs)
    pio_unit_test(test_pio_${t} test_pio_${t}.c)
endforeach()

function(pio_suite suite primary)
    pio_unit_test(test_pio_${suite} ${suite}/${primary}.c ${suite}/fixture.c)
    foreach(part IN LISTS ARGN)
        pio_unit_test(test_pio_${suite}_${part} ${suite}/${part}.c ${suite}/fixture.c)
    endforeach()
endfunction()

pio_suite(sim instructions fifo groups irq pins timing)
if(PIO_SIM_PIO_VERSION GREATER 0)
    pio_unit_test(test_pio_sim_v1 sim/v1.c sim/fixture.c)
endif()
pio_suite(asm encoding directives errors expressions metadata)
pio_suite(dma transfers control invariants sniffer)
pio_unit_test(test_pio_conformance conformance/test_pio_conformance.c)

target_compile_definitions(test_pio_programs PRIVATE
    TESTS_PIO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/pio")

# Instrument the library itself as well as each harness.
option(PIO_SIM_BUILD_FUZZERS "Build the libFuzzer harnesses (requires Clang)" OFF)
if(PIO_SIM_BUILD_FUZZERS)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "PIO_SIM_BUILD_FUZZERS requires Clang (libFuzzer).")
    endif()
    add_library(pio_fuzz_lib STATIC)
    get_target_property(_sources pio_sim SOURCES)
    list(TRANSFORM _sources PREPEND "${PROJECT_SOURCE_DIR}/")
    target_sources(pio_fuzz_lib PRIVATE ${_sources})
    target_include_directories(pio_fuzz_lib PUBLIC
        ${PROJECT_SOURCE_DIR}/lib/include ${PROJECT_SOURCE_DIR}/lib/config)
    target_compile_definitions(pio_fuzz_lib PUBLIC PIO_SIM_PIO_VERSION=${PIO_SIM_PIO_VERSION})
    target_compile_options(pio_fuzz_lib PUBLIC
        -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all -g -O1)
    foreach(fuzz fuzz_pio_asm fuzz_pio_sim fuzz_pio_dma fuzz_pio_wire)
        add_executable(${fuzz} ${fuzz}.c)
        target_link_libraries(${fuzz} PRIVATE pio_fuzz_lib)
        pio_sim_warnings(${fuzz})
        target_link_options(${fuzz} PRIVATE -fsanitize=fuzzer,address,undefined)
    endforeach()
endif()

find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
include(cmake/Pioasm.cmake)

if(PIO_SIM_BUILD_CLI AND Python3_Interpreter_FOUND)
    add_executable(pio_cli_reference cli_reference.c)
    target_link_libraries(pio_cli_reference PRIVATE pio_sim)
    pio_sim_warnings(pio_cli_reference)
    foreach(suite cli cli_protocol cli_debug)
        add_test(NAME test_pio_${suite} COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/test_${suite}.py" "$<TARGET_FILE:pio-sim>"
            "${PIO_SIM_PLATFORM}" "${PROJECT_VERSION}" "$<TARGET_FILE:pio_cli_reference>")
        set_tests_properties(test_pio_${suite} PROPERTIES TIMEOUT 60)
    endforeach()
endif()

if(PIO_SIM_STRICT)
    add_executable(test_pio_strict test_pio_strict.c)
    target_link_libraries(test_pio_strict PRIVATE pio_sim)
    pio_sim_warnings(test_pio_strict)
    foreach(index sm pin irq flag dma acknowledge chain)
        add_test(NAME test_strict_${index} COMMAND test_pio_strict ${index})
    endforeach()
endif()

add_executable(pio_trace hardware/pio_trace.c)
target_link_libraries(pio_trace PRIVATE pio_sim)
target_compile_definitions(pio_trace PRIVATE WAVE_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/hardware/wave.pio")
pio_sim_warnings(pio_trace)
add_test(NAME test_hardware_trace_format COMMAND "${CMAKE_COMMAND}"
    "-DTRACE=$<TARGET_FILE:pio_trace>" "-DPLATFORM=${PIO_SIM_PLATFORM}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/hardware/CheckTrace.cmake")

if(UNIX AND Python3_Interpreter_FOUND)
    add_test(NAME test_hardware_uart_capture COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/hardware/test_capture.py"
        "$<TARGET_FILE:pio_trace>" "${PIO_SIM_PLATFORM}")
    set_tests_properties(test_hardware_uart_capture PROPERTIES TIMEOUT 20)
endif()

set(PIO_SIM_BOARD_CAPTURE "" CACHE FILEPATH "Optional Pico UART capture to check against this target")
file(GLOB _captures CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/hardware/captures/${PIO_SIM_PLATFORM}/*.csv")
if(PIO_SIM_BOARD_CAPTURE)
    list(APPEND _captures "${PIO_SIM_BOARD_CAPTURE}")
endif()
list(REMOVE_DUPLICATES _captures)
foreach(capture IN LISTS _captures)
    # Keep dotted SDK versions in the test name.
    get_filename_component(name "${capture}" NAME_WLE)
    add_test(NAME board_${name} COMMAND pio_trace --board "${capture}")
    set_tests_properties(board_${name} PROPERTIES LABELS hardware)
endforeach()
