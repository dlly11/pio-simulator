/* SPDX-License-Identifier: MIT */
#include "example.h"

int main(int argc, char **argv)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(example_load(&pio, 0, ".program pulse\n.set 1\npull\nset pins, 1 [2]\nset pins, 0\n"));
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    pio_sim_sm_set_enabled(&pio, 0, true);

    pio_clk_tree_t clk;
    pio_clk_init_default(&clk);
    FILE *file = argc == 2 ? fopen(argv[1], "w") : stdout;
    CHECK(file != NULL);
    pio_vcd_t writer;
    CHECK(pio_vcd_begin(&writer, file, pio_clk_sys_hz(&clk), 1, 1));
    pio_sim_snapshot_t initial;
    pio_sim_capture(&pio, &initial);
    CHECK(pio_vcd_write(&writer, &initial));
    pio_sim_set_cycle_trace(&pio, pio_vcd_trace, &writer);

    /* The trace starts with a stalled PULL and shows its release on tick 4. */
    pio_sim_run(&pio, 3);
    CHECK(pio_sim_sm_put(&pio, 0, 1));
    pio_sim_run(&pio, 6);
    pio_sim_set_cycle_trace(&pio, NULL, NULL);
    CHECK(pio_vcd_end(&writer));
    if (file != stdout) {
        CHECK(fclose(file) == 0);
    }
    CHECK(!pio_sim_get_pin(&pio, 0));
    CHECK(pio_sim_sm_get_stall_reason(&pio, 0) == PIO_STALL_TX);
    return 0;
}
