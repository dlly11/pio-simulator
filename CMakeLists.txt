# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.21)
project(pio_sim VERSION 0.6.0 LANGUAGES C)

include(GNUInstallDirs)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(PIO_SIM_PLATFORM "RP2350" CACHE STRING
    "Target PIO platform: RP2040 (PIO v0) or RP2350 (PIO v1)")
set_property(CACHE PIO_SIM_PLATFORM PROPERTY STRINGS RP2040 RP2350)
if(PIO_SIM_PLATFORM STREQUAL "RP2040")
    set(PIO_SIM_PIO_VERSION 0)
elseif(PIO_SIM_PLATFORM STREQUAL "RP2350")
    set(PIO_SIM_PIO_VERSION 1)
else()
    message(FATAL_ERROR "PIO_SIM_PLATFORM must be RP2040 or RP2350 (got '${PIO_SIM_PLATFORM}')")
endif()

option(PIO_SIM_COVERAGE "Instrument for llvm-cov source coverage (Clang)" OFF)
if(PIO_SIM_COVERAGE)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "PIO_SIM_COVERAGE requires Clang.")
    endif()
    add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
    add_link_options(-fprofile-instr-generate -fcoverage-mapping)
endif()

set(PIO_SIM_SOURCES
    lib/src/pio_sim.c lib/src/pio_sm.c lib/src/pio_exec.c lib/src/pio_fifo.c
    lib/src/pio_irq.c lib/src/pio_pads.c lib/src/pio_encode.c lib/src/pio_gpio.c
    lib/src/pio_clk.c lib/src/pio_chip.c lib/src/pio_program.c
    lib/src/pio_dma.c lib/src/pio_dma_channel.c lib/src/pio_dma_irq.c lib/src/pio_dma_sniffer.c
    lib/src/pio_resources.c lib/src/pio_debug.c lib/src/pio_disasm.c lib/src/pio_vcd.c
    lib/src/pio_chip_vcd.c lib/src/pio_vcd_history.c
    lib/src/pio_wire_encode.c lib/src/pio_wire_decode.c lib/src/pio_wire_capture.c
    lib/src/pio_wire_format.c
    lib/src/pio_logic.c lib/src/pio_logic_csv.c
    lib/src/pio_source.c lib/src/pio_observe.c lib/src/pio_profile.c lib/src/pio_host.c
    lib/src/pio_asm.c lib/src/pio_asm_lexer.c lib/src/pio_asm_expr.c
    lib/src/pio_asm_directive.c lib/src/pio_asm_encode.c)
option(PIO_SIM_STRICT "Abort on invalid numeric hardware indices" OFF)
add_library(pio_sim STATIC ${PIO_SIM_SOURCES})
if(PIO_SIM_STRICT)
    target_compile_definitions(pio_sim PRIVATE PIO_SIM_STRICT=1)
endif()
target_include_directories(pio_sim
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/lib/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/lib/config>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/src)

# CMAKE_C_STANDARD sets C11 for this directory. Exporting c_std_11 would
# require C++-only consumers to enable C just to use the public headers.
# All consumers need the same platform-specific types as the library.
target_compile_definitions(pio_sim PUBLIC PIO_SIM_PIO_VERSION=${PIO_SIM_PIO_VERSION})

set(PIO_SIM_WARNING_FLAGS
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wcast-qual -Wcast-align -Wundef -Wwrite-strings -Wstrict-prototypes
    -Wmissing-prototypes -Wdouble-promotion -Wformat=2 -Wswitch-enum)
function(pio_sim_warnings target)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE ${PIO_SIM_WARNING_FLAGS})
        if(PROJECT_IS_TOP_LEVEL)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()
pio_sim_warnings(pio_sim)

option(PIO_SIM_BUILD_CLI "Build the standalone pio-sim command" OFF)
if(PIO_SIM_BUILD_CLI)
    add_executable(pio-sim tools/pio_cli.c tools/cli_options.c tools/cli_input.c
        tools/cli_run.c tools/cli_output.c tools/cli_protocol.c
        tools/cli_debug.c tools/cli_break.c tools/cli_inspect.c)
    target_link_libraries(pio-sim PRIVATE pio_sim)
    target_compile_definitions(pio-sim PRIVATE
        PIO_CLI_VERSION="${PROJECT_VERSION}" PIO_CLI_TARGET="${PIO_SIM_PLATFORM}")
    pio_sim_warnings(pio-sim)
endif()

set(_unity "${PROJECT_SOURCE_DIR}/third_party/unity/src/unity.c")
set(_test_default OFF)
if(PROJECT_IS_TOP_LEVEL AND EXISTS "${_unity}")
    set(_test_default ON)
endif()
option(PIO_SIM_BUILD_TESTS "Build the pio_sim unit tests" ${_test_default})
if(PIO_SIM_BUILD_TESTS)
    if(NOT EXISTS "${_unity}")
        message(FATAL_ERROR "Tests require Unity. Run 'git submodule update --init third_party/unity' "
                            "or pass -DPIO_SIM_BUILD_TESTS=OFF.")
    endif()
    enable_testing()
    add_subdirectory(tests)
elseif(PROJECT_IS_TOP_LEVEL AND NOT EXISTS "${_unity}")
    message(STATUS "Building without tests (Unity submodule absent)")
endif()

option(PIO_SIM_BUILD_EXAMPLES "Build the reference example programs" OFF)
if(PIO_SIM_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

option(PIO_SIM_BUILD_DOCS "Add the 'docs' Doxygen target when Doxygen is found" ${PROJECT_IS_TOP_LEVEL})
if(PIO_SIM_BUILD_DOCS)
    find_package(Doxygen)
    if(DOXYGEN_FOUND)
        add_custom_target(docs
            COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/Doxyfile
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            COMMENT "Generating API documentation (Doxygen) into docs/html"
            VERBATIM)
    else()
        message(STATUS "Doxygen not found; the 'docs' target is unavailable")
    endif()
endif()

option(PIO_SIM_INSTALL "Generate install and packaging rules" ${PROJECT_IS_TOP_LEVEL})
if(PIO_SIM_INSTALL)
    include(CMakePackageConfigHelpers)

    if(PIO_SIM_BUILD_CLI)
        install(TARGETS pio-sim RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()

    install(TARGETS pio_sim EXPORT pio_simTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})

    install(DIRECTORY lib/include/ lib/config/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILES_MATCHING PATTERN "*.h")

    install(EXPORT pio_simTargets
        FILE pio_simTargets.cmake
        NAMESPACE pio_sim::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pio_sim)

    configure_package_config_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/pio_simConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/pio_simConfig.cmake
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pio_sim)
    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/pio_simConfigVersion.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMinorVersion)
    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/pio_simConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/pio_simConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pio_sim)
endif()
