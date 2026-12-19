/* SPDX-License-Identifier: MIT */
#include "example.h"

enum { TX = 0, BIT_TICKS = 16 };

static const char source[] = ".program uart_tx\n"
                             ".side_set 1 opt\n"
                             ".out 1 right\n"
                             ".clock_div 2\n"
                             "pull              side 1 [7]\n"
                             "set x, 7          side 0 [7]\n"
                             "bitloop: out pins, 1\n"
                             "jmp x-- bitloop          [6]\n";

static void count_commits(const pio_sim_t *pio, uint8_t sm, uint8_t pc, uint16_t insn, void *ctx)
{
    (void)pio;
    (void)sm;
    (void)pc;
    (void)insn;
    (*(unsigned *)ctx)++;
}

int main(void)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    pio_sim_pads_reset_hw(&pio);
    CHECK(example_load(&pio, 0, source));
    /* Latch the idle level before connecting the TX output to its pad. */
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_nop() | pio_sim_encode_sideset_opt(1, 1));
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, TX, 1, true);
    CHECK(pio_sim_gpio_init(&pio, TX));
    CHECK(pio_sim_get_pin(&pio, TX));
    unsigned commits = 0;
    pio_sim_set_trace(&pio, count_commits, &commits);
    pio_wire_capture_t capture;
    pio_wire_sample_t samples[16];
    CHECK(pio_wire_capture_begin(&capture, &pio, samples, 16, 1U << TX));
    pio_sim_set_cycle_trace(&pio, pio_wire_capture_sample, &capture);
    const uint8_t byte = 0x4B;
    CHECK(pio_sim_sm_put(&pio, 0, byte));
    pio_sim_sm_set_enabled(&pio, 0, true);
    CHECK(pio_sim_run_until_tx_empty(&pio, 0, 4) == 2);

    /* One idle bit, start, eight data bits LSB first, stop, then idle. */
    uint32_t frame = 1U | ((uint32_t)byte << 2U) | (3U << 10U);
    uint8_t received = 0;
    for (unsigned bit = 0; bit < 12; bit++) {
        for (unsigned t = 0; t < BIT_TICKS; t++) {
            bool high = pio_sim_get_pin(&pio, TX);
            CHECK(high == (((frame >> bit) & 1U) != 0U));
            if (bit >= 2U && bit < 10U && t == BIT_TICKS / 2U && high) {
                received |= (uint8_t)(1U << (bit - 2U));
            }
            pio_sim_tick(&pio);
        }
    }
    CHECK(received == byte && commits == 18);
    const pio_uart_format_t uart = {TX, BIT_TICKS, 0};
    uint8_t decoded;
    pio_wire_result_t result =
        pio_uart_decode(&uart, pio_wire_capture_trace(&capture), &decoded, 1);
    CHECK(result.status == PIO_WIRE_OK && result.count == 1 && decoded == byte);
    CHECK(pio_sim_sm_get_stall_reason(&pio, 0) == PIO_STALL_TX);
    printf("UART 8N1 sent '%c' in %u instructions, %d clocks per bit.\n", received, commits,
           BIT_TICKS);
    return 0;
}
