/* SPDX-License-Identifier: MIT */
#include "fixture.h"

pio_sim_t pio;
pio_sm_config cfg;

void setUp(void)
{
    pio_sim_init(&pio);
    cfg = pio_get_default_sm_config();
}
void tearDown(void) { (void)0; }

/* Load a program at offset 0, apply cfg (spanning wrap over the program unless
 * the test already set a custom wrap), init + enable SM0. */
void load_prog(const uint16_t *prog, uint8_t n)
{
    pio_sim_load(&pio, 0, prog, n);
    if ((cfg.wrap_bottom == 0U) && (cfg.wrap_top == PIO_SIM_INSN_COUNT - 1U)) {
        sm_config_set_wrap(&cfg, 0, (uint8_t)(n - 1U));
    }
    pio_sim_sm_init(&pio, 0, 0, &cfg);
    pio_sim_sm_set_enabled(&pio, 0, true);
}
