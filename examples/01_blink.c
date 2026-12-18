/* SPDX-License-Identifier: MIT */
#include "pio.h"

#include <stdio.h>

int main(void)
{
    const char *source = ".program blink\nset pins, 1 [1]\nset pins, 0 [1]\n";
    pio_sim_t pio;
    pio_sim_init(&pio);
    pio_program_t program;
    if (!pio_asm_assemble(source, NULL, &program)) {
        fprintf(stderr, "Line %d %s\n", program.error_line, program.error);
        return 1;
    }
    pio_sm_config config = pio_get_default_sm_config();
    sm_config_set_set_pins(&config, 0, 1);
    pio_sim_sm_init(&pio, 0, 0, &config);
    if (!pio_asm_load_program(&pio, 0, 0, &program)) {
        return 1;
    }
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    pio_sim_sm_set_enabled(&pio, 0, true);

    for (unsigned tick = 0; tick < 8; tick++) {
        pio_sim_tick(&pio);
        bool high = pio_sim_get_pin(&pio, 0);
        putchar(high ? '1' : '0');
        if (high != (tick % 4U < 2U)) {
            return 1;
        }
    }
    putchar('\n');
    return 0;
}
