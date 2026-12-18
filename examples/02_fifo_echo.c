/* SPDX-License-Identifier: MIT */
#include "example.h"

int main(void)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(example_load(&pio, 0, ".program echo\npull\nmov isr, osr\npush\n"));
    pio_sim_sm_set_enabled(&pio, 0, true);

    /* Fill RX, then let the fifth PUSH block. */
    for (uint32_t word = 1; word <= 5; word++) {
        CHECK(pio_sim_sm_put(&pio, 0, word));
        pio_sim_run(&pio, 3);
    }
    CHECK(pio_sim_sm_is_rx_fifo_full(&pio, 0));
    CHECK(pio_sim_sm_get_stall_reason(&pio, 0) == PIO_STALL_RX);
    char reason[128];
    CHECK(pio_sim_describe_stall(&pio, 0, reason, sizeof(reason)));
    puts(reason);

    /* Each read frees one slot. The blocked PUSH completes on the next tick. */
    for (uint32_t word = 1; word <= 5; word++) {
        uint32_t received;
        CHECK(pio_sim_sm_get(&pio, 0, &received));
        CHECK(received == word);
        pio_sim_tick(&pio);
    }
    CHECK(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    CHECK(pio_sim_sm_get_stall_reason(&pio, 0) == PIO_STALL_TX);
    puts("All five words arrived in order.");
    return 0;
}
