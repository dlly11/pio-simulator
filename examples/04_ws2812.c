/* SPDX-License-Identifier: MIT */
#include "example.h"

static const char source[] = ".program ws2812\n"
                             ".side_set 1\n"
                             ".out 1 left auto 24\n"
                             "bitloop: out x, 1 side 0 [2]\n"
                             "jmp !x zero_bit   side 1 [1]\n"
                             "jmp bitloop       side 1 [4]\n"
                             "zero_bit: nop     side 0 [4]\n";

int main(void)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(example_load(&pio, 0, source));
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    const uint32_t pixels[] = {0x00FF00U, 0xB3279DU};
    for (unsigned i = 0; i < 2; i++) {
        CHECK(pio_sim_sm_put(&pio, 0, pixels[i] << 8U));
    }
    pio_sim_sm_set_enabled(&pio, 0, true);
    const pio_breakpoint_t edge = {PIO_BREAK_PIN_CHANGE, 0, 0};
    CHECK(pio_sim_run_until(&pio, &edge, 1, 10).status == PIO_RUN_HIT);

    /* Measure every high pulse and the period between successive rising edges. */
    uint32_t decoded[2] = {0};
    for (unsigned bit = 0; bit < 48; bit++) {
        pio_run_result_t high = pio_sim_run_until(&pio, &edge, 1, 10);
        CHECK(high.status == PIO_RUN_HIT);
        CHECK(high.ticks == 2 || high.ticks == 7);
        unsigned pixel = bit / 24U;
        decoded[pixel] = (decoded[pixel] << 1U) | (high.ticks == 7 ? 1U : 0U);
        if (bit != 47) {
            pio_run_result_t low = pio_sim_run_until(&pio, &edge, 1, 10);
            CHECK(low.status == PIO_RUN_HIT && high.ticks + low.ticks == 10);
        }
    }
    CHECK(decoded[0] == pixels[0] && decoded[1] == pixels[1]);
    CHECK(pio_sim_run_until(&pio, &edge, 1, 32).status == PIO_RUN_LIMIT);
    CHECK(!pio_sim_get_pin(&pio, 0));
    printf("48 pulses at 10 clocks per bit, pixels %06X and %06X.\n", decoded[0], decoded[1]);
    return 0;
}
