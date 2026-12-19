/* SPDX-License-Identifier: MIT */
#include "example.h"

#include <string.h>

enum { MOSI = 0, SCK = 1 };

static const char source[] = ".program spi_tx\n"
                             ".side_set 1\n"
                             ".out 1 left auto 8\n"
                             "out pins, 1 side 0 [1]\n"
                             "nop         side 1 [1]\n";

int main(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *pio = pio_chip_pio(&chip, 0);
    CHECK(example_load(pio, 0, source));
    pio_sm_config config = pio_sim_sm_get_config(pio, 0);
    sm_config_set_sideset_pins(&config, SCK);
    pio_sim_sm_set_config(pio, 0, &config);
    pio_sim_sm_set_consecutive_pindirs(pio, 0, MOSI, 2, true);

    /* A byte write to TXF replicates the byte across all four bus lanes. */
    uint8_t message[] = {0xB3, 0x5A, 0xC7, 0x01, 0xA5, 0xFF};
    dma_channel_config dma = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&dma, PIO_DMA_DREQ_PIO_TX(0, 0));
    channel_config_set_transfer_data_size(&dma, DMA_SIZE_8);
    CHECK(pio_dma_channel_try_configure(&chip.dma, 0, &dma, pio_dma_addr_txf(0, 0),
                                        pio_dma_addr_mem(message), sizeof(message), true));
    pio_wire_capture_t capture;
    pio_wire_sample_t samples[150];
    CHECK(pio_wire_capture_begin(&capture, pio, samples, 150, (1U << MOSI) | (1U << SCK)));
    pio_sim_set_cycle_trace(pio, pio_wire_capture_sample, &capture);
    pio_sim_sm_set_enabled(pio, 0, true);

    /* SPI mode 0 samples MOSI on rising edges. Each half-period is two ticks. */
    const pio_breakpoint_t edge = {PIO_BREAK_PIN_CHANGE, SCK, 0};
    uint8_t received[sizeof(message)] = {0};
    for (size_t i = 0; i < sizeof(message); i++) {
        for (unsigned bit = 0; bit < 8; bit++) {
            pio_run_result_t rise = pio_chip_run_until(&chip, 0, &edge, 1, 10);
            CHECK(rise.status == PIO_RUN_HIT && pio_sim_get_pin(pio, SCK));
            CHECK(rise.ticks == (i == 0 && bit == 0 ? 5U : 2U));
            bool high = pio_sim_get_pin(pio, MOSI);
            received[i] = (uint8_t)(((unsigned)received[i] << 1U) | (high ? 1U : 0U));
            pio_run_result_t fall = pio_chip_run_until(&chip, 0, &edge, 1, 10);
            CHECK(fall.status == PIO_RUN_HIT && fall.ticks == 2);
        }
    }
    CHECK(!pio_dma_channel_is_busy(&chip.dma, 0));
    CHECK(pio_dma_channel_get_trans_count(&chip.dma, 0) == 0);
    CHECK(memcmp(message, received, sizeof(message)) == 0);
    CHECK(pio_chip_run_until(&chip, 0, &edge, 1, 8).status == PIO_RUN_LIMIT);
    const pio_spi_format_t format = {SCK, MOSI, UINT8_MAX, 0, false, 2, 0};
    pio_wire_result_t result =
        pio_spi_decode(&format, pio_wire_capture_trace(&capture), received, sizeof received);
    CHECK(result.status == PIO_WIRE_OK && result.count == sizeof message);
    CHECK(memcmp(message, received, sizeof message) == 0);
    printf("SPI mode 0 transferred %zu bytes using byte-wide DMA.\n", sizeof(message));
    return 0;
}
