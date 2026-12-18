/* SPDX-License-Identifier: MIT */
#include "pio_dma.h"

#include "pio_dma_internal.h"
#include "pio_sim_internal.h"

#include <stddef.h>
#include <string.h>

#define CH_IDX(ch) pio_checked_index((ch), PIO_SIM_DMA_NUM_CHANNELS)
#define LINE_IDX(l) pio_checked_index((l), PIO_SIM_DMA_NUM_IRQS)
/* Bit mask of implemented channels (NUM_CHANNELS is 12/16, always < 32). */
#define CH_VALID_MASK (((uint32_t)1U << PIO_SIM_DMA_NUM_CHANNELS) - 1U)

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
    c.chain_to = CH_IDX(ch); /* self: no chain */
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
uint32_t dma_encode_transfer_count_with_self_trigger(uint32_t count)
{
    return 0x10000000U | dma_encode_transfer_count(count);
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
    /* Only real channels can be chained to; keep the field in range so the
     * `1u << chain_to` trigger in dma_advance is always well-defined. */
    c->chain_to = (uint8_t)(chain_to % PIO_SIM_DMA_NUM_CHANNELS);
}
void channel_config_set_transfer_data_size(dma_channel_config *c, pio_dma_size_t size)
{
    /* Only 8/16/32-bit elements exist; clamp so elem_bytes (1u << size) can never
     * exceed 4 and overrun the 4-byte transfer word. */
    if ((unsigned)size > (unsigned)DMA_SIZE_32) {
        size = DMA_SIZE_32;
    }
    c->data_size = size;
}
void channel_config_set_ring(dma_channel_config *c, bool write, uint8_t size_bits)
{
    /* Hardware RING_SIZE is a 4-bit field (0..15); clamp so a stray larger value
     * matches silicon truncation rather than widening the wrap window. */
    if (size_bits > 15U) {
        size_bits = 15U;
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

static bool valid_lane(const pio_dma_addr_t *addr, pio_dma_size_t size)
{
    if (addr->byte_offset == 0U) {
        return true;
    }
    return addr->kind == PIO_DMA_ADDR_PIO_RXF && ((size == DMA_SIZE_8 && addr->byte_offset < 4U) ||
                                                  (size == DMA_SIZE_16 && addr->byte_offset == 2U));
}

static bool valid_endpoint(const pio_dma_t *d, const pio_dma_addr_t *addr, bool write)
{
    if (addr->kind == PIO_DMA_ADDR_MEM) {
        return addr->mem != NULL;
    }
    return addr->kind == (write ? PIO_DMA_ADDR_PIO_TXF : PIO_DMA_ADDR_PIO_RXF) &&
           addr->sm < PIO_SIM_NUM_SM && addr->pio_index < d->pio_count &&
           d->pio[addr->pio_index] != NULL;
}

bool pio_dma_channel_try_configure(pio_dma_t *d, uint8_t ch, const dma_channel_config *c,
                                   pio_dma_addr_t write_addr, pio_dma_addr_t read_addr,
                                   uint32_t trans_count, bool trigger)
{
    if (d == NULL || c == NULL || ch >= PIO_SIM_DMA_NUM_CHANNELS || d->ch[ch].busy ||
        (unsigned)c->data_size > (unsigned)DMA_SIZE_32 || c->ring_size > 15U ||
        c->chain_to >= PIO_SIM_DMA_NUM_CHANNELS || !valid_lane(&read_addr, c->data_size) ||
        !valid_lane(&write_addr, c->data_size) || !valid_endpoint(d, &write_addr, true) ||
        !valid_endpoint(d, &read_addr, false)) {
        return false;
    }
#if PIO_SIM_HAS_DMA_MODES
    uint32_t mode = trans_count >> 28U;
    if (mode > 1U && mode != 15U) {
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
        (c->treq_sel < PIO_DMA_TREQ_TIMER(0) && (block >= d->pio_count || d->pio[block] == NULL))) {
        return false;
    }
    pio_dma_channel_configure(d, ch, c, write_addr, read_addr, trans_count, trigger);
    return true;
}

void pio_dma_channel_configure(pio_dma_t *d, uint8_t ch, const dma_channel_config *c,
                               pio_dma_addr_t write_addr, pio_dma_addr_t read_addr,
                               uint32_t trans_count, bool trigger)
{
    pio_dma_channel_t *chan = &d->ch[CH_IDX(ch)];
    chan->ctrl = *c;
    /* data_size is a directly-writable field; clamp on this register-write path
     * too (a caller may build the config struct by hand, bypassing the clamping
     * setter) so elem_bytes (1u << size) can never exceed 4 and overrun the
     * 4-byte transfer word, mirroring the ring_size/chain_to guards. */
    if ((unsigned)chan->ctrl.data_size > (unsigned)DMA_SIZE_32) {
        chan->ctrl.data_size = DMA_SIZE_32;
    }
    chan->write_addr = write_addr;
    chan->read_addr = read_addr;
    chan->trans_count_reload = trans_count;
    chan->en = true;
    if (trigger) {
        pio_dma_start_channel_mask(d, (uint32_t)1U << CH_IDX(ch));
    }
}

void pio_dma_channel_set_enabled(pio_dma_t *d, uint8_t ch, bool en) { d->ch[CH_IDX(ch)].en = en; }

/* Raise the completion flag for `ch` and run its callback. */
static void dma_raise_irq(pio_dma_t *d, uint8_t ch)
{
    d->intr |= (uint32_t)1U << CH_IDX(ch);
    if (d->ch[CH_IDX(ch)].on_complete != NULL) {
        d->ch[CH_IDX(ch)].on_complete(d, ch, d->ch[CH_IDX(ch)].cb_ctx);
    }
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
        chan->count_mode = (uint8_t)(chan->trans_count_reload >> 28U);
        if (chan->count_mode > 1U && chan->count_mode != 15U) {
            continue; /* reserved mode */
        }
#endif
        chan->trans_count = dma_encode_transfer_count(chan->trans_count_reload);
        if (chan->trans_count == 0U) {
            /* NULL trigger: the channel does not start. In IRQ_QUIET mode
             * this is the moment the deferred completion IRQ fires (the
             * control-block chain termination idiom). */
            if (chan->trans_count_reload == 0U && chan->ctrl.irq_quiet) {
                dma_raise_irq(d, c);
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
    pio_dma_channel_abort_mask(d, (uint32_t)1U << CH_IDX(ch));
}

bool pio_dma_channel_is_busy(const pio_dma_t *d, uint8_t ch) { return d->ch[CH_IDX(ch)].busy; }

uint32_t pio_dma_channel_get_trans_count(const pio_dma_t *d, uint8_t ch)
{
    return d->ch[CH_IDX(ch)].trans_count;
}

void pio_dma_channel_set_callback(pio_dma_t *d, uint8_t ch, pio_dma_callback_t fn, void *ctx)
{
    d->ch[CH_IDX(ch)].on_complete = fn;
    d->ch[CH_IDX(ch)].cb_ctx = ctx;
}

/* ── Pacing timers ─────────────────────────────────────────────────────────── */

void pio_dma_timer_set_fraction(pio_dma_t *d, uint8_t timer, uint16_t numerator,
                                uint16_t denominator)
{
    timer = pio_checked_index(timer, PIO_SIM_DMA_NUM_TIMERS);
    d->timer[timer].num = numerator;
    d->timer[timer].den = denominator;
    d->timer[timer].accum = 0;
    d->timer[timer].credit = false;
}

static void dma_timers_tick(pio_dma_t *d)
{
    for (uint8_t t = 0; t < PIO_SIM_DMA_NUM_TIMERS; t++) {
        if (d->timer[t].den == 0U) {
            continue;
        }
        d->timer[t].accum += d->timer[t].num;
        if (d->timer[t].accum >= d->timer[t].den) {
            d->timer[t].accum -= d->timer[t].den;
            d->timer[t].credit = true; /* level request; not accumulated */
        }
    }
}

/* ── Transfer engine ───────────────────────────────────────────────────────── */

static uint8_t elem_bytes(pio_dma_size_t size) { return (uint8_t)(1U << (unsigned)size); }

/* Is the channel's TREQ asserted this tick? (Timer credits are consumed on
 * transfer, in dma_transfer_one.) */
static bool dma_treq_ready(const pio_dma_t *d, const pio_dma_channel_t *chan)
{
    uint8_t treq = chan->ctrl.treq_sel;
    if (treq == PIO_DMA_TREQ_FORCE) {
        return true;
    }
    if ((treq >= PIO_DMA_TREQ_TIMER(0)) &&
        (treq <= PIO_DMA_TREQ_TIMER(PIO_SIM_DMA_NUM_TIMERS - 1U))) {
        return d->timer[treq - PIO_DMA_TREQ_TIMER(0)].credit;
    }
    uint8_t pio_index = treq / 8U;
    if ((pio_index >= d->pio_count) || (d->pio[pio_index] == NULL)) {
        return false;
    }
    uint8_t sm = treq % 4U;
    bool is_rx = ((treq % 8U) >= 4U);
    return is_rx ? pio_sim_sm_is_dreq_rx(d->pio[pio_index], sm)
                 : pio_sim_sm_is_dreq_tx(d->pio[pio_index], sm);
}

/* FIFO endpoints must also be able to move data this tick, whatever the TREQ
 * says (a mis-paced channel must not overrun/underrun the model). */
static bool dma_endpoints_ready(const pio_dma_t *d, const pio_dma_channel_t *chan)
{
    const pio_dma_addr_t *r = &chan->read_addr;
    const pio_dma_addr_t *w = &chan->write_addr;
    return valid_lane(r, chan->ctrl.data_size) && valid_lane(w, chan->ctrl.data_size) &&
           valid_endpoint(d, r, false) && valid_endpoint(d, w, true) &&
           (r->kind == PIO_DMA_ADDR_MEM || pio_sim_sm_is_dreq_rx(d->pio[r->pio_index], r->sm)) &&
           (w->kind == PIO_DMA_ADDR_MEM || pio_sim_sm_is_dreq_tx(d->pio[w->pio_index], w->sm));
}

/* Model the address register with unsigned arithmetic. A final decrement
 * may leave the register one element below the buffer, never dereferenced. */
static void dma_advance(pio_dma_addr_t *a, dma_address_update_type_t mode, uint8_t ring_size,
                        uint8_t bytes)
{
    if (a->kind != PIO_DMA_ADDR_MEM || mode == DMA_ADDRESS_UPDATE_NONE) {
        return;
    }
    uintptr_t current = (uintptr_t)a->mem;
    uintptr_t next = current + bytes;
#if PIO_SIM_HAS_DMA_MODES
    if (mode == DMA_ADDRESS_UPDATE_DECREMENT) {
        next = current - bytes;
    } else if (mode == DMA_ADDRESS_UPDATE_INCREMENT_BY_TWO) {
        next += bytes;
    }
#endif
    if (ring_size > 0U && ring_size <= 15U) {
        uintptr_t mask = ((uintptr_t)1U << ring_size) - 1U;
        next = (current & ~mask) | (next & mask);
    }
    /* The address register can point one element before a reverse transfer. */
    /* NOLINTNEXTLINE(performance-no-int-to-ptr) */
    a->mem = (unsigned char *)next;
}

static uint32_t dma_bswap(uint32_t v, uint8_t bytes)
{
    if (bytes == 2U) {
        return ((v & 0xFFU) << 8U) | ((v >> 8U) & 0xFFU);
    }
    if (bytes == 4U) {
        return (v << 24U) | ((v & 0xFF00U) << 8U) | ((v >> 8U) & 0xFF00U) | (v >> 24U);
    }
    return v;
}

/* Move one element on channel `c`; assumes readiness was checked. */
static void dma_transfer_one(pio_dma_t *d, uint8_t c)
{
    pio_dma_channel_t *chan = &d->ch[c];
    uint8_t bytes = elem_bytes(chan->ctrl.data_size);

    /* Read. Assemble `bytes` bytes little-endian into v's low bytes, matching the
     * little-endian RP2040 regardless of the host's byte order. bswap and the
     * sniffer below then operate on the value in its low bytes on any host. */
    uint32_t v = 0;
    if (chan->read_addr.kind == PIO_DMA_ADDR_MEM) {
        const unsigned char *rd = chan->read_addr.mem;
        for (uint8_t i = 0; i < bytes; i++) {
            v |= (uint32_t)rd[i] << (8U * i);
        }
    } else {
        (void)pio_sim_sm_get(d->pio[chan->read_addr.pio_index], chan->read_addr.sm, &v);
        v >>= 8U * chan->read_addr.byte_offset;
    }

    if (chan->ctrl.bswap) {
        v = dma_bswap(v, bytes);
    }
    if (d->sniff.en && chan->ctrl.sniff_en && (d->sniff.chan == c)) {
        pio_dma_sniff(d, d->sniff.bswap ? dma_bswap(v, bytes) : v, bytes);
    }

    /* Write the low `bytes` bytes back little-endian (host-order-independent). */
    if (chan->write_addr.kind == PIO_DMA_ADDR_MEM) {
        unsigned char *wr = chan->write_addr.mem;
        for (uint8_t i = 0; i < bytes; i++) {
            wr[i] = (unsigned char)(v >> (8U * i));
        }
    } else {
        /* RP2040 2.1.4 / RP2350 12.6: replicate narrow bus writes only
         * after sniffing the selected lanes. This also covers RXF to TXF. */
        if (bytes == 1U) {
            v = (v & 0xFFU) * 0x01010101U;
        } else if (bytes == 2U) {
            v = (v & 0xFFFFU) * 0x00010001U;
        }
        (void)pio_sim_sm_put(d->pio[chan->write_addr.pio_index], chan->write_addr.sm, v);
    }

    dma_advance(&chan->read_addr, chan->ctrl.read_update,
                chan->ctrl.ring_sel ? 0 : chan->ctrl.ring_size, bytes);
    dma_advance(&chan->write_addr, chan->ctrl.write_update,
                chan->ctrl.ring_sel ? chan->ctrl.ring_size : 0, bytes);

    /* Consume a timer credit if that is what paced us. */
    uint8_t treq = chan->ctrl.treq_sel;
    if ((treq >= PIO_DMA_TREQ_TIMER(0)) &&
        (treq <= PIO_DMA_TREQ_TIMER(PIO_SIM_DMA_NUM_TIMERS - 1U))) {
        d->timer[treq - PIO_DMA_TREQ_TIMER(0)].credit = false;
    }

    if (chan->count_mode == 15U) {
        return;
    }
    chan->trans_count--;
    if (chan->trans_count == 0U) {
        uint8_t chain = chan->ctrl.chain_to;
        chan->busy = false;
        if (chan->count_mode == 1U) {
            pio_dma_start_channel_mask(d, UINT32_C(1) << c);
        }
        if (!chan->ctrl.irq_quiet) {
            dma_raise_irq(d, c);
        }
        if (chain != c && chain < PIO_SIM_DMA_NUM_CHANNELS) {
            pio_dma_start_channel_mask(d, UINT32_C(1) << chain);
        }
    }
}

static bool dma_channel_ready(const pio_dma_t *d, uint8_t c)
{
    const pio_dma_channel_t *chan = &d->ch[c];
    return chan->en && chan->busy && dma_treq_ready(d, chan) && dma_endpoints_ready(d, chan);
}

/* HIGH_PRIORITY gives every ready high channel one slot per round, then
 * one slot to the next ready normal channel. Empty slots cost no ticks. */
static bool issue_high(pio_dma_t *d)
{
    while (d->high_next < PIO_SIM_DMA_NUM_CHANNELS) {
        uint8_t c = d->high_next++;
        if (d->ch[c].ctrl.high_priority && dma_channel_ready(d, c)) {
            dma_transfer_one(d, c);
            return true;
        }
    }
    return false;
}

bool pio_dma_tick(pio_dma_t *d)
{
    dma_timers_tick(d);
    bool partial_round = d->high_next != 0U;
    if (issue_high(d)) {
        return true;
    }
    d->high_next = 0;
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_CHANNELS; i++) {
        uint8_t c = (uint8_t)((d->rr_next + i) % PIO_SIM_DMA_NUM_CHANNELS);
        if (!d->ch[c].ctrl.high_priority && dma_channel_ready(d, c)) {
            d->rr_next = (uint8_t)((c + 1U) % PIO_SIM_DMA_NUM_CHANNELS);
            dma_transfer_one(d, c);
            return true;
        }
    }
    if (partial_round && issue_high(d)) {
        return true;
    }
    d->high_next = 0;
    return false;
}

/* ── Interrupts (SDK dma_irqn_*) ───────────────────────────────────────────── */

void pio_dma_irqn_set_channel_mask_enabled(pio_dma_t *d, uint8_t irq_index, uint32_t channel_mask,
                                           bool enabled)
{
    /* Keep the INTE image clean: only implemented channels have a bit, matching
     * every other register path in this file (intr, get_ints). */
    channel_mask &= CH_VALID_MASK;
    if (enabled) {
        d->inte[LINE_IDX(irq_index)] |= channel_mask;
    } else {
        d->inte[LINE_IDX(irq_index)] &= ~channel_mask;
    }
}

void pio_dma_irqn_set_channel_enabled(pio_dma_t *d, uint8_t irq_index, uint8_t ch, bool enabled)
{
    pio_dma_irqn_set_channel_mask_enabled(d, irq_index, (uint32_t)1U << CH_IDX(ch), enabled);
}

bool pio_dma_irqn_get_channel_status(const pio_dma_t *d, uint8_t irq_index, uint8_t ch)
{
    return (pio_dma_get_ints(d, irq_index) & ((uint32_t)1U << CH_IDX(ch))) != 0U;
}

void pio_dma_irqn_acknowledge_channel(pio_dma_t *d, uint8_t irq_index, uint8_t ch)
{
    (void)irq_index; /* INTR is shared across lines; clearing it acks both */
    d->intr &= ~((uint32_t)1U << CH_IDX(ch));
}

uint32_t pio_dma_get_intr(const pio_dma_t *d) { return d->intr; }

uint32_t pio_dma_get_ints(const pio_dma_t *d, uint8_t irq_index)
{
    return (d->intr & d->inte[LINE_IDX(irq_index)]) | d->intf[LINE_IDX(irq_index)];
}

uint32_t pio_dma_get_inte(const pio_dma_t *d, uint8_t irq_index)
{
    return d->inte[LINE_IDX(irq_index)];
}
uint32_t pio_dma_get_intf(const pio_dma_t *d, uint8_t irq_index)
{
    return d->intf[LINE_IDX(irq_index)];
}

void pio_dma_irqn_force_channel(pio_dma_t *d, uint8_t irq_index, uint8_t ch, bool on)
{
    uint32_t bit = (uint32_t)1U << CH_IDX(ch);
    if (on) {
        d->intf[LINE_IDX(irq_index)] |= bit;
    } else {
        d->intf[LINE_IDX(irq_index)] &= ~bit;
    }
}
