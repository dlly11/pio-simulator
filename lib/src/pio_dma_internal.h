/* SPDX-License-Identifier: MIT */
#ifndef PIO_DMA_INTERNAL_H
#define PIO_DMA_INTERNAL_H
#include "pio_dma.h"
#include "pio_observe.h"
#include "pio_sim_internal.h"

#define DMA_RING_SIZE_MAX 15U

/* RP2350 TRANS_COUNT.MODE. RP2040 channels always use mode zero. */
#define DMA_COUNT_MODE_SELF_TRIGGER 1U
#define DMA_COUNT_MODE_ENDLESS 15U

static inline uint8_t dma_channel_index(uint8_t ch)
{
    return pio_checked_index(ch, PIO_SIM_DMA_NUM_CHANNELS);
}

/* Chip slots retain their hardware numbers when the clock group shrinks. */
static inline bool dma_pio_attached(const pio_dma_t *d, uint8_t slot)
{
    return slot < d->pio_count && d->pio[slot] != NULL &&
           (d->pio_group == NULL || d->pio[slot]->group == d->pio_group);
}

pio_dma_decision_t pio_dma_endpoints_status(const pio_dma_t *d, pio_dma_size_t size,
                                            const pio_dma_addr_t *read,
                                            const pio_dma_addr_t *write);
void pio_dma_raise_irq(pio_dma_t *d, uint8_t ch);
void pio_dma_sniff(pio_dma_t *d, uint32_t value, uint8_t bytes);
#endif
