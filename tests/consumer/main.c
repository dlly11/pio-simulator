/* SPDX-License-Identifier: MIT */
#include "pio.h"

#include <stdio.h>

int main(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *pio = pio_chip_pio(&chip, 0);
    pio_program_t program;
    pio_asm_constants_t constants;
    const char *source = ".program sample\n.clock_div 2.5\n.define *VALUE 5\nset x, VALUE\npush\n";
    if (!pio_asm_assemble_ex(source, NULL, &program, NULL, &constants)) {
        fprintf(stderr, "Line %d %s\n", program.error_line, program.error);
        return 1;
    }

    uint32_t value;
    if (!pio_asm_get_constant(&constants, "VALUE", &value) || value != 5) {
        return 1;
    }
    int offset = pio_sim_add_program_and_init_sm(pio, 0, &program);
    if (offset != 30) {
        return 1;
    }
    pio_sm_config actual = pio_sim_sm_get_config(pio, 0);
    if (actual.wrap_bottom != offset || actual.wrap_top != 31 || actual.clkdiv_int != 2 ||
        actual.clkdiv_frac != 128 || actual.in_dir != PIO_SHIFT_RIGHT) {
        return 1;
    }

    pio_sim_sm_set_enabled(pio, 0, true);
    const pio_breakpoint_t ready = {.kind = PIO_BREAK_RX_READY, .index = 0};
    pio_run_result_t run = pio_chip_run_until(&chip, 0, &ready, 1, 10);
    if (run.status != PIO_RUN_HIT || run.ticks != 5 || pio_sim_sm_get_x(pio, 0) != 5 ||
        pio_sim_get_unwritten_fetches(pio) != 0) {
        return 1;
    }

    pio_sim_snapshot_t sample;
    pio_sim_capture(pio, &sample);
    FILE *stream = tmpfile();
    if (stream == NULL) {
        return 1;
    }
    pio_vcd_t writer;
    bool ok = pio_vcd_begin(&writer, stream, pio_clk_sys_hz(&chip.clk), 1, 1) &&
              pio_vcd_write(&writer, &sample) && pio_vcd_end(&writer);
    if (fclose(stream) != 0 || !ok) {
        return 1;
    }

    printf("PIO v%d executed two instructions in five ticks.\n", PIO_SIM_PIO_VERSION);
    return 0;
}
