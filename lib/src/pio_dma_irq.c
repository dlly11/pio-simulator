/* SPDX-License-Identifier: MIT */
#include "pio_dma_internal.h"

/* The controller implements 12 or 16 channels, always fewer than 32. */
#define CH_VALID_MASK ((UINT32_C(1) << PIO_SIM_DMA_NUM_CHANNELS) - 1U)

static uint8_t line_index(uint8_t line) { return pio_checked_index(line, PIO_SIM_DMA_NUM_IRQS); }

void pio_dma_channel_set_callback(pio_dma_t *d, uint8_t ch, pio_dma_callback_t fn, void *ctx)
{
    pio_dma_channel_t *channel = &d->ch[dma_channel_index(ch)];
    channel->on_complete = fn;
    channel->cb_ctx = ctx;
}

/* Both completion and the quiet-channel null trigger use this path. */
void pio_dma_raise_irq(pio_dma_t *d, uint8_t ch)
{
    const pio_dma_channel_t *channel = &d->ch[ch];
    d->intr |= UINT32_C(1) << ch;
    if (channel->on_complete != NULL) {
        channel->on_complete(d, ch, channel->cb_ctx);
    }
}

void pio_dma_irqn_set_channel_mask_enabled(pio_dma_t *d, uint8_t irq_index, uint32_t channel_mask,
                                           bool enabled)
{
    /* Keep the INTE image clean: only implemented channels have a bit, matching
     * every other register path in this file (intr, get_ints). */
    channel_mask &= CH_VALID_MASK;
    if (enabled) {
        d->inte[line_index(irq_index)] |= channel_mask;
    } else {
        d->inte[line_index(irq_index)] &= ~channel_mask;
    }
}

void pio_dma_irqn_set_channel_enabled(pio_dma_t *d, uint8_t irq_index, uint8_t ch, bool enabled)
{
    pio_dma_irqn_set_channel_mask_enabled(d, irq_index, UINT32_C(1) << dma_channel_index(ch),
                                          enabled);
}

bool pio_dma_irqn_get_channel_status(const pio_dma_t *d, uint8_t irq_index, uint8_t ch)
{
    return (pio_dma_get_ints(d, irq_index) & (UINT32_C(1) << dma_channel_index(ch))) != 0U;
}

void pio_dma_irqn_acknowledge_channel(pio_dma_t *d, uint8_t irq_index, uint8_t ch)
{
    if (!pio_index_valid(irq_index, PIO_SIM_DMA_NUM_IRQS)) {
        return;
    }
    d->intr &= ~(UINT32_C(1) << dma_channel_index(ch));
}

uint32_t pio_dma_get_intr(const pio_dma_t *d) { return d->intr; }

uint32_t pio_dma_get_ints(const pio_dma_t *d, uint8_t irq_index)
{
    uint8_t line = line_index(irq_index);
    return (d->intr & d->inte[line]) | d->intf[line];
}

uint32_t pio_dma_get_inte(const pio_dma_t *d, uint8_t irq_index)
{
    return d->inte[line_index(irq_index)];
}

uint32_t pio_dma_get_intf(const pio_dma_t *d, uint8_t irq_index)
{
    return d->intf[line_index(irq_index)];
}

void pio_dma_irqn_force_channel(pio_dma_t *d, uint8_t irq_index, uint8_t ch, bool on)
{
    uint32_t bit = UINT32_C(1) << dma_channel_index(ch);
    if (on) {
        d->intf[line_index(irq_index)] |= bit;
    } else {
        d->intf[line_index(irq_index)] &= ~bit;
    }
}
