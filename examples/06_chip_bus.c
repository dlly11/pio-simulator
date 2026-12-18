/* SPDX-License-Identifier: MIT */
#include "example.h"

#include <string.h>

enum { DATA = 0, CLK = 1, HALF_PERIOD = 8 };

static const char sender[] = ".program sender\n"
                             ".side_set 1\n"
                             ".out 1 left auto 8\n"
                             ".clock_div 4\n"
                             "out pins, 1 side 0 [1]\n"
                             "nop         side 1 [1]\n";

static const char receiver[] = ".program receiver\n"
                               ".in 32 left auto 8\n"
                               "wait 1 gpio 1\n"
                               "in pins, 1\n"
                               "wait 0 gpio 1\n";

int main(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *tx = pio_chip_pio(&chip, 0);
    pio_sim_t *rx = pio_chip_pio(&chip, 1);
    CHECK(example_load(tx, 0, sender));
    CHECK(example_load(rx, 0, receiver));

    /* PIO0 owns both outputs. PIO1 observes them through its input registers. */
    pio_sim_gpio_set_function(tx, DATA, PIO_GPIO_FUNC_PIO0);
    pio_sim_gpio_set_function(tx, CLK, PIO_GPIO_FUNC_PIO0);
    pio_sm_config config = pio_sim_sm_get_config(tx, 0);
    sm_config_set_sideset_pins(&config, CLK);
    pio_sim_sm_set_config(tx, 0, &config);
    pio_sim_sm_set_consecutive_pindirs(tx, 0, DATA, 2, true);

    uint8_t message[] = {0xB3, 0x5A, 0xC7, 0x2D};
    uint8_t received[sizeof(message)] = {0};
    dma_channel_config send = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&send, DMA_SIZE_8);
    channel_config_set_dreq(&send, PIO_DMA_DREQ_PIO_TX(0, 0));
    CHECK(pio_dma_channel_try_configure(&chip.dma, 0, &send, pio_dma_addr_txf(0, 0),
                                        pio_dma_addr_mem(message), sizeof(message), true));
    dma_channel_config read = pio_dma_channel_get_default_config(1);
    channel_config_set_transfer_data_size(&read, DMA_SIZE_8);
    channel_config_set_dreq(&read, PIO_DMA_DREQ_PIO_RX(1, 0));
    channel_config_set_read_increment(&read, false);
    channel_config_set_write_increment(&read, true);
    CHECK(pio_dma_channel_try_configure(&chip.dma, 1, &read, pio_dma_addr_mem(received),
                                        pio_dma_addr_rxf(1, 0), sizeof(received), true));

    uint8_t masks[PIO_SIM_NUM_PIO] = {1, 1};
    pio_sim_group_enable_sm_mask_in_sync(&chip.grp, masks);
    const pio_breakpoint_t edge = {PIO_BREAK_PIN_CHANGE, CLK, 0};
    for (unsigned i = 0; i < sizeof(message) * 16U; i++) {
        pio_run_result_t r = pio_chip_run_until(&chip, 1, &edge, 1, 32);
        CHECK(r.status == PIO_RUN_HIT);
        CHECK(r.ticks == (i == 0 ? 16U : HALF_PERIOD));
        CHECK(pio_sim_get_pin(rx, CLK) == (i % 2U == 0U));
    }
    CHECK(!pio_dma_channel_is_busy(&chip.dma, 0));
    CHECK(!pio_dma_channel_is_busy(&chip.dma, 1));
    CHECK(memcmp(message, received, sizeof(message)) == 0);
    printf("PIO0 sent %zu bytes to PIO1 in %llu ns at %llu Hz.\n", sizeof(message),
           (unsigned long long)pio_chip_ticks_to_ns(&chip, pio_sim_get_cycle(tx)),
           (unsigned long long)pio_clk_sys_hz(&chip.clk));
    return 0;
}
