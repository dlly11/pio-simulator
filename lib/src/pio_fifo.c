/* SPDX-License-Identifier: MIT */
#include "pio_debug.h"
#include "pio_sim_internal.h"

static void fifo_clear(pio_fifo_t *f)
{
    f->head = 0;
    f->tail = 0;
    f->count = 0;
}

static bool fifo_push(pio_fifo_t *f, uint32_t v)
{
    if (f->count >= f->cap) {
        return false;
    }
    f->buf[f->head] = v;
    f->head = (uint8_t)((f->head + 1U) % PIO_SIM_FIFO_MAX);
    f->count++;
    return true;
}

static bool fifo_peek(const pio_fifo_t *f, uint8_t index, uint32_t *word)
{
    if (index >= f->count || word == NULL) {
        return false;
    }
    *word = f->buf[(f->tail + index) % PIO_SIM_FIFO_MAX];
    return true;
}

bool pio_sim_sm_peek_tx(const pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t *word)
{
    return pio != NULL && sm < PIO_SIM_NUM_SM && fifo_peek(&pio->sm[sm].tx, index, word);
}

bool pio_sim_sm_peek_rx(const pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t *word)
{
    return pio != NULL && sm < PIO_SIM_NUM_SM && fifo_peek(&pio->sm[sm].rx, index, word);
}

static bool fifo_pop(pio_fifo_t *f, uint32_t *v)
{
    if (!fifo_peek(f, 0, v)) {
        return false;
    }
    f->tail = (uint8_t)((f->tail + 1U) % PIO_SIM_FIFO_MAX);
    f->count--;
    return true;
}

/* Unsupported joins fall back to separate queues for unchecked callers. */
bool pio_fifo_layout(uint8_t join, uint8_t *tx, uint8_t *rx)
{
    *tx = PIO_SIM_FIFO_DEPTH;
    *rx = PIO_SIM_FIFO_DEPTH;
    switch (join) {
    case PIO_FIFO_JOIN_NONE:
        return true;
    case PIO_FIFO_JOIN_TX:
        *tx = PIO_SIM_FIFO_MAX;
        *rx = 0;
        return true;
    case PIO_FIFO_JOIN_RX:
        *tx = 0;
        *rx = PIO_SIM_FIFO_MAX;
        return true;
    default:
        if (!pio_fifo_is_indexed(join)) {
            return false;
        }
        *rx = 0;
        return true;
    }
}

bool pio_sim_sm_is_tx_fifo_full(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].tx.count >= pio->sm[SM_IDX(sm)].tx.cap;
}

bool pio_sim_sm_is_tx_fifo_empty(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].tx.count == 0U;
}

bool pio_sim_sm_is_rx_fifo_full(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].rx.count >= pio->sm[SM_IDX(sm)].rx.cap;
}

bool pio_sim_sm_is_rx_fifo_empty(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].rx.count == 0U;
}

bool pio_sim_sm_put(pio_sim_t *pio, uint8_t sm, uint32_t word)
{
    if (!fifo_push(&pio->sm[SM_IDX(sm)].tx, word)) {
        pio->sm[SM_IDX(sm)].fdebug |= PIO_FDEBUG_TXOVER; /* host wrote a full TX FIFO */
        return false;
    }
    return true;
}

bool pio_sim_sm_get(pio_sim_t *pio, uint8_t sm, uint32_t *word)
{
    if (word == NULL) {
        return false;
    }
    if (!fifo_pop(&pio->sm[SM_IDX(sm)].rx, word)) {
        pio->sm[SM_IDX(sm)].fdebug |= PIO_FDEBUG_RXUNDER; /* host read an empty RX FIFO */
        return false;
    }
    return true;
}

void pio_sim_sm_clear_fifos(pio_sim_t *pio, uint8_t sm)
{
    fifo_clear(&pio->sm[SM_IDX(sm)].tx);
    fifo_clear(&pio->sm[SM_IDX(sm)].rx);
}

#if PIO_SIM_HAS_RXFIFO_MOV
bool pio_sim_sm_rxfifo_try_get(const pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t *word)
{
    if (pio == NULL || sm >= PIO_SIM_NUM_SM || index >= PIO_SIM_FIFO_DEPTH || word == NULL ||
        (pio_fifo_slot_access(pio->sm[sm].config.fifo_join) & PIO_SLOT_HOST_GET) == 0U) {
        return false;
    }
    *word = pio_sim_sm_rxfifo_get(pio, sm, index);
    return true;
}

bool pio_sim_sm_rxfifo_try_put(pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t word)
{
    if (pio == NULL || sm >= PIO_SIM_NUM_SM || index >= PIO_SIM_FIFO_DEPTH ||
        (pio_fifo_slot_access(pio->sm[sm].config.fifo_join) & PIO_SLOT_HOST_PUT) == 0U) {
        return false;
    }
    pio_sim_sm_rxfifo_put(pio, sm, index, word);
    return true;
}

uint32_t pio_sim_sm_rxfifo_get(const pio_sim_t *pio, uint8_t sm, uint8_t index)
{
    return pio->sm[SM_IDX(sm)].rx.buf[pio_checked_index(index, PIO_SIM_FIFO_DEPTH)];
}

void pio_sim_sm_rxfifo_put(pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t word)
{
    pio->sm[SM_IDX(sm)].rx.buf[pio_checked_index(index, PIO_SIM_FIFO_DEPTH)] = word;
}
#endif

uint8_t pio_sim_sm_get_tx_fifo_level(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].tx.count;
}

uint8_t pio_sim_sm_get_rx_fifo_level(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].rx.count;
}

uint8_t pio_sim_sm_get_fdebug(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].fdebug;
}

void pio_sim_sm_clear_fdebug(pio_sim_t *pio, uint8_t sm, uint8_t mask)
{
    pio->sm[SM_IDX(sm)].fdebug &= (uint8_t)~mask;
}

/* Pull a word from TX into OSR. Returns false if the FIFO was empty. */
bool pio_osr_refill(pio_sm_t *sm)
{
    uint32_t v;
    if (!fifo_pop(&sm->tx, &v)) {
        return false;
    }
    sm->osr = v;
    sm->osr_count = 0;
    return true;
}

/* Push ISR into RX. Returns false if the FIFO was full. */
bool pio_isr_drain(pio_sm_t *sm)
{
    if (!fifo_push(&sm->rx, sm->isr)) {
        return false;
    }
    sm->isr = 0;
    sm->isr_count = 0;
    return true;
}

bool pio_sim_sm_is_dreq_tx(const pio_sim_t *pio, uint8_t sm)
{
    return !pio_sim_sm_is_tx_fifo_full(pio, sm);
}

bool pio_sim_sm_is_dreq_rx(const pio_sim_t *pio, uint8_t sm)
{
    return !pio_sim_sm_is_rx_fifo_empty(pio, sm);
}
