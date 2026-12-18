/* SPDX-License-Identifier: MIT */
/* One isolated simulator per test case. No test framework required. */
#include "example.h"

static int test_reverse(uint32_t input, uint32_t expected)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(example_load(&pio, 0, ".program reverse\npull\nmov isr, ::osr\npush\n"));
    CHECK(pio_sim_sm_put(&pio, 0, input));
    pio_sim_sm_set_enabled(&pio, 0, true);

    CHECK(pio_sim_run_until_rx(&pio, 0, 10) == 3);
    uint32_t result;
    CHECK(pio_sim_sm_get(&pio, 0, &result));
    CHECK(result == expected);
    CHECK(pio_sim_sm_get_fdebug(&pio, 0) == 0);
    CHECK(pio_sim_get_unwritten_fetches(&pio) == 0);
    return 0;
}

int main(void)
{
    CHECK(test_reverse(1, 0x80000000U) == 0);
    CHECK(test_reverse(0xF0000000U, 0xFU) == 0);
    CHECK(test_reverse(0x12345678U, 0x1E6A2C48U) == 0);
    puts("Three bit-reversal tests passed.");
    return 0;
}
