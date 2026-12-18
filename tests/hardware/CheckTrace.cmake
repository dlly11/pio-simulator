# SPDX-License-Identifier: MIT
# Exercise the capture reader offline. A physical board is optional.
execute_process(COMMAND "${TRACE}" OUTPUT_VARIABLE csv COMMAND_ERROR_IS_FATAL ANY)
set(file "${CMAKE_CURRENT_BINARY_DIR}/test-trace.csv")
file(WRITE "${file}" "${csv}")
execute_process(COMMAND "${TRACE}" "${file}" COMMAND_ERROR_IS_FATAL ANY)

function(expect_mismatch input)
    file(WRITE "${file}" "${input}")
    execute_process(COMMAND "${TRACE}" "${file}" RESULT_VARIABLE rc ERROR_QUIET)
    if(NOT rc STREQUAL "1")
        message(FATAL_ERROR "Invalid or mismatched capture accepted")
    endif()
endfunction()
string(REPLACE "sync,4,1" "sync,4,0" shifted "${csv}")
expect_mismatch("${shifted}")
expect_mismatch("mode,cycle,level\nsync,0,0\n")
expect_mismatch("invalid header\n")
expect_mismatch("${csv}bypass,128,0\n")
