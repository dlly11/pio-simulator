# SPDX-License-Identifier: MIT
# The v1_ prefix applies to fixture filenames only, regardless of the checkout path.
function(pio_fixtures result directory)
    set(dir "${CMAKE_CURRENT_SOURCE_DIR}/${directory}")
    file(GLOB files CONFIGURE_DEPENDS RELATIVE "${dir}" "${dir}/*.pio")
    if(PIO_SIM_PIO_VERSION LESS 1)
        list(FILTER files EXCLUDE REGEX "^v1_")
    endif()
    list(TRANSFORM files PREPEND "${dir}/")
    set(${result} "${files}" PARENT_SCOPE)
endfunction()

# Invalid sources exercise the local assembler even without pioasm.
set(_gen "${CMAKE_CURRENT_BINARY_DIR}/pioasm_golden")
file(MAKE_DIRECTORY "${_gen}")
pio_fixtures(_invalid pio_invalid)
set(_cases "")
foreach(_src IN LISTS _invalid)
    get_filename_component(_name "${_src}" NAME)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_src}")
    file(READ "${_src}" _text)
    string(REPLACE "\\" "\\\\" _text "${_text}")
    string(REPLACE "\"" "\\\"" _text "${_text}")
    string(REPLACE "\n" "\\n" _text "${_text}")
    string(APPEND _cases "    {\"${_name}\", \"${_text}\"},\n")
endforeach()
file(GENERATE OUTPUT "${_gen}/invalid_cases.h" CONTENT
    "static const struct { const char *name, *source; } invalid_cases[] = {\n${_cases}};\n")
target_include_directories(test_pio_asm_errors PRIVATE "${_gen}")

find_program(PIOASM_EXECUTABLE pioasm)
if(NOT PIOASM_EXECUTABLE)
    message(STATUS "pioasm not found. Set PIOASM_EXECUTABLE for differential tests.")
    return()
endif()
set(PIO_SIM_PICO_EXAMPLES_DIR "" CACHE PATH "Optional checkout of raspberrypi/pico-examples")
set(PIO_SIM_PICO_SDK_DIR "" CACHE PATH "Optional checkout of raspberrypi/pico-sdk")
pio_fixtures(_corpus pio)
list(APPEND _corpus "${CMAKE_CURRENT_SOURCE_DIR}/hardware/wave.pio")
if(PIO_SIM_PICO_EXAMPLES_DIR)
    file(GLOB_RECURSE _examples CONFIGURE_DEPENDS "${PIO_SIM_PICO_EXAMPLES_DIR}/*.pio")
    if(NOT _examples)
        message(FATAL_ERROR "No .pio files in PIO_SIM_PICO_EXAMPLES_DIR")
    endif()
    list(APPEND _corpus ${_examples})
endif()
if(PIO_SIM_PICO_SDK_DIR)
    file(GLOB_RECURSE _sdk CONFIGURE_DEPENDS "${PIO_SIM_PICO_SDK_DIR}/src/*.pio")
    if(NOT _sdk)
        message(FATAL_ERROR "No .pio files under PIO_SIM_PICO_SDK_DIR/src")
    endif()
    list(APPEND _corpus ${_sdk})
endif()

set(_golden "")
set(_list "")
foreach(_src IN LISTS _corpus)
    get_filename_component(_base "${_src}" NAME_WLE)
    get_filename_component(_dir "${_src}" DIRECTORY)
    if(NOT _dir STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/pio")
        list(LENGTH _golden _index)
        set(_base "upstream_${_index}_${_base}")
    endif()
    configure_file("${_src}" "${_gen}/${_base}.pio" COPYONLY)
    add_custom_command(OUTPUT "${_gen}/${_base}.json"
        COMMAND "${PIOASM_EXECUTABLE}" -o json -v ${PIO_SIM_PIO_VERSION}
            "${_src}" "${_gen}/${_base}.json"
        DEPENDS "${_src}" "${PIOASM_EXECUTABLE}" VERBATIM)
    list(APPEND _golden "${_gen}/${_base}.json")
    string(APPEND _list "${_base}\n")
endforeach()
file(GENERATE OUTPUT "${_gen}/corpus.txt" CONTENT "${_list}")
add_custom_command(OUTPUT "${_gen}/corpus.inc"
    COMMAND "${CMAKE_COMMAND}" "-DDIR=${_gen}" "-DLIST=${_gen}/corpus.txt"
        -P "${CMAKE_CURRENT_LIST_DIR}/Corpus.cmake"
    DEPENDS ${_golden} "${_gen}/corpus.txt" "${CMAKE_CURRENT_LIST_DIR}/Corpus.cmake" VERBATIM)

add_custom_command(OUTPUT "${_gen}/config.pio.h"
    COMMAND "${PIOASM_EXECUTABLE}" -o c-sdk -v ${PIO_SIM_PIO_VERSION}
        "${CMAKE_CURRENT_SOURCE_DIR}/pio/config.pio" "${_gen}/config.pio.h"
    DEPENDS pio/config.pio "${PIOASM_EXECUTABLE}" VERBATIM)
add_custom_target(pioasm_golden DEPENDS "${_gen}/corpus.inc" "${_gen}/config.pio.h")
pio_unit_test(test_pio_asm_vs_pioasm test_pio_asm_vs_pioasm.c)
add_dependencies(test_pio_asm_vs_pioasm pioasm_golden)
target_include_directories(test_pio_asm_vs_pioasm SYSTEM PRIVATE
    "${_gen}" "${CMAKE_CURRENT_SOURCE_DIR}/pioasm")
target_compile_definitions(test_pio_asm_vs_pioasm PRIVATE
    TESTS_PIO_DIR="${_gen}" PICO_PIO_VERSION=${PIO_SIM_PIO_VERSION})
add_test(NAME test_pioasm_rejections COMMAND "${CMAKE_COMMAND}"
    "-DPIOASM=${PIOASM_EXECUTABLE}" "-DSOURCES=${_invalid}"
    "-DVERSION=${PIO_SIM_PIO_VERSION}" -P "${CMAKE_CURRENT_LIST_DIR}/Reject.cmake")

if(Python3_Interpreter_FOUND)
    add_executable(pio_asm_probe asm/probe.c)
    target_link_libraries(pio_asm_probe PRIVATE pio_sim)
    pio_sim_warnings(pio_asm_probe)
    add_test(NAME test_pioasm_grammar COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/asm/check_grammar.py"
        "$<TARGET_FILE:pio_asm_probe>" "${PIOASM_EXECUTABLE}" "${PIO_SIM_PIO_VERSION}")
    if(PIO_SIM_BUILD_CLI)
        add_test(NAME test_pioasm_constants COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/asm/check_constants.py"
            "$<TARGET_FILE:pio-sim>" "${PIOASM_EXECUTABLE}" "${PIO_SIM_PIO_VERSION}")
    endif()
endif()
