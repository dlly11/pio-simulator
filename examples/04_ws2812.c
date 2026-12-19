/* SPDX-License-Identifier: MIT */
#include "example.h"

enum { BIT_RATE = 800000, CYCLES_PER_BIT = 10, BIT_NS = 1250, RESET_US = 300 };

static const char source[] = ".program ws2812\n"
                             ".side_set 1\n"
                             ".out 1 left auto 24\n"
                             "bitloop: out x, 1 side 0 [2]\n"
                             "jmp !x zero_bit   side 1 [2]\n"
                             "jmp bitloop       side 1 [3]\n"
                             "zero_bit: nop     side 0 [3]\n";

/* A fractional divider puts each edge on one of the two adjacent system clocks. */
static bool matches_ns(const pio_clk_tree_t *clk, uint64_t ticks, uint64_t ns)
{
    uint64_t ceiling = pio_clk_ns_to_ticks(clk, ns);
    return ticks == ceiling || ticks + 1U == ceiling;
}

int main(void)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(example_load(&pio, 0, source));
    pio_clk_tree_t clk;
    pio_clk_init_default(&clk);
    pio_sm_config config = pio_sim_sm_get_config(&pio, 0);
    sm_config_set_clkdiv(&config, (float)pio_clk_sys_hz(&clk) / (BIT_RATE * CYCLES_PER_BIT));
    CHECK(pio_sim_sm_try_init(&pio, 0, 0, &config));
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    const uint32_t pixels[] = {0x00FF00U, 0xB3279DU};
    for (unsigned i = 0; i < 2; i++) {
        CHECK(pio_sim_sm_put(&pio, 0, pixels[i] << 8U));
    }
    pio_wire_capture_t capture;
    pio_wire_sample_t samples[98];
    CHECK(pio_wire_capture_begin(&capture, &pio, samples, 98, 1));
    pio_sim_set_cycle_trace(&pio, pio_wire_capture_sample, &capture);
    pio_sim_sm_set_enabled(&pio, 0, true);
    const pio_breakpoint_t edge = {PIO_BREAK_PIN_CHANGE, 0, 0};
    uint64_t period = pio_clk_ns_to_ticks(&clk, BIT_NS);
    CHECK(pio_sim_run_until(&pio, &edge, 1, period).status == PIO_RUN_HIT);
    uint64_t start = pio_sim_get_cycle(&pio);

    /* Measure every high pulse and the period between successive rising edges. */
    uint32_t decoded[2] = {0};
    for (unsigned bit = 0; bit < 48; bit++) {
        pio_run_result_t high = pio_sim_run_until(&pio, &edge, 1, period);
        CHECK(high.status == PIO_RUN_HIT);
        bool one = matches_ns(&clk, high.ticks, 875);
        CHECK(one || matches_ns(&clk, high.ticks, 375));
        unsigned pixel = bit / 24U;
        decoded[pixel] = (decoded[pixel] << 1U) | (one ? 1U : 0U);
        if (bit != 47) {
            pio_run_result_t low = pio_sim_run_until(&pio, &edge, 1, period);
            CHECK(low.status == PIO_RUN_HIT);
            CHECK(matches_ns(&clk, high.ticks + low.ticks, BIT_NS));
            CHECK(matches_ns(&clk, pio_sim_get_cycle(&pio) - start, (bit + 1ULL) * BIT_NS));
        }
    }
    CHECK(decoded[0] == pixels[0] && decoded[1] == pixels[1]);
    uint64_t reset = pio_clk_us_to_ticks(&clk, RESET_US);
    CHECK(pio_sim_run_until(&pio, &edge, 1, reset).status == PIO_RUN_LIMIT);
    CHECK(pio_sim_sm_get_stall_reason(&pio, 0) == PIO_STALL_TX);
    CHECK(!pio_sim_get_pin(&pio, 0));
    const pio_ws2812_format_t format = {0,
                                        (uint32_t)pio_clk_ns_to_ticks(&clk, 375),
                                        (uint32_t)pio_clk_ns_to_ticks(&clk, 875),
                                        (uint32_t)period,
                                        (uint32_t)reset,
                                        1};
    pio_wire_result_t result =
        pio_ws2812_decode(&format, pio_wire_capture_trace(&capture), decoded, 2);
    CHECK(result.status == PIO_WIRE_OK && result.count == 2);
    CHECK(decoded[0] == pixels[0] && decoded[1] == pixels[1]);
    printf("Pixels %06X and %06X at 800 kbit/s, then 300 us low.\n", decoded[0], decoded[1]);
    return 0;
}
