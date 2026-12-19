/* SPDX-License-Identifier: MIT */
#include "example.h"

/* On RP2350B the PIO sees GPIO40 as PIO pin 24 with GPIOBASE set to 16. */
static const char source[] = ".program high_pin\n"
                             ".pio_version rp2350\n"
                             ".fifo putget\n"
                             ".in 1 left\n"
                             "in pins, 1\n"
                             "mov rxfifo[2], isr\n"
                             "mov osr, rxfifo[2]\n"
                             "out x, 1\n"
                             "irq next 3\n";

int main(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *first = pio_chip_pio(&chip, 0);
    pio_sim_t *second = pio_chip_pio(&chip, 1);
    CHECK(pio_sim_try_set_gpio_base(first, 16));
    CHECK(example_load(first, 0, source));
    CHECK(example_load(second, 0, ".program listener\nwait 1 irq 3\nset y, 1\n"));
    pio_sm_config config = pio_sim_sm_get_config(first, 0);
    sm_config_set_in_pins(&config, 24);
    pio_sim_sm_set_config(first, 0, &config);
    pio_sim_set_pin(first, 40, true);
    pio_sim_sync_settle(first);

    const uint8_t masks[PIO_SIM_NUM_PIO] = {1, 1, 0};
    pio_sim_group_enable_sm_mask_in_sync(&chip.grp, masks);
    const pio_chip_breakpoint_t signals[] = {{0, {PIO_BREAK_IRQ, 3, 1}},
                                             {1, {PIO_BREAK_IRQ, 3, 1}}};
    pio_run_result_t event = pio_chip_run_until_any(&chip, signals, 2, 10);
    CHECK(event.status == PIO_RUN_HIT && event.breakpoint == 1 && event.ticks == 5);
    CHECK(pio_sim_sm_get_x(first, 0) == 1);
    CHECK(pio_sim_irq_get(second, 3) && !pio_sim_irq_get(first, 3));
    pio_chip_run(&chip, 2);
    CHECK(!pio_sim_irq_get(second, 3) && pio_sim_sm_get_y(second, 0) == 1);
    puts("PIO0 saved GPIO40 in RX slot 2 and signalled PIO1.");
    return 0;
}
