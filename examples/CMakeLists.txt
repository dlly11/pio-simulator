# SPDX-License-Identifier: MIT
set(PIO_SIM_EXAMPLES
    01_blink
    02_fifo_echo
    03_uart_tx
    04_ws2812
    05_spi_dma
    06_chip_bus
    07_uart_rx
    08_i2c
    09_irq_sync
    10_logic_analyser
    12_waveform
    13_unit_test)
if(PIO_SIM_PIO_VERSION GREATER 0)
    list(APPEND PIO_SIM_EXAMPLES 11_rp2350)
endif()

foreach(example ${PIO_SIM_EXAMPLES})
    add_executable(${example} ${example}.c)
    target_link_libraries(${example} PRIVATE pio_sim)
    pio_sim_warnings(${example})
    if(PIO_SIM_BUILD_TESTS)
        add_test(NAME example_${example} COMMAND ${example})
        set_tests_properties(example_${example} PROPERTIES LABELS "examples" TIMEOUT 10)
    endif()
endforeach()
