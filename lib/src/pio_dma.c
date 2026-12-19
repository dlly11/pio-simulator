/* SPDX-License-Identifier: MIT */
#include "pio_dma_internal.h"
#include "pio_observe_internal.h"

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

static bool is_timer_request(uint8_t treq)
{
    return treq >= PIO_DMA_TREQ_TIMER(0) && treq <= PIO_DMA_TREQ_TIMER(PIO_SIM_DMA_NUM_TIMERS - 1U);
}

static bool fifo_request(const pio_dma_t *d, uint8_t treq)
{
    uint8_t pio_index = treq / 8U;
    uint8_t sm = treq % 4U;
    bool is_rx = ((treq % 8U) >= 4U);
    return is_rx ? pio_sim_sm_is_dreq_rx(d->pio[pio_index], sm)
                 : pio_sim_sm_is_dreq_tx(d->pio[pio_index], sm);
}

void pio_dma_record_requests(const pio_dma_t *d, pio_chip_frame_t *frame)
{
    for (uint8_t r = 0; r < PIO_SIM_NUM_PIO * 8U; r++) {
        if (dma_pio_attached(d, r / 8U) && fifo_request(d, r)) {
            frame->dreq |= UINT32_C(1) << r;
        }
    }
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_TIMERS; i++) {
        if (d->timer[i].credit) {
            frame->timer_credit |= UINT32_C(1) << i;
        }
    }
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
    if (ring_size > 0U && ring_size <= DMA_RING_SIZE_MAX) {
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

/* Assemble memory elements in little-endian order on every host. */
static uint32_t dma_read(const pio_dma_t *d, const pio_dma_addr_t *src, uint8_t bytes)
{
    uint32_t value = 0;
    if (src->kind == PIO_DMA_ADDR_MEM) {
        for (uint8_t i = 0; i < bytes; i++) {
            value |= (uint32_t)src->mem[i] << (8U * i);
        }
    } else {
        (void)pio_sim_sm_get(d->pio[src->pio_index], src->sm, &value);
        value >>= 8U * src->byte_offset;
    }
    return value;
}

static void dma_write(const pio_dma_t *d, const pio_dma_addr_t *dst, uint8_t bytes, uint32_t value)
{
    if (dst->kind == PIO_DMA_ADDR_MEM) {
        for (uint8_t i = 0; i < bytes; i++) {
            dst->mem[i] = (unsigned char)(value >> (8U * i));
        }
        return;
    }

    /* RP2040 §2.1.4 / RP2350 §12.6. Narrow bus writes replicate the selected
     * lanes across the FIFO word after the sniffer samples them. */
    if (bytes == 1U) {
        value = (value & 0xFFU) * 0x01010101U;
    } else if (bytes == 2U) {
        value = (value & 0xFFFFU) * 0x00010001U;
    }
    (void)pio_sim_sm_put(d->pio[dst->pio_index], dst->sm, value);
}

static void dma_complete(pio_dma_t *d, uint8_t c)
{
    pio_dma_channel_t *chan = &d->ch[c];
    /* A completion callback can reconfigure this channel. */
    uint8_t chain = chan->ctrl.chain_to;
    d->completed |= UINT32_C(1) << c;
    chan->busy = false;
    if (chan->count_mode == DMA_COUNT_MODE_SELF_TRIGGER) {
        pio_dma_start_channel_mask(d, UINT32_C(1) << c);
    }
    if (!chan->ctrl.irq_quiet) {
        pio_dma_raise_irq(d, c);
    }
    if (chain != c && chain < PIO_SIM_DMA_NUM_CHANNELS) {
        pio_dma_start_channel_mask(d, UINT32_C(1) << chain);
    }
}

static pio_dma_trace_endpoint_t trace_endpoint(const pio_dma_addr_t *addr)
{
    if (addr->kind == PIO_DMA_ADDR_MEM) {
        return (pio_dma_trace_endpoint_t){.kind = PIO_DMA_ADDR_MEM};
    }
    return (pio_dma_trace_endpoint_t){addr->kind, addr->pio_index, addr->sm, addr->byte_offset};
}

/* Move one element on a ready channel. */
static void dma_transfer_one(pio_dma_t *d, uint8_t c, pio_chip_frame_t *frame)
{
    pio_dma_channel_t *chan = &d->ch[c];
    uint8_t bytes = elem_bytes(chan->ctrl.data_size);
    uint32_t v = dma_read(d, &chan->read_addr, bytes);
    if (chan->ctrl.bswap) {
        v = dma_bswap(v, bytes);
    }
    if (frame != NULL) {
        frame->decision[c] = PIO_DMA_ISSUED;
        frame->transfer = (pio_dma_transfer_t){
            .valid = true,
            .channel = c,
            .bytes = bytes,
            .treq = chan->ctrl.treq_sel,
            .read = trace_endpoint(&chan->read_addr),
            .write = trace_endpoint(&chan->write_addr),
            .value = v & (UINT32_MAX >> (8U * (4U - bytes))),
        };
    }
    if (d->sniff.en && chan->ctrl.sniff_en && d->sniff.chan == c) {
        pio_dma_sniff(d, d->sniff.bswap ? dma_bswap(v, bytes) : v, bytes);
    }
    dma_write(d, &chan->write_addr, bytes, v);
    dma_advance(&chan->read_addr, chan->ctrl.read_update,
                chan->ctrl.ring_sel ? 0 : chan->ctrl.ring_size, bytes);
    dma_advance(&chan->write_addr, chan->ctrl.write_update,
                chan->ctrl.ring_sel ? chan->ctrl.ring_size : 0, bytes);

    /* Consume a timer credit if that is what paced us. */
    uint8_t treq = chan->ctrl.treq_sel;
    if (is_timer_request(treq)) {
        d->timer[treq - PIO_DMA_TREQ_TIMER(0)].credit = false;
    }

    if (chan->count_mode == DMA_COUNT_MODE_ENDLESS) {
        return;
    }
    chan->trans_count--;
    if (chan->trans_count == 0U) {
        dma_complete(d, c);
    }
}

/* Only the selected request paces the transfer. Unpaced FIFO accesses
 * set FDEBUG just like CPU accesses. */
static pio_dma_decision_t channel_decision(const pio_dma_t *d, uint8_t c)
{
    const pio_dma_channel_t *chan = &d->ch[c];
    if (!chan->en) {
        return PIO_DMA_DISABLED;
    }
    if (!chan->busy) {
        return PIO_DMA_IDLE;
    }
    uint8_t treq = chan->ctrl.treq_sel;
    if (treq != PIO_DMA_TREQ_FORCE && !is_timer_request(treq) && treq >= PIO_SIM_NUM_PIO * 8U) {
        return PIO_DMA_INVALID;
    }
    pio_dma_decision_t status =
        pio_dma_endpoints_status(d, chan->ctrl.data_size, &chan->read_addr, &chan->write_addr);
    if (status != PIO_DMA_READY || treq == PIO_DMA_TREQ_FORCE) {
        return status;
    }
    if (is_timer_request(treq)) {
        return d->timer[treq - PIO_DMA_TREQ_TIMER(0)].credit ? PIO_DMA_READY : PIO_DMA_WAIT_TIMER;
    }
    if (!dma_pio_attached(d, treq / 8U)) {
        return PIO_DMA_DETACHED;
    }
    return fifo_request(d, treq) ? PIO_DMA_READY : PIO_DMA_WAIT_DREQ;
}

static bool dma_channel_ready(const pio_dma_t *d, uint8_t c, const pio_chip_frame_t *frame)
{
    return (frame == NULL ? channel_decision(d, c) : frame->decision[c]) == PIO_DMA_READY;
}

/* HIGH_PRIORITY gives every ready high channel one slot per round, then
 * one slot to the next ready normal channel. Empty slots cost no ticks. */
static bool issue_high(pio_dma_t *d, pio_chip_frame_t *frame)
{
    while (d->high_next < PIO_SIM_DMA_NUM_CHANNELS) {
        uint8_t c = d->high_next++;
        if (d->ch[c].ctrl.high_priority && dma_channel_ready(d, c, frame)) {
            dma_transfer_one(d, c, frame);
            return true;
        }
    }
    return false;
}

bool pio_dma_tick_record(pio_dma_t *d, pio_chip_frame_t *frame)
{
    d->completed = 0;
    dma_timers_tick(d);
    if (frame != NULL) {
        pio_dma_record_requests(d, frame);
        for (uint8_t c = 0; c < PIO_SIM_DMA_NUM_CHANNELS; c++) {
            frame->decision[c] = channel_decision(d, c);
        }
    }
    bool partial_round = d->high_next != 0U;
    if (issue_high(d, frame)) {
        return true;
    }
    d->high_next = 0;
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_CHANNELS; i++) {
        uint8_t c = (uint8_t)((d->rr_next + i) % PIO_SIM_DMA_NUM_CHANNELS);
        if (!d->ch[c].ctrl.high_priority && dma_channel_ready(d, c, frame)) {
            d->rr_next = (uint8_t)((c + 1U) % PIO_SIM_DMA_NUM_CHANNELS);
            dma_transfer_one(d, c, frame);
            return true;
        }
    }
    if (partial_round && issue_high(d, frame)) {
        return true;
    }
    d->high_next = 0;
    return false;
}

bool pio_dma_tick(pio_dma_t *d) { return pio_dma_tick_record(d, NULL); }
