/* SPDX-License-Identifier: MIT */
#include "pio.h"

#include <stdlib.h>

/* Independent CLI oracle using the ordinary tick path and cycle callback. */
int main(void)
{
    const char *source = ".program uart_tx\n.side_set 1 opt\n"
                         "pull side 1 [7]\nset x, 7 side 0 [7]\n"
                         "bitloop: out pins, 1\njmp x-- bitloop [6]\n";
    pio_program_t program;
    pio_sim_t pio;
    pio_sim_init(&pio);
    if (!pio_asm_assemble(source, NULL, &program) ||
        pio_sim_add_program_and_init_sm(&pio, 0, &program) != 28) {
        return EXIT_FAILURE;
    }
    pio_sm_config config = pio_sim_sm_get_config(&pio, 0);
    sm_config_set_out_pins(&config, 0, 1);
    sm_config_set_sideset_pins(&config, 0);
    pio_sim_sm_set_config(&pio, 0, &config);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    pio_clk_tree_t clock;
    pio_clk_init_default(&clock);
    pio_vcd_t writer;
    if (!pio_sim_sm_put(&pio, 0, 0x41) ||
        !pio_vcd_begin_clock(&writer, stdout, &clock, UINT64_MAX, 1)) {
        return EXIT_FAILURE;
    }
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_snapshot_t initial;
    pio_sim_capture(&pio, &initial);
    if (!pio_vcd_write(&writer, &initial)) {
        return EXIT_FAILURE;
    }
    pio_sim_set_cycle_trace(&pio, pio_vcd_trace, &writer);
    pio_sim_run(&pio, 100);
    return pio_vcd_end(&writer) && pio_sim_sm_get_pc(&pio, 0) == 28 &&
                   pio_sim_sm_get_stall_reason(&pio, 0) == PIO_STALL_TX
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
