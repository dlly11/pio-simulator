/* SPDX-License-Identifier: MIT */
#include "example.h"

#include <string.h>

int main(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *pio = pio_chip_pio(&chip, 0);
    CHECK(example_load(pio, 0, ".program capture\n.fifo rx\n.in 32 left auto 8\nin pins, 2\n"));

    /* Four two-bit samples per byte. Bypass still leaves one input register,
     * so the first sample is the initial 00 and the next comes from tick 0. */
    const uint8_t pattern[] = {0x1B, 0xE4, 0x55, 0xAA};
    pio_stimulus_t events[30];
    pio_sim_set_input_sync_bypass(pio, 3);
    for (unsigned i = 1; i < 16; i++) {
        unsigned pair = (unsigned)pattern[i / 4U] >> (6U - 2U * (i % 4U));
        for (uint8_t pin = 0; pin < 2; pin++) {
            bool high = (pair & (1U << pin)) != 0U;
            events[((i - 1U) * 2U) + pin] =
                (pio_stimulus_t){i - 1U, pin, high ? PIO_DRIVE_HIGH : PIO_DRIVE_LOW};
        }
    }
    CHECK(pio_sim_set_stimulus(pio, events, 30));

    uint8_t capture[sizeof(pattern)] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    CHECK(pio_dma_channel_try_configure(&chip.dma, 0, &c, pio_dma_addr_mem(capture),
                                        pio_dma_addr_rxf(0, 0), sizeof(capture), true));
    pio_dma_sniffer_enable(&chip.dma, 0, PIO_DMA_SNIFF_SUM, true);
    pio_sim_sm_set_enabled(pio, 0, true);
    const pio_breakpoint_t done = {PIO_BREAK_DMA_COMPLETE, 0, 0};
    pio_run_result_t result = pio_chip_run_until(&chip, 0, &done, 1, 32);
    CHECK(result.status == PIO_RUN_HIT && result.ticks == 16);
    CHECK(!pio_dma_channel_is_busy(&chip.dma, 0));
    CHECK(memcmp(pattern, capture, sizeof(pattern)) == 0);
    CHECK(pio_dma_sniffer_get_data_accumulator(&chip.dma) == 510);
    puts("Captured 16 two-pin samples in 16 clocks. DMA checksum matched.");
    return 0;
}
