/* SPDX-License-Identifier: MIT */
#include "pio_sim_internal.h"

static uint32_t mask_n(uint8_t n) { return (n >= 32U) ? 0xFFFFFFFFU : (((uint32_t)1U << n) - 1U); }

/* Compute the MOV STATUS source: a fixed override, or all-ones/all-zeros from a
 * FIFO level comparison or (RP2350) an IRQ flag, per status_sel/status_n. */
static uint32_t read_status(const pio_sim_t *pio, const pio_sm_t *sm)
{
#if !PIO_SIM_HAS_IRQ_STATUS
    (void)pio; /* RP2040: STATUS never reads an IRQ flag, so pio is unused. */
#endif
    if (sm->status_override) {
        return sm->status_value;
    }
    bool cond;
    switch (sm->config.status_sel) {
    case PIO_STATUS_RX_LEVEL:
        cond = (sm->rx.count < sm->config.status_n);
        break;
    case PIO_STATUS_IRQ_SET:
#if PIO_SIM_HAS_IRQ_STATUS
        cond = pio_sim_irq_get(pio, (uint8_t)(sm->config.status_n & 7U));
        break;
#if PIO_SIM_HAS_IRQ_PREVNEXT
    case PIO_STATUS_IRQ_SET_PREV:
        /* Unlinked neighbour reads clear, matching irq_target_block's NULL
         * convention for prev/next IRQ instructions. */
        cond = (pio->irq_prev != NULL) &&
               pio_sim_irq_get(pio->irq_prev, (uint8_t)(sm->config.status_n & 7U));
        break;
    case PIO_STATUS_IRQ_SET_NEXT:
        cond = (pio->irq_next != NULL) &&
               pio_sim_irq_get(pio->irq_next, (uint8_t)(sm->config.status_n & 7U));
        break;
#endif
#else
        /* RP2040: no IRQ status source; fall through to TX-level behaviour. */
        /* fallthrough */
#endif
    case PIO_STATUS_TX_LEVEL:
    default:
        cond = (sm->tx.count < sm->config.status_n);
        break;
    }
    return cond ? 0xFFFFFFFFU : 0U;
}

/* Read a register / pin source used by IN and MOV (shared source encoding). */
static uint32_t read_source(const pio_sim_t *pio, const pio_sm_t *sm, uint8_t src)
{
    switch (src) {
    case PIO_SRC_PINS:
        return pio_read_pins(pio, sm->config.in_base, sm->config.in_count);
    case PIO_SRC_X:
        return sm->x;
    case PIO_SRC_Y:
        return sm->y;
    case PIO_SRC_STATUS:
        return read_status(pio, sm);
    case PIO_SRC_ISR:
        return sm->isr;
    case PIO_SRC_OSR:
        return sm->osr;
    case PIO_SRC_NULL:
    default:
        return 0;
    }
}

/* ── Per-instruction handlers ──────────────────────────────────────────────── */

/* A zero result commits with ordinary PC and delay handling. */
typedef struct {
    pio_stall_t stall;
    bool writes_pc;
    uint8_t pc;
    uint8_t delay;
} exec_result_t;

static exec_result_t write_pc(uint32_t value)
{
    return (exec_result_t){.writes_pc = true, .pc = (uint8_t)(value & 0x1FU)};
}

static void queue_exec(pio_sm_t *sm, uint16_t word)
{
    sm->exec_pending = true;
    sm->exec_insn = word;
}

static exec_result_t exec_jmp(const pio_sim_t *pio, pio_sm_t *sm, uint8_t operand)
{
    uint8_t cond = (uint8_t)((operand >> 5U) & 7U);
    uint8_t addr = (uint8_t)(operand & 0x1FU);
    bool take = false;
    switch (cond) {
    case PIO_COND_ALWAYS:
        take = true;
        break;
    case PIO_COND_NOTX:
        take = (sm->x == 0U);
        break;
    case PIO_COND_XDEC:
        take = (sm->x != 0U);
        sm->x--; /* post-decrement, always */
        break;
    case PIO_COND_NOTY:
        take = (sm->y == 0U);
        break;
    case PIO_COND_YDEC:
        take = (sm->y != 0U);
        sm->y--;
        break;
    case PIO_COND_XNEY:
        take = (sm->x != sm->y);
        break;
    case PIO_COND_PIN:
        take = pio_input_level(pio, sm->config.jmp_pin);
        break;
    case PIO_COND_NOTOSRE:
        take = (sm->osr_count < sm->config.pull_thresh);
        break;
    default:
        break;
    }
    return (exec_result_t){.writes_pc = take, .pc = addr};
}

typedef enum {
    IRQ_BLOCK_SELF = 0,
    IRQ_BLOCK_PREV = 1,
    IRQ_BLOCK_NEXT = 2,
} irq_block_sel_t;

/* Effective IRQ flag for an IRQ / WAIT-IRQ index field (bits [4:0]) plus which
 * block it targets. When SM-relative, the SM number is added to the low two bits
 * of the index (mod 4); bit 2 is unaffected. */
typedef struct {
    uint8_t index;
    irq_block_sel_t block;
} irq_target_t;

static irq_target_t resolve_irq_target(uint8_t sm_idx, uint8_t field)
{
    uint8_t mode = (uint8_t)(field & PIO_IRQ_MODE_MASK);
    uint8_t base = (uint8_t)(field & 0x7U);
    irq_target_t t = {base, IRQ_BLOCK_SELF};
#if !PIO_SIM_HAS_IRQ_PREVNEXT
    /* RP2040 uses bit 4 for relative addressing and ignores bit 3. */
    mode = (uint8_t)(mode & PIO_IRQ_REL);
#endif
    switch (mode) {
    case PIO_IRQ_REL:
        t.index = (uint8_t)((base & 0x4U) | (((base & 0x3U) + sm_idx) & 0x3U));
        break;
#if PIO_SIM_HAS_IRQ_PREVNEXT
    case PIO_IRQ_PREV:
        t.block = IRQ_BLOCK_PREV;
        break;
    case PIO_IRQ_NEXT:
        t.block = IRQ_BLOCK_NEXT;
        break;
#endif
    default: /* this PIO, absolute index */
        break;
    }
    return t;
}

static pio_sim_t *irq_target_block(pio_sim_t *pio, irq_block_sel_t sel)
{
    switch (sel) {
    case IRQ_BLOCK_PREV:
#if PIO_SIM_HAS_IRQ_PREVNEXT
        return pio->irq_prev;
#else
        return NULL;
#endif
    case IRQ_BLOCK_NEXT:
#if PIO_SIM_HAS_IRQ_PREVNEXT
        return pio->irq_next;
#else
        return NULL;
#endif
    case IRQ_BLOCK_SELF:
    default:
        return pio;
    }
}

static pio_stall_t exec_wait(pio_sim_t *pio, uint8_t sm_idx, uint8_t operand)
{
    const pio_sm_t *sm = &pio->sm[sm_idx];
    bool polarity = (operand & 0x80U) != 0U;
    uint8_t source = (uint8_t)((operand >> 5U) & 3U);
    uint8_t index = (uint8_t)(operand & 0x1FU);
    bool met = false;
    if (source == PIO_WAIT_GPIO) {
        met = pio_input_level(pio, index) == polarity;
    } else if (source == PIO_WAIT_PIN) {
        uint8_t pin = (uint8_t)(sm->config.in_base + index);
        /* A pin at/above IN_COUNT is masked to 0 (RP2350); in_count defaults to 32
         * (index is ≤ 31), so this never masks on RP2040. */
        bool level = index < sm->config.in_count && pio_input_level(pio, pin);
        met = level == polarity;
    } else if (source == PIO_WAIT_IRQ) {
        irq_target_t t = resolve_irq_target(sm_idx, index);
        pio_sim_t *blk = irq_target_block(pio, t.block);
        if (blk == NULL || pio_sim_irq_get(blk, t.index) != polarity) {
            return PIO_STALL_IRQ;
        }
        if (polarity) {
            pio_irq_write(blk, t.index, false); /* WAIT 1 IRQ clears the flag */
        }
        return PIO_STALL_NONE;
#if PIO_SIM_HAS_WAIT_JMPPIN
    } else if (source == PIO_WAIT_JMPPIN) {
        /* RP2350: wait on the JMP pin plus the index offset. */
        uint8_t pin = (uint8_t)(sm->config.jmp_pin + index);
        met = pio_input_level(pio, pin) == polarity;
#endif
    } else {
        /* Unknown wait source: leave met unchanged. */
    }
    return met ? PIO_STALL_NONE : PIO_STALL_PIN;
}

/* Both shift counters saturate at 32 until the register is reloaded. */
static uint8_t advance_shift_count(uint8_t current, uint8_t count)
{
    unsigned next = (unsigned)current + count;
    return next > 32U ? 32U : (uint8_t)next;
}

static pio_stall_t exec_in(pio_sim_t *pio, uint8_t sm_idx, uint8_t operand)
{
    pio_sm_t *sm = &pio->sm[sm_idx];
    uint8_t src = (uint8_t)((operand >> 5U) & 7U);
    uint8_t count = pio_decode_shift_count(operand);
    uint8_t next_count = advance_shift_count(sm->isr_count, count);
    /* Check space before shifting so a stalled retry samples only once. */
    bool will_autopush = sm->config.autopush && next_count >= sm->config.push_thresh;
    if (will_autopush && pio_sim_sm_is_rx_fifo_full(pio, sm_idx)) {
        sm->fdebug |= PIO_FDEBUG_RXSTALL;
        return PIO_STALL_RX;
    }
    uint32_t data = read_source(pio, sm, src) & mask_n(count);
    if (sm->config.in_dir == PIO_SHIFT_RIGHT) {
        sm->isr = (count >= 32U) ? data : ((sm->isr >> count) | (data << (32U - (uint32_t)count)));
    } else {
        sm->isr = (count >= 32U) ? data : ((sm->isr << count) | data);
    }
    sm->isr_count = next_count;
    if (will_autopush) {
        (void)pio_isr_drain(sm); /* RX has space (checked above): push cannot fail */
    }
    return PIO_STALL_NONE;
}

static exec_result_t out_store(pio_sim_t *pio, pio_sm_t *sm, uint8_t dest, uint32_t val,
                               uint8_t count)
{
    switch (dest) {
    case PIO_OUT_DST_PINS: {
        if (!sm->config.out_inline_en || ((val >> sm->config.out_en_sel) & 1U) != 0U) {
            pio_pads_write(pio, sm, sm->config.out_base, sm->config.out_count, val, false, false);
        } else if (sm->config.out_sticky) {
            /* Deassert the write, leaving the direction latch untouched. */
            sm->sticky_mask = 0;
            pio_pads_begin(sm);
        }
        break;
    }
    case PIO_OUT_DST_X:
        sm->x = val;
        break;
    case PIO_OUT_DST_Y:
        sm->y = val;
        break;
    case PIO_OUT_DST_PINDIRS:
        pio_pads_write(pio, sm, sm->config.out_base, sm->config.out_count, val, true, false);
        break;
    case PIO_OUT_DST_PC:
        return write_pc(val);
    case PIO_OUT_DST_ISR:
        sm->isr = val;
        sm->isr_count = count;
        break;
    case PIO_OUT_DST_EXEC:
        queue_exec(sm, (uint16_t)val);
        break;
    case PIO_OUT_DST_NULL:
    default:
        break;
    }
    return (exec_result_t){0};
}

static bool autopull_due(const pio_sm_t *sm)
{
    return sm->config.autopull && sm->osr_count >= sm->config.pull_thresh;
}

static exec_result_t exec_out(pio_sim_t *pio, pio_sm_t *sm, uint8_t operand)
{
    uint8_t dest = (uint8_t)((operand >> 5U) & 7U);
    uint8_t count = pio_decode_shift_count(operand);
    if (autopull_due(sm)) {
        /* RP2040 3.5.4.2: an empty OSR can fill or shift this cycle, never both. */
        if (pio_osr_refill(sm)) {
            return (exec_result_t){.stall = PIO_STALL_REFILL};
        }
        sm->fdebug |= PIO_FDEBUG_TXSTALL;
        return (exec_result_t){.stall = PIO_STALL_TX};
    }
    uint32_t out_val;
    if (sm->config.out_dir == PIO_SHIFT_RIGHT) {
        out_val = sm->osr & mask_n(count);
        sm->osr = (count >= 32U) ? 0U : (sm->osr >> count);
    } else {
        out_val = (count >= 32U) ? sm->osr : ((sm->osr >> (32U - count)) & mask_n(count));
        sm->osr = (count >= 32U) ? 0U : (sm->osr << count);
    }
    sm->osr_count = advance_shift_count(sm->osr_count, count);
    exec_result_t result = out_store(pio, sm, dest, out_val, count);
    if (autopull_due(sm)) {
        (void)pio_osr_refill(sm);
    }
    return result;
}

static pio_stall_t exec_pushpull(pio_sm_t *sm, uint8_t operand)
{
    bool is_pull = ((operand >> 7U) & 1U) != 0U;
    bool cond = ((operand >> 6U) & 1U) != 0U; /* iffull / ifempty */
    bool block = ((operand >> 5U) & 1U) != 0U;
    if (!is_pull) {
        if (cond && (sm->isr_count < sm->config.push_thresh)) {
            return PIO_STALL_NONE; /* iffull but not full enough → nop */
        }
        if (pio_isr_drain(sm)) {
            return PIO_STALL_NONE;
        }
        sm->fdebug |= PIO_FDEBUG_RXSTALL;
        if (block) {
            return PIO_STALL_RX;
        }
        /* A non-blocking push to a full FIFO discards the ISR. */
        sm->isr = 0;
        sm->isr_count = 0;
        return PIO_STALL_NONE;
    }
    if (cond && (sm->osr_count < sm->config.pull_thresh)) {
        return PIO_STALL_NONE; /* ifempty but not empty enough → nop */
    }
    /* A full OSR makes PULL a fence when autopull is enabled. */
    if (sm->config.autopull && (sm->osr_count == 0U)) {
        return PIO_STALL_NONE;
    }
    if (pio_osr_refill(sm)) {
        return PIO_STALL_NONE;
    }
    if (block) {
        sm->fdebug |= PIO_FDEBUG_TXSTALL;
        return PIO_STALL_TX;
    }
    /* A non-blocking pull from an empty FIFO copies X. */
    sm->osr = sm->x;
    sm->osr_count = 0;
    return PIO_STALL_NONE;
}

#if PIO_SIM_HAS_RXFIFO_MOV
/* Indexed MOV shares the PUSH/PULL opcode. Y and immediate indices select
 * one of four slots (RP2350 11.4.8 and 11.4.9). */
static void exec_mov_rxfifo(pio_sm_t *sm, uint8_t operand)
{
    bool from_rx = (operand & PIO_MOV_RXFIFO_GET) != 0U;
    if (!pio_fifo_allows_indexed_mov(sm->config.fifo_join, from_rx)) {
        return;
    }
    bool idx_literal = (operand & PIO_MOV_RXFIFO_IDX) != 0U;
    uint8_t idx = idx_literal ? (uint8_t)(operand & 0x3U) : (uint8_t)(sm->y & 0x3U);
    if (from_rx) {
        sm->osr = sm->rx.buf[idx];
        sm->osr_count = 0;
    } else {
        sm->rx.buf[idx] = sm->isr;
        sm->isr = 0;
        sm->isr_count = 0;
    }
}
#endif /* PIO_SIM_HAS_RXFIFO_MOV */

static exec_result_t exec_mov(pio_sim_t *pio, pio_sm_t *sm, uint8_t operand)
{
    uint8_t dest = (uint8_t)((operand >> 5U) & 7U);
    uint8_t mov_op = (uint8_t)((operand >> 3U) & 3U);
    uint8_t src = (uint8_t)(operand & 7U);
    uint32_t v = read_source(pio, sm, src);
    if (mov_op == PIO_MOV_INVERT) {
        v = ~v;
    } else if (mov_op == PIO_MOV_REVERSE) {
        v = pio_reverse32(v);
    } else {
        /* PIO_MOV_NONE: value unchanged. */
    }
    switch (dest) {
    case PIO_MOV_DST_PINS:
        pio_pads_write(pio, sm, sm->config.out_base, sm->config.out_count, v, false, false);
        break;
    case PIO_MOV_DST_X:
        sm->x = v;
        break;
    case PIO_MOV_DST_Y:
        sm->y = v;
        break;
#if PIO_SIM_HAS_MOV_PINDIRS
    case PIO_MOV_DST_PINDIRS: /* RP2350 only: drives the OUT pin dirs */
        pio_pads_write(pio, sm, sm->config.out_base, sm->config.out_count, v, true, false);
        break;
#endif
    case PIO_MOV_DST_EXEC:
        queue_exec(sm, (uint16_t)v);
        break;
    case PIO_MOV_DST_PC:
        return write_pc(v);
    case PIO_MOV_DST_ISR:
        sm->isr = v;
        sm->isr_count = 0;
        break;
    case PIO_MOV_DST_OSR:
        sm->osr = v;
        sm->osr_count = 0;
        break;
    default:
        break;
    }
    return (exec_result_t){0};
}

static pio_stall_t exec_irq(pio_sim_t *pio, uint8_t sm_idx, uint8_t operand, bool retry)
{
    bool clr = ((operand >> 6U) & 1U) != 0U;
    bool wait = !clr && (operand & 0x20U) != 0U;
    irq_target_t t = resolve_irq_target(sm_idx, (uint8_t)(operand & 0x1FU));
    pio_sim_t *blk = irq_target_block(pio, t.block);
    if (blk != NULL) {
        if (wait && retry) {
            return pio_sim_irq_get(blk, t.index) ? PIO_STALL_IRQ : PIO_STALL_NONE;
        }
        pio_irq_write(blk, t.index, !clr);
    }
    /* A wait on an unlinked neighbouring block remains stalled. */
    return wait ? PIO_STALL_IRQ : PIO_STALL_NONE;
}

static void exec_set(pio_sim_t *pio, pio_sm_t *sm, uint8_t operand)
{
    uint8_t dest = (uint8_t)((operand >> 5U) & 7U);
    uint32_t value = ((uint32_t)operand & 0x1FU);
    switch (dest) {
    case PIO_DST_PINS:
        pio_pads_write(pio, sm, sm->config.set_base, sm->config.set_count, value, false, false);
        break;
    case PIO_DST_X:
        sm->x = value;
        break;
    case PIO_DST_Y:
        sm->y = value;
        break;
    case PIO_DST_PINDIRS:
        pio_pads_write(pio, sm, sm->config.set_base, sm->config.set_count, value, true, false);
        break;
    default:
        break;
    }
}

static exec_result_t exec_one(pio_sim_t *pio, uint8_t sm_idx, uint16_t insn)
{
    pio_sm_t *sm = &pio->sm[sm_idx];
    uint8_t op = (uint8_t)(insn >> 13U);
    uint8_t field = (uint8_t)((insn >> 8U) & 0x1FU);
    uint8_t operand = (uint8_t)(insn & 0xFFU);

    pio_side_delay_t ds = pio_decode_side_delay(&sm->config, field);
    exec_result_t result = {0};
    switch (op) {
    case PIO_OP_JMP:
        result = exec_jmp(pio, sm, operand);
        break;
    case PIO_OP_WAIT:
        result.stall = exec_wait(pio, sm_idx, operand);
        break;
    case PIO_OP_IN:
        result.stall = exec_in(pio, sm_idx, operand);
        break;
    case PIO_OP_OUT:
        result = exec_out(pio, sm, operand);
        break;
    case PIO_OP_PUSHPULL:
#if PIO_SIM_HAS_RXFIFO_MOV
        /* RP2350 indexed RX-FIFO MOV reuses this opcode; operand bit 4 is the
         * discriminator (plain PUSH/PULL encode it as 0). */
        if ((operand & PIO_MOV_RXFIFO_BIT) != 0U) {
            exec_mov_rxfifo(sm, operand);
            break;
        }
#endif
        result.stall = exec_pushpull(sm, operand);
        break;
    case PIO_OP_MOV:
        result = exec_mov(pio, sm, operand);
        break;
    case PIO_OP_IRQ: {
        /* Only a retry of this IRQ WAIT may skip raising the flag. */
        bool retry = sm->stalled && sm->pc == sm->last_pc && insn == sm->last_insn;
        result.stall = exec_irq(pio, sm_idx, operand, retry);
        break;
    }
    case PIO_OP_SET:
        exec_set(pio, sm, operand);
        break;
    default:
        break;
    }

    /* Side-set also takes effect on the first cycle of a stall. */
    if (ds.side_en && ds.ss_data_bits > 0U) {
        pio_pads_write(pio, sm, sm->config.sideset_base, ds.ss_data_bits, ds.side_val,
                       sm->config.sideset_pindirs, true);
    }

    /* MOV/OUT EXEC defer to the injected word's delay. */
    if (result.stall == PIO_STALL_NONE && !sm->exec_pending) {
        result.delay = ds.delay;
    }
    return result;
}

typedef enum {
    EXEC_FETCHED,  /* Instruction memory. Advances the PC on commit. */
    EXEC_INJECTED, /* MOV/OUT EXEC. Keeps the PC parked. */
    EXEC_FORCED,   /* Host write. Also bypasses the divider and delay. */
} exec_source_t;

static void execute(pio_sim_t *pio, uint8_t idx, uint16_t word, exec_source_t source)
{
    pio_sm_t *sm = &pio->sm[idx];
    exec_result_t result = exec_one(pio, idx, word);
    sm->last_pc = sm->pc;
    sm->last_insn = word;
    sm->stall_reason = result.stall;
    sm->stalled = result.stall != PIO_STALL_NONE;
    sm->forced = sm->stalled && source == EXEC_FORCED;
    sm->step = sm->stalled ? PIO_STEP_STALL : PIO_STEP_COMMIT;
    if (sm->stalled) {
        if (source != EXEC_FETCHED) {
            queue_exec(sm, word);
        }
        return;
    }

    /* Explicit PC writes take precedence over wrapping for every source. */
    if (result.writes_pc) {
        sm->pc = result.pc;
    } else if (source == EXEC_FETCHED) {
        sm->pc =
            sm->pc == sm->config.wrap_top ? sm->config.wrap_bottom : (uint8_t)((sm->pc + 1U) & 31U);
    }
    if (source != EXEC_FORCED) {
        sm->delay = result.delay;
    }
}

void pio_sm_cycle(pio_sim_t *pio, uint8_t idx)
{
    pio_sm_t *sm = &pio->sm[idx];
    if (!sm->forced && sm->delay > 0U) {
        sm->delay--;
        sm->step = PIO_STEP_DELAY;
    } else {
        uint16_t word = pio_sim_sm_get_instruction(pio, idx);
        exec_source_t source = EXEC_FETCHED;
        if (sm->exec_pending) {
            source = sm->forced ? EXEC_FORCED : EXEC_INJECTED;
            /* Consume first so a nested MOV/OUT EXEC can issue again. */
            sm->exec_pending = false;
        } else if (!pio->insn_used[sm->pc & 31U]) {
            pio->unwritten_fetches++;
        }
        execute(pio, idx, word, source);
        if (source == EXEC_FORCED || (word >> 13U) == PIO_OP_OUT) {
            return;
        }
    }
    if (autopull_due(sm)) {
        (void)pio_osr_refill(sm);
    }
}

void pio_sim_sm_exec(pio_sim_t *pio, uint8_t sm, uint16_t insn)
{
    uint8_t idx = SM_IDX(sm);
    pio_sm_t *s = &pio->sm[idx];
    if (s->forced) {
        s->exec_pending = false;
    }
    s->stalled = false;
    pio_pads_begin(s);
    execute(pio, idx, insn, EXEC_FORCED);
    pio_pads_commit(pio, (uint8_t)(1U << idx));
    pio_pads_resolve(pio->pads);
    if (s->step == PIO_STEP_COMMIT && pio->on_insn != NULL) {
        pio->on_insn(pio, idx, s->last_pc, insn, pio->trace_ctx);
    }
}
