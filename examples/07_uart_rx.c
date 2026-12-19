/* SPDX-License-Identifier: MIT */
#include "example.h"

enum { RX = 0, BIT_TICKS = 8 };

static const char source[] = ".program uart_rx\n"
                             ".in 32 right\n"
                             "start: wait 0 pin 0\n"
                             "set x, 7 [10]\n" /* Sample 1.5 bit times after the falling edge. */
                             "sample: in pins, 1\n"
                             "jmp x-- sample [6]\n"
                             "jmp pin good\n"
                             "irq 0\n"
                             "wait 1 pin 0\n"
                             "jmp start\n"
                             "good: push\n";

static int receive(uint8_t byte, bool valid_stop)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(example_load(&pio, 0, source));
    pio_sim_set_pin(&pio, RX, true);
    pio_sim_sync_settle(&pio);

    const pio_uart_format_t format = {RX, BIT_TICKS, 0};
    pio_stimulus_t frame[12];
    pio_wire_result_t result =
        pio_uart_encode(&format, &byte, 1, (pio_wire_buffer_t){frame, 12, 0});
    CHECK(result.status == PIO_WIRE_OK && result.count == 12 && result.tick == 88);
    if (!valid_stop) {
        frame[10].drive = PIO_DRIVE_LOW;
    }
    CHECK(pio_sim_set_stimulus(&pio, frame, result.count));
    pio_sim_sm_set_enabled(&pio, 0, true);

    const pio_breakpoint_t stop[] = {{PIO_BREAK_RX_READY, 0, 0}, {PIO_BREAK_IRQ, 0, 1}};
    pio_run_result_t r = pio_sim_run_until(&pio, stop, 2, 100);
    CHECK(r.status == PIO_RUN_HIT);
    if (valid_stop) {
        uint32_t word;
        CHECK(r.breakpoint == 0 && pio_sim_sm_get(&pio, 0, &word));
        CHECK((word >> 24U) == byte);
    } else {
        CHECK(r.breakpoint == 1 && pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    }
    return 0;
}

int main(void)
{
    CHECK(receive(0xA5, true) == 0);
    CHECK(receive(0xA5, false) == 0);
    puts("UART received 0xA5 and flagged a missing stop bit.");
    return 0;
}
