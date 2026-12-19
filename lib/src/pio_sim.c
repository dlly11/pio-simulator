/* SPDX-License-Identifier: MIT */
#include "pio_sim_internal.h"

#include <string.h>

void pio_sim_init(pio_sim_t *pio)
{
    (void)memset(pio, 0, sizeof(*pio));
    pio_pads_attach(&pio->pads_embedded, pio, 0);
    pio_pads_init_defaults(pio->pads);
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        pio_sim_sm_init(pio, i, 0, NULL);
    }
}

void pio_sim_load(pio_sim_t *pio, uint8_t offset, const uint16_t *insns, uint8_t count)
{
    if (pio == NULL || insns == NULL || count == 0U || offset >= PIO_SIM_INSN_COUNT) {
        return;
    }
    /* A raw overwrite invalidates the affected allocation. The other words
     * stay occupied until the caller clears instruction memory. */
    for (uint8_t i = 0; i < PIO_SIM_INSN_COUNT; i++) {
        if (i < offset + count && i + pio->program_length[i] > offset) {
            pio->program_length[i] = 0;
        }
    }
    for (uint8_t i = 0; (i < count) && ((offset + i) < PIO_SIM_INSN_COUNT); i++) {
        pio->insn[offset + i] = insns[i];
        pio->insn_used[offset + i] = true;
    }
}

void pio_sim_set_device(pio_sim_t *pio, void (*on_tick)(pio_sim_t *, void *), void *ctx)
{
    pio->on_tick = on_tick;
    pio->device_ctx = ctx;
}

void pio_sim_set_trace(pio_sim_t *pio, pio_sim_trace_fn fn, void *ctx)
{
    pio->on_insn = fn;
    pio->trace_ctx = ctx;
}

static void step_block(pio_sim_t *pio)
{
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        pio_sm_t *sm = &pio->sm[i];
        sm->step = PIO_STEP_IDLE;
        pio_pads_begin(sm);

        /* 16.8 divider runs even while the state machine is disabled. */
        uint32_t div = sm->config.clkdiv_int == 0U
                           ? (65536U << 8U)
                           : ((uint32_t)sm->config.clkdiv_int << 8U) | sm->config.clkdiv_frac;
        sm->clk_accum += 256U;
        bool due = sm->clk_accum >= div;
        if (due) {
            sm->clk_accum -= div;
        }
        if (sm->forced || (sm->enabled && due)) {
            pio_sm_cycle(pio, i);
        }
    }
}

typedef struct {
    bool committed;
    uint8_t pc;
    uint16_t word;
} trace_entry_t;

static void dispatch_hooks(pio_sim_t *const *blocks, uint8_t count)
{
    /* A callback can execute a host instruction on any block before that
     * machine has reported its clocked instruction. Save all commits first. */
    trace_entry_t trace[PIO_SIM_NUM_PIO][PIO_SIM_NUM_SM];
    for (uint8_t i = 0; i < count; i++) {
        for (uint8_t s = 0; s < PIO_SIM_NUM_SM; s++) {
            const pio_sm_t *sm = &blocks[i]->sm[s];
            trace[i][s] = (trace_entry_t){sm->step == PIO_STEP_COMMIT, sm->last_pc, sm->last_insn};
        }
    }
    for (uint8_t i = 0; i < count; i++) {
        pio_sim_t *pio = blocks[i];
        /* Read the hook and context live to honour replacement or detachment. */
        for (uint8_t s = 0; s < PIO_SIM_NUM_SM && pio->on_insn != NULL; s++) {
            if (trace[i][s].committed) {
                pio->on_insn(pio, s, trace[i][s].pc, trace[i][s].word, pio->trace_ctx);
            }
        }
        if (pio->on_tick != NULL) {
            pio->on_tick(pio, pio->device_ctx);
        }
    }
}

/* All blocks read the previous clock's state. No SM can see another SM's
 * writes until the entire group has executed. */
static void tick_blocks(pio_sim_t *const *blocks, uint8_t count, bool shared)
{
    for (uint8_t i = 0; i < count; i++) {
        if (blocks[i]->event_count != 0U) {
            pio_apply_events(blocks[i]);
        }
        blocks[i]->inputs_applied = true;
        blocks[i]->ticking = true;
    }
    for (uint8_t i = 0; i < count; i++) {
        step_block(blocks[i]);
        pio_pads_sample(blocks[i]);
    }
    bool have_hooks = false;
    for (uint8_t i = 0; i < count; i++) {
        pio_sim_t *pio = blocks[i];
        have_hooks = have_hooks || pio->on_insn != NULL || pio->on_tick != NULL;
        pio->irq = (uint8_t)((pio->irq & ~pio->irq_clear) | pio->irq_set);
        pio->irq_set = 0;
        pio->irq_clear = 0;
        pio->ticking = false;
        pio_pads_commit(pio, (1U << PIO_SIM_NUM_SM) - 1U);
        if (!shared || i + 1U == count) {
            pio_pads_resolve(pio->pads);
        }
    }
    if (have_hooks) {
        dispatch_hooks(blocks, count);
    }
    /* A cycle observer can read or schedule inputs on any block in the group. */
    for (uint8_t i = 0; i < count; i++) {
        if (!shared || i == 0U) {
            pio_pads_update_keeper(blocks[i]->pads);
        }
        blocks[i]->cycle++;
        blocks[i]->inputs_applied = false;
    }
    for (uint8_t i = 0; i < count; i++) {
        if (blocks[i]->on_cycle != NULL) {
            pio_trace_cycle(blocks[i]);
        }
    }
}

void pio_sim_tick(pio_sim_t *pio) { tick_blocks(&pio, 1, false); }

uint64_t pio_sim_get_cycle(const pio_sim_t *pio) { return pio->cycle; }

uint64_t pio_sim_get_unwritten_fetches(const pio_sim_t *pio) { return pio->unwritten_fetches; }

void pio_sim_run(pio_sim_t *pio, uint64_t n)
{
    for (uint64_t i = 0; i < n; i++) {
        pio_sim_tick(pio);
    }
}

uint64_t pio_sim_run_until_rx(pio_sim_t *pio, uint8_t sm, uint64_t max_ticks)
{
    uint64_t t = 0;
    while ((t < max_ticks) && pio_sim_sm_is_rx_fifo_empty(pio, sm)) {
        pio_sim_tick(pio);
        t++;
    }
    return t;
}

uint64_t pio_sim_run_until_tx_empty(pio_sim_t *pio, uint8_t sm, uint64_t max_ticks)
{
    uint64_t t = 0;
    while ((t < max_ticks) && !pio_sim_sm_is_tx_fifo_empty(pio, sm)) {
        pio_sim_tick(pio);
        t++;
    }
    return t;
}

uint64_t pio_sim_run_until_tx_drained(pio_sim_t *pio, uint8_t sm, uint64_t max_ticks)
{
    pio_sim_sm_clear_fdebug(pio, sm, PIO_FDEBUG_TXSTALL);
    uint64_t t = 0;
    while ((t < max_ticks) && ((pio_sim_sm_get_fdebug(pio, sm) & PIO_FDEBUG_TXSTALL) == 0U)) {
        pio_sim_tick(pio);
        t++;
    }
    return t;
}

/* ── Multi-PIO group ───────────────────────────────────────────────────────── */

void pio_sim_group_init(pio_sim_group_t *g, pio_sim_t *const *blocks, uint8_t count)
{
    if (count > PIO_SIM_NUM_PIO) {
        count = PIO_SIM_NUM_PIO;
    }
    g->count = count;
    g->shared = false;
    for (uint8_t i = 0; i < count; i++) {
        pio_sim_t *block = blocks[i];
        g->blk[i] = block;
        pio_pads_attach(&block->pads_embedded, block, 0);
        pio_pads_resolve(block->pads);
    }
#if PIO_SIM_HAS_IRQ_PREVNEXT
    /* Wire the inter-PIO IRQ links into a ring (PIO0->PIO1->...->PIO0). A single
     * block links to itself, which matches a `prev`/`next` that wraps around. */
    for (uint8_t i = 0; i < count; i++) {
        pio_sim_t *prev = g->blk[(i + count - 1U) % count];
        pio_sim_t *next = g->blk[(i + 1U) % count];
        pio_sim_set_irq_neighbors(g->blk[i], prev, next);
    }
#endif
}

void pio_sim_group_init_shared(pio_sim_group_t *g, pio_sim_t *const *blocks, uint8_t count)
{
    pio_sim_group_init(g, blocks, count);
    (void)memset(&g->pads, 0, sizeof(g->pads));
    pio_pads_init_defaults(&g->pads);
    g->shared = true;
    for (uint8_t i = 0; i < g->count; i++) {
        pio_pads_attach(&g->pads, g->blk[i], i);
    }
    pio_pads_resolve(&g->pads);
}

void pio_sim_group_tick(pio_sim_group_t *g) { tick_blocks(g->blk, g->count, g->shared); }

void pio_sim_group_run(pio_sim_group_t *g, uint64_t n)
{
    for (uint64_t i = 0; i < n; i++) {
        pio_sim_group_tick(g);
    }
}

void pio_sim_group_enable_sm_mask_in_sync(pio_sim_group_t *g, const uint8_t *masks)
{
    for (uint8_t i = 0; i < g->count; i++) {
        pio_sim_enable_sm_mask_in_sync(g->blk[i], masks[i]);
    }
}
