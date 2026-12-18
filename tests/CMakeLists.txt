# SPDX-License-Identifier: MIT
add_library(unity STATIC "${_unity}")
target_include_directories(unity PUBLIC
    "${PROJECT_SOURCE_DIR}/third_party/unity/src" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_CONFIG_H)

foreach(t test_pio_debug test_pio_disasm test_pio_resources test_pio_sim test_pio_asm
          test_pio_gpio test_pio_clk test_pio_dma test_pio_dma_invariants test_pio_programs)
    add_executable(${t} ${t}.c)
    target_link_libraries(${t} PRIVATE pio_sim unity)
    pio_sim_warnings(${t})
    add_test(NAME ${t} COMMAND ${t})
endforeach()

add_executable(test_pio_conformance conformance/test_pio_conformance.c)
target_link_libraries(test_pio_conformance PRIVATE pio_sim unity)
pio_sim_warnings(test_pio_conformance)
add_test(NAME test_pio_conformance COMMAND test_pio_conformance)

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
    foreach(fuzz fuzz_pio_asm fuzz_pio_sim fuzz_pio_dma)
        add_executable(${fuzz} ${fuzz}.c)
        target_link_libraries(${fuzz} PRIVATE pio_fuzz_lib)
        pio_sim_warnings(${fuzz})
        target_link_options(${fuzz} PRIVATE -fsanitize=fuzzer,address,undefined)
    endforeach()
endif()

include(cmake/Pioasm.cmake)

if(PIO_SIM_STRICT)
    target_compile_definitions(test_pio_sim PRIVATE PIO_SIM_STRICT=1)
    add_executable(test_pio_strict test_pio_strict.c)
    target_link_libraries(test_pio_strict PRIVATE pio_sim)
    pio_sim_warnings(test_pio_strict)
    foreach(index sm pin irq flag dma)
        add_test(NAME test_strict_${index} COMMAND test_pio_strict ${index})
    endforeach()
endif()

add_executable(pio_trace hardware/pio_trace.c)
target_link_libraries(pio_trace PRIVATE pio_sim)
target_compile_definitions(pio_trace PRIVATE WAVE_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/hardware/wave.pio")
pio_sim_warnings(pio_trace)
add_test(NAME test_hardware_trace_format COMMAND "${CMAKE_COMMAND}"
    "-DTRACE=$<TARGET_FILE:pio_trace>" -P "${CMAKE_CURRENT_SOURCE_DIR}/hardware/CheckTrace.cmake")
