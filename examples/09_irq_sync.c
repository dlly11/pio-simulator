/* SPDX-License-Identifier: MIT */
#include "example.h"

static int install(pio_sim_t *pio, uint8_t sm, const char *source)
{
    pio_program_t program;
    CHECK(pio_asm_assemble(source, NULL, &program));
    int offset = pio_sim_add_program(pio, &program);
    CHECK(offset >= 0);
    pio_sm_config c;
    CHECK(pio_asm_get_program_config(&program, (uint8_t)offset, &c));
    CHECK(pio_sim_sm_try_init(pio, sm, (uint8_t)offset, &c));
    return 0;
}

int main(void)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(pio_sim_claim_sm_mask(&pio, 3));
    CHECK(install(&pio, 0, ".program sender\nirq wait 4\nset x, 1\n") == 0);
    CHECK(install(&pio, 1, ".program receiver\nwait 1 irq 4\nset y, 1\n") == 0);
    pio_sim_enable_sm_mask_in_sync(&pio, 3);

    pio_sim_tick(&pio); /* Sender sets the flag. Both machines wait. */
    CHECK(pio_sim_irq_get(&pio, 4));
    CHECK(pio_sim_sm_is_stalled(&pio, 0) && pio_sim_sm_is_stalled(&pio, 1));
    pio_sim_tick(&pio); /* WAIT sees and clears the flag. */
    CHECK(!pio_sim_irq_get(&pio, 4));
    CHECK(pio_sim_sm_is_stalled(&pio, 0) && !pio_sim_sm_is_stalled(&pio, 1));
    pio_sim_tick(&pio);
    CHECK(pio_sim_sm_get_y(&pio, 1) == 1 && pio_sim_sm_get_x(&pio, 0) == 0);
    pio_sim_tick(&pio);
    CHECK(pio_sim_sm_get_x(&pio, 0) == 1);
    puts("Two state machines completed an IRQ handshake in four clocks.");
    return 0;
}
