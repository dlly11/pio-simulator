/* SPDX-License-Identifier: MIT */
#include "pio_dma_internal.h"

#include <string.h>

#define DMA_COUNT_MODE_SHIFT 28U

/* ── Endpoints ─────────────────────────────────────────────────────────────── */

pio_dma_addr_t pio_dma_addr_mem(void *p)
{
    pio_dma_addr_t a = {PIO_DMA_ADDR_MEM, (unsigned char *)p, 0, 0, 0};
    return a;
}

pio_dma_addr_t pio_dma_addr_txf(uint8_t pio_index, uint8_t sm)
{
    pio_dma_addr_t a = {PIO_DMA_ADDR_PIO_TXF, NULL, pio_index, sm, 0};
    return a;
}

pio_dma_addr_t pio_dma_addr_rxf(uint8_t pio_index, uint8_t sm)
{
    return pio_dma_addr_rxf_offset(pio_index, sm, 0);
}

pio_dma_addr_t pio_dma_addr_rxf_offset(uint8_t pio_index, uint8_t sm, uint8_t offset)
{
    pio_dma_addr_t a = {PIO_DMA_ADDR_PIO_RXF, NULL, pio_index, sm, offset};
    return a;
}

/* ── Lifecycle / configuration ─────────────────────────────────────────────── */

void pio_dma_init(pio_dma_t *d, pio_sim_t *const *pios, uint8_t pio_count)
{
    (void)memset(d, 0, sizeof(*d));
    if (pio_count > PIO_SIM_NUM_PIO) {
        pio_count = PIO_SIM_NUM_PIO;
    }
    for (uint8_t i = 0; i < pio_count; i++) {
        d->pio[i] = pios[i];
    }
    d->pio_count = pio_count;
    for (uint8_t c = 0; c < PIO_SIM_DMA_NUM_CHANNELS; c++) {
        d->ch[c].ctrl = pio_dma_channel_get_default_config(c);
    }
}

dma_channel_config pio_dma_channel_get_default_config(uint8_t ch)
{
    dma_channel_config c;
    (void)memset(&c, 0, sizeof(c));
    c.data_size = DMA_SIZE_32;
    c.read_update = DMA_ADDRESS_UPDATE_INCREMENT;
    c.chain_to = dma_channel_index(ch); /* self: no chain */
    c.treq_sel = PIO_DMA_TREQ_FORCE;
    return c;
}

uint32_t dma_encode_transfer_count(uint32_t count)
{
#if PIO_SIM_HAS_DMA_MODES
    return count & 0x0FFFFFFFU;
#else
    return count;
#endif
}

#if PIO_SIM_HAS_DMA_MODES
static bool valid_count_mode(uint32_t mode)
{
    return mode == 0U || mode == DMA_COUNT_MODE_SELF_TRIGGER || mode == DMA_COUNT_MODE_ENDLESS;
}

uint32_t dma_encode_transfer_count_with_self_trigger(uint32_t count)
{
    return (DMA_COUNT_MODE_SELF_TRIGGER << DMA_COUNT_MODE_SHIFT) | dma_encode_transfer_count(count);
}

uint32_t dma_encode_endless_transfer_count(void) { return UINT32_MAX; }
#endif

void channel_config_set_read_address_update_type(dma_channel_config *c,
                                                 dma_address_update_type_t mode)
{
    c->read_update = mode;
}

void channel_config_set_write_address_update_type(dma_channel_config *c,
                                                  dma_address_update_type_t mode)
{
    c->write_update = mode;
}

void channel_config_set_read_increment(dma_channel_config *c, bool incr)
{
    c->read_update = incr ? DMA_ADDRESS_UPDATE_INCREMENT : DMA_ADDRESS_UPDATE_NONE;
}

void channel_config_set_write_increment(dma_channel_config *c, bool incr)
{
    c->write_update = incr ? DMA_ADDRESS_UPDATE_INCREMENT : DMA_ADDRESS_UPDATE_NONE;
}

void channel_config_set_dreq(dma_channel_config *c, uint8_t dreq) { c->treq_sel = dreq; }

void channel_config_set_chain_to(dma_channel_config *c, uint8_t chain_to)
{
    c->chain_to = dma_channel_index(chain_to);
}

void channel_config_set_transfer_data_size(dma_channel_config *c, pio_dma_size_t size)
{
    /* Only 8/16/32-bit elements fit in a transfer word. */
    if ((unsigned)size > (unsigned)DMA_SIZE_32) {
        size = DMA_SIZE_32;
    }
    c->data_size = size;
}

void channel_config_set_ring(dma_channel_config *c, bool write, uint8_t size_bits)
{
    /* The setter clamps to the largest supported ring (32 KiB). */
    if (size_bits > DMA_RING_SIZE_MAX) {
        size_bits = DMA_RING_SIZE_MAX;
    }
    c->ring_sel = write;
    c->ring_size = size_bits;
}

void channel_config_set_bswap(dma_channel_config *c, bool bswap) { c->bswap = bswap; }

void channel_config_set_irq_quiet(dma_channel_config *c, bool irq_quiet)
{
    c->irq_quiet = irq_quiet;
}

void channel_config_set_high_priority(dma_channel_config *c, bool high_priority)
{
    c->high_priority = high_priority;
}

void channel_config_set_sniff_enable(dma_channel_config *c, bool sniff_enable)
{
    c->sniff_en = sniff_enable;
}

static bool valid_endpoint(const pio_dma_t *d, const pio_dma_addr_t *addr, pio_dma_addr_kind_t fifo)
{
    if (addr->kind == PIO_DMA_ADDR_MEM) {
        return addr->mem != NULL;
    }
    return addr->kind == fifo && addr->sm < PIO_SIM_NUM_SM && addr->pio_index < d->pio_count;
}

/* Checked configuration and the transfer engine accept the same endpoints.
 * Only narrow RX FIFO reads can select a nonzero byte lane. */
pio_dma_decision_t pio_dma_endpoints_status(const pio_dma_t *d, pio_dma_size_t size,
                                            const pio_dma_addr_t *read, const pio_dma_addr_t *write)
{
    bool valid_lane =
        read->byte_offset == 0U ||
        (read->kind == PIO_DMA_ADDR_PIO_RXF && ((size == DMA_SIZE_8 && read->byte_offset < 4U) ||
                                                (size == DMA_SIZE_16 && read->byte_offset == 2U)));
    if ((unsigned)size > (unsigned)DMA_SIZE_32 || !valid_lane ||
        !valid_endpoint(d, read, PIO_DMA_ADDR_PIO_RXF) ||
        !valid_endpoint(d, write, PIO_DMA_ADDR_PIO_TXF) || write->byte_offset != 0U) {
        return PIO_DMA_INVALID;
    }
    if ((read->kind != PIO_DMA_ADDR_MEM && !dma_pio_attached(d, read->pio_index)) ||
        (write->kind != PIO_DMA_ADDR_MEM && !dma_pio_attached(d, write->pio_index))) {
        return PIO_DMA_DETACHED;
    }
    return PIO_DMA_READY;
}

bool pio_dma_channel_try_configure(pio_dma_t *d, uint8_t ch, const dma_channel_config *c,
                                   pio_dma_addr_t write_addr, pio_dma_addr_t read_addr,
                                   uint32_t trans_count, bool trigger)
{
    if (d == NULL || c == NULL || ch >= PIO_SIM_DMA_NUM_CHANNELS || d->ch[ch].busy ||
        (unsigned)c->data_size > (unsigned)DMA_SIZE_32 || c->ring_size > DMA_RING_SIZE_MAX ||
        c->chain_to >= PIO_SIM_DMA_NUM_CHANNELS ||
        pio_dma_endpoints_status(d, c->data_size, &read_addr, &write_addr) != PIO_DMA_READY) {
        return false;
    }
#if PIO_SIM_HAS_DMA_MODES
    if (!valid_count_mode(trans_count >> DMA_COUNT_MODE_SHIFT)) {
        return false;
    }
    const unsigned max_update = DMA_ADDRESS_UPDATE_DECREMENT;
#else
    const unsigned max_update = DMA_ADDRESS_UPDATE_INCREMENT;
#endif
    if ((unsigned)c->read_update > max_update || (unsigned)c->write_update > max_update) {
        return false;
    }
    uint8_t block = c->treq_sel / 8U;
    if (c->treq_sel > PIO_DMA_TREQ_FORCE ||
        (c->treq_sel < PIO_DMA_TREQ_TIMER(0) && !dma_pio_attached(d, block))) {
        return false;
    }
    pio_dma_channel_configure(d, ch, c, write_addr, read_addr, trans_count, trigger);
    return true;
}

void pio_dma_channel_configure(pio_dma_t *d, uint8_t ch, const dma_channel_config *c,
                               pio_dma_addr_t write_addr, pio_dma_addr_t read_addr,
                               uint32_t trans_count, bool trigger)
{
    uint8_t index = dma_channel_index(ch);
    pio_dma_channel_t *chan = &d->ch[index];
    chan->ctrl = *c;
    /* Hand-built configs bypass the setters. */
    channel_config_set_transfer_data_size(&chan->ctrl, c->data_size);
    channel_config_set_chain_to(&chan->ctrl, c->chain_to);
    chan->write_addr = write_addr;
    chan->read_addr = read_addr;
    chan->trans_count_reload = trans_count;
    chan->en = true;
    if (trigger) {
        pio_dma_start_channel_mask(d, UINT32_C(1) << index);
    }
}

void pio_dma_channel_set_enabled(pio_dma_t *d, uint8_t ch, bool en)
{
    d->ch[dma_channel_index(ch)].en = en;
}

void pio_dma_start_channel_mask(pio_dma_t *d, uint32_t mask)
{
    for (uint8_t c = 0; c < PIO_SIM_DMA_NUM_CHANNELS; c++) {
        if ((mask & ((uint32_t)1U << c)) == 0U) {
            continue;
        }
        pio_dma_channel_t *chan = &d->ch[c];
        if (!chan->en || chan->busy) {
            continue;
        }
#if PIO_SIM_HAS_DMA_MODES
        chan->count_mode = (uint8_t)(chan->trans_count_reload >> DMA_COUNT_MODE_SHIFT);
        if (!valid_count_mode(chan->count_mode)) {
            continue; /* reserved mode */
        }
#endif
        chan->trans_count = dma_encode_transfer_count(chan->trans_count_reload);
        if (chan->trans_count == 0U) {
            /* NULL trigger: the channel does not start. In IRQ_QUIET mode
             * this is the moment the deferred completion IRQ fires (the
             * control-block chain termination idiom). */
            if (chan->trans_count_reload == 0U && chan->ctrl.irq_quiet) {
                pio_dma_raise_irq(d, c);
            }
            continue;
        }
        chan->busy = true;
    }
}

void pio_dma_channel_abort_mask(pio_dma_t *d, uint32_t mask)
{
    for (uint8_t c = 0; c < PIO_SIM_DMA_NUM_CHANNELS; c++) {
        if ((mask & ((uint32_t)1U << c)) != 0U) {
            d->ch[c].busy = false; /* atomic transfers: nothing in flight */
        }
    }
}

void pio_dma_channel_abort(pio_dma_t *d, uint8_t ch)
{
    pio_dma_channel_abort_mask(d, (uint32_t)1U << dma_channel_index(ch));
}

bool pio_dma_channel_is_busy(const pio_dma_t *d, uint8_t ch)
{
    return d->ch[dma_channel_index(ch)].busy;
}

uint32_t pio_dma_channel_get_trans_count(const pio_dma_t *d, uint8_t ch)
{
    return d->ch[dma_channel_index(ch)].trans_count;
}
