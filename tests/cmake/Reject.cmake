# SPDX-License-Identifier: MIT
foreach(_src IN LISTS SOURCES)
    execute_process(COMMAND "${PIOASM}" -v "${VERSION}" -o json "${_src}"
        RESULT_VARIABLE _result ERROR_VARIABLE _error OUTPUT_QUIET)
    if(NOT _result STREQUAL "1" OR NOT _error MATCHES "[.]pio:[0-9]+")
        message(FATAL_ERROR "Expected pioasm to reject ${_src}, got ${_result} ${_error}")
    endif()
endforeach()
