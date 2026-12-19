/* SPDX-License-Identifier: MIT */
#include "fixture.h"

pio_sim_t pio;
pio_dma_t dma;

void setUp(void)
{
    pio_sim_init(&pio);
    pio_sim_t *blocks[] = {&pio};
    pio_dma_init(&dma, blocks, 1);
}

void tearDown(void) { (void)0; }

/* Load a program at offset 0, wrap over it, init + enable SM0. */
static void load_prog(const uint16_t *prog, uint8_t n)
{
    pio_sim_load(&pio, 0, prog, n);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, 0, (uint8_t)(n - 1U));
    pio_sim_sm_init(&pio, 0, 0, &c);
    pio_sim_sm_set_enabled(&pio, 0, true);
}

/* TX->OSR->ISR->RX echo, to round-trip DMA data through a state machine. */
void load_echo_prog(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_mov(PIO_DST_ISR, PIO_MOV_NONE, PIO_SRC_OSR),
        pio_sim_encode_push(false, true),
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 0),
    };
    load_prog(prog, 4);
}

/* One combined system tick: SMs first, then the DMA services the FIFOs. */
void tick_all(int n)
{
    for (int i = 0; i < n; i++) {
        pio_sim_tick(&pio);
        (void)pio_dma_tick(&dma);
    }
}

/* Feed `in` to SM0 TX on channel 0 and drain RX to `out` on channel 1. */
void configure_echo_pair(uint32_t *in, uint32_t *out, uint32_t n)
{
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(in), n, true);

    c = pio_dma_channel_get_default_config(1);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(out), pio_dma_addr_rxf(0, 0), n, true);
}
