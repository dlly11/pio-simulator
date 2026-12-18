# SPDX-License-Identifier: MIT
# Invalid sources exercise the local assembler even without pioasm.
set(_gen "${CMAKE_CURRENT_BINARY_DIR}/pioasm_golden")
file(MAKE_DIRECTORY "${_gen}")
file(GLOB _invalid CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/pio_invalid/*.pio")
if(PIO_SIM_PIO_VERSION LESS 1)
    list(FILTER _invalid EXCLUDE REGEX "/v1_")
endif()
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
target_include_directories(test_pio_asm PRIVATE "${_gen}")

find_program(PIOASM_EXECUTABLE pioasm)
if(NOT PIOASM_EXECUTABLE)
    message(STATUS "pioasm not found. Set PIOASM_EXECUTABLE for differential tests.")
    return()
endif()
set(PIO_SIM_PICO_EXAMPLES_DIR "" CACHE PATH "Optional checkout of raspberrypi/pico-examples")
set(PIO_SIM_PICO_SDK_DIR "" CACHE PATH "Optional checkout of raspberrypi/pico-sdk")
file(GLOB _corpus CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/pio/*.pio")
list(APPEND _corpus "${CMAKE_CURRENT_SOURCE_DIR}/hardware/wave.pio")
if(PIO_SIM_PIO_VERSION LESS 1)
    list(FILTER _corpus EXCLUDE REGEX "/v1_")
endif()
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
    get_filename_component(_base "${_src}" NAME_WE)
    if(NOT _src MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/pio/")
        list(LENGTH _golden _index)
        set(_base "upstream_${_index}_${_base}")
    endif()
    configure_file("${_src}" "${_gen}/${_base}.pio" COPYONLY)
    add_custom_command(OUTPUT "${_gen}/${_base}.json"
        COMMAND "${PIOASM_EXECUTABLE}" -o json -v ${PIO_SIM_PIO_VERSION}
            "${_src}" "${_gen}/${_base}.json"
        DEPENDS "${_src}" "${PIOASM_EXECUTABLE}" VERBATIM)
    list(APPEND _golden "${_gen}/${_base}.json")
    string(APPEND _list "    \"${_base}\",\n")
endforeach()
file(GENERATE OUTPUT "${_gen}/corpus_list.h" CONTENT
    "static const char *const CORPUS[] = {\n${_list}};\n")

add_custom_command(OUTPUT "${_gen}/config.pio.h"
    COMMAND "${PIOASM_EXECUTABLE}" -o c-sdk -v ${PIO_SIM_PIO_VERSION}
        "${CMAKE_CURRENT_SOURCE_DIR}/pio/config.pio" "${_gen}/config.pio.h"
    DEPENDS pio/config.pio "${PIOASM_EXECUTABLE}" VERBATIM)
add_custom_target(pioasm_golden DEPENDS ${_golden} "${_gen}/config.pio.h")
add_executable(test_pio_asm_vs_pioasm test_pio_asm_vs_pioasm.c)
add_dependencies(test_pio_asm_vs_pioasm pioasm_golden)
target_link_libraries(test_pio_asm_vs_pioasm PRIVATE pio_sim unity)
pio_sim_warnings(test_pio_asm_vs_pioasm)
target_include_directories(test_pio_asm_vs_pioasm SYSTEM PRIVATE
    "${_gen}" "${CMAKE_CURRENT_SOURCE_DIR}/pioasm")
target_compile_definitions(test_pio_asm_vs_pioasm PRIVATE
    TESTS_PIO_DIR="${_gen}" PIOASM_JSON_DIR="${_gen}" PICO_PIO_VERSION=${PIO_SIM_PIO_VERSION})
add_test(NAME test_pio_asm_vs_pioasm COMMAND test_pio_asm_vs_pioasm)
add_test(NAME test_pioasm_rejections COMMAND "${CMAKE_COMMAND}"
    "-DPIOASM=${PIOASM_EXECUTABLE}" "-DSOURCES=${_invalid}"
    "-DVERSION=${PIO_SIM_PIO_VERSION}" -P "${CMAKE_CURRENT_LIST_DIR}/Reject.cmake")
