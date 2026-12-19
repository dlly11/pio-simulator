/* SPDX-License-Identifier: MIT */
#include "pio_sim_internal.h"

void pio_sim_sm_restart(pio_sim_t *pio, uint8_t sm)
{
    pio_sm_t *s = &pio->sm[SM_IDX(sm)];
    s->isr = 0;
    s->osr_count = 32;
    s->isr_count = 0;
    s->delay = 0;
    s->stalled = false;
    s->stall_reason = PIO_STALL_NONE;
    s->step = PIO_STEP_IDLE;
    s->forced = false;
    s->exec_pending = false;
    s->exec_insn = 0;
    s->sticky_mask = 0;
    pio_pads_begin(s);
}

bool pio_sim_sm_is_exec_stalled(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].forced;
}

pio_stall_t pio_sim_sm_get_stall_reason(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].stall_reason;
}

void pio_sim_sm_set_enabled(pio_sim_t *pio, uint8_t sm, bool enabled)
{
    pio->sm[SM_IDX(sm)].enabled = enabled;
}

bool pio_sim_sm_is_enabled(const pio_sim_t *pio, uint8_t sm) { return pio->sm[SM_IDX(sm)].enabled; }

bool pio_sim_sm_is_stalled(const pio_sim_t *pio, uint8_t sm) { return pio->sm[SM_IDX(sm)].stalled; }

void pio_sim_set_sm_mask_enabled(pio_sim_t *pio, uint8_t sm_mask, bool enabled)
{
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        if ((sm_mask & (1U << i)) != 0U) {
            pio->sm[i].enabled = enabled;
        }
    }
}

void pio_sim_enable_sm_mask_in_sync(pio_sim_t *pio, uint8_t sm_mask)
{
    pio_sim_set_sm_mask_enabled(pio, sm_mask, true);
    pio_sim_clkdiv_restart_sm_mask(pio, sm_mask); /* phase-align the started SMs */
}

/* ── Configuration ─────────────────────────────────────────────────────────── */

/* Pin-span counts are at most 32 (the SM pin window): clamp so the pin-drive
 * loops never shift a 32-bit value by ≥ 32. */
static uint8_t clamp_pin_count(uint8_t count) { return (count > 32U) ? 32U : count; }

static uint8_t clamp_thresh(uint8_t threshold)
{
    return ((threshold == 0U) || (threshold > 32U)) ? 32U : threshold;
}

pio_sm_config pio_get_default_sm_config(void)
{
    return (pio_sm_config){
        .wrap_top = PIO_SIM_INSN_COUNT - 1U,
        .out_dir = PIO_SHIFT_RIGHT,
        .in_dir = PIO_SHIFT_RIGHT,
        .pull_thresh = 32,
        .push_thresh = 32,
        .in_count = 32,
        .clkdiv_int = 1,
    };
}

void sm_config_set_out_pins(pio_sm_config *c, uint8_t out_base, uint8_t out_count)
{
    c->out_base = out_base;
    c->out_count = clamp_pin_count(out_count);
}

void sm_config_set_out_pin_base(pio_sm_config *c, uint8_t out_base) { c->out_base = out_base; }

void sm_config_set_out_pin_count(pio_sm_config *c, uint8_t out_count)
{
    c->out_count = clamp_pin_count(out_count);
}

void sm_config_set_set_pins(pio_sm_config *c, uint8_t set_base, uint8_t set_count)
{
    c->set_base = set_base;
    c->set_count = clamp_pin_count(set_count);
}

void sm_config_set_set_pin_base(pio_sm_config *c, uint8_t set_base) { c->set_base = set_base; }

void sm_config_set_set_pin_count(pio_sm_config *c, uint8_t set_count)
{
    c->set_count = clamp_pin_count(set_count);
}

void sm_config_set_in_pins(pio_sm_config *c, uint8_t in_base) { c->in_base = in_base; }

void sm_config_set_in_pin_base(pio_sm_config *c, uint8_t in_base) { c->in_base = in_base; }
#if PIO_SIM_HAS_IN_PIN_COUNT
void sm_config_set_in_pin_count(pio_sm_config *c, uint8_t in_count)
{
    c->in_count = ((in_count == 0U) || (in_count > 32U)) ? 32U : in_count;
}
#endif
void sm_config_set_sideset_pins(pio_sm_config *c, uint8_t sideset_base)
{
    c->sideset_base = sideset_base;
}

void sm_config_set_sideset(pio_sm_config *c, uint8_t bit_count, bool optional, bool pindirs)
{
    c->sideset_total_bits = bit_count;
    c->sideset_opt = optional;
    c->sideset_pindirs = pindirs;
}

void sm_config_set_wrap(pio_sm_config *c, uint8_t wrap_target, uint8_t wrap)
{
    /* Both ends address the 32-word instruction memory. */
    c->wrap_bottom = (uint8_t)(wrap_target % PIO_SIM_INSN_COUNT);
    c->wrap_top = (uint8_t)(wrap % PIO_SIM_INSN_COUNT);
}

void sm_config_set_clkdiv_int_frac(pio_sm_config *c, uint16_t div_int, uint8_t div_frac)
{
    c->clkdiv_int = div_int;
    c->clkdiv_frac = div_frac;
}
/* As in the SDK, define this as zero to truncate fractional dividers. */
#ifndef PIO_SIM_CLKDIV_ROUND_NEAREST
#define PIO_SIM_CLKDIV_ROUND_NEAREST 1
#endif
void sm_config_set_clkdiv(pio_sm_config *c, float div)
{
    if (!(div >= 1.0F)) { /* Includes NaN. */
        div = 1.0F;
    }
    if (div >= 65536.0F) {
        sm_config_set_clkdiv_int_frac(c, 0, 0);
        return;
    }
    double scaled = (double)div * 256.0;
#if PIO_SIM_CLKDIV_ROUND_NEAREST
    scaled += 0.5;
#endif
    uint32_t fixed = (uint32_t)scaled;
    sm_config_set_clkdiv_int_frac(c, (uint16_t)(fixed >> 8U), (uint8_t)fixed);
}

void sm_config_set_out_shift(pio_sm_config *c, bool shift_right, bool autopull,
                             uint8_t pull_threshold)
{
    c->out_dir = shift_right ? PIO_SHIFT_RIGHT : PIO_SHIFT_LEFT;
    c->autopull = autopull;
    c->pull_thresh = clamp_thresh(pull_threshold);
}

void sm_config_set_in_shift(pio_sm_config *c, bool shift_right, bool autopush,
                            uint8_t push_threshold)
{
    c->in_dir = shift_right ? PIO_SHIFT_RIGHT : PIO_SHIFT_LEFT;
    c->autopush = autopush;
    c->push_thresh = clamp_thresh(push_threshold);
}

void sm_config_set_fifo_join(pio_sm_config *c, pio_fifo_join_t join)
{
    c->fifo_join = (uint8_t)join;
}

void sm_config_set_mov_status(pio_sm_config *c, pio_status_sel_t status_sel, uint8_t status_n)
{
    c->status_sel = (uint8_t)status_sel;
    c->status_n = status_n;
}

void sm_config_set_jmp_pin(pio_sm_config *c, uint8_t pin) { c->jmp_pin = pin; }

void sm_config_set_out_special(pio_sm_config *c, bool sticky, bool has_enable_pin,
                               uint8_t enable_bit_index)
{
    c->out_sticky = sticky;
    c->out_inline_en = has_enable_pin;
    c->out_en_sel = (uint8_t)(enable_bit_index & 0x1FU);
}

void pio_sim_clkdiv_restart_sm_mask(pio_sim_t *pio, uint8_t sm_mask)
{
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        if ((sm_mask & (uint8_t)(1U << i)) != 0U) {
            pio->sm[i].clk_accum = 0;
        }
    }
}

void pio_sim_sm_clkdiv_restart(pio_sim_t *pio, uint8_t sm) { pio->sm[SM_IDX(sm)].clk_accum = 0; }

void pio_sim_sm_set_pc(pio_sim_t *pio, uint8_t sm, uint8_t pc)
{
    /* PC indexes the 32-word instruction memory; keep it in range. */
    pio->sm[SM_IDX(sm)].pc = (uint8_t)(pc % PIO_SIM_INSN_COUNT);
}

uint8_t pio_sim_sm_get_pc(const pio_sim_t *pio, uint8_t sm) { return pio->sm[SM_IDX(sm)].pc; }

uint32_t pio_sim_sm_get_x(const pio_sim_t *pio, uint8_t sm) { return pio->sm[SM_IDX(sm)].x; }
uint32_t pio_sim_sm_get_y(const pio_sim_t *pio, uint8_t sm) { return pio->sm[SM_IDX(sm)].y; }
uint32_t pio_sim_sm_get_isr(const pio_sim_t *pio, uint8_t sm) { return pio->sm[SM_IDX(sm)].isr; }
uint32_t pio_sim_sm_get_osr(const pio_sim_t *pio, uint8_t sm) { return pio->sm[SM_IDX(sm)].osr; }

uint8_t pio_sim_sm_get_isr_count(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].isr_count;
}

uint8_t pio_sim_sm_get_osr_count(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].osr_count;
}

uint16_t pio_sim_sm_get_instruction(const pio_sim_t *pio, uint8_t sm)
{
    const pio_sm_t *s = &pio->sm[SM_IDX(sm)];
    return s->exec_pending ? s->exec_insn : pio->insn[s->pc % PIO_SIM_INSN_COUNT];
}

void pio_sim_sm_set_status_value(pio_sim_t *pio, uint8_t sm, uint32_t value)
{
    pio->sm[SM_IDX(sm)].status_value = value;
    pio->sm[SM_IDX(sm)].status_override = true;
}

void pio_sim_sm_clear_status_value(pio_sim_t *pio, uint8_t sm)
{
    pio->sm[SM_IDX(sm)].status_override = false;
}

bool pio_sim_sm_get_status_value(const pio_sim_t *pio, uint8_t sm, uint32_t *value)
{
    const pio_sm_t *s = &pio->sm[SM_IDX(sm)];
    if (s->status_override && (value != NULL)) {
        *value = s->status_value;
    }
    return s->status_override;
}

pio_sm_config pio_sim_sm_get_config(const pio_sim_t *pio, uint8_t sm)
{
    return pio->sm[SM_IDX(sm)].config;
}

void pio_sim_sm_set_config(pio_sim_t *pio, uint8_t sm, const pio_sm_config *c)
{
    pio_sm_t *s = &pio->sm[SM_IDX(sm)];
    pio_sm_config next = c == NULL ? pio_get_default_sm_config() : *c;
    if (!pio_fifo_layout(next.fifo_join, &s->tx.cap, &s->rx.cap)) {
        next.fifo_join = PIO_FIFO_JOIN_NONE;
    }
    if (s->config.fifo_join != next.fifo_join) {
        pio_sim_sm_clear_fifos(pio, sm);
    }
    next.out_en_sel &= 31U;
    next.wrap_bottom &= 31U;
    next.wrap_top &= 31U;
    next.out_count = clamp_pin_count(next.out_count);
    next.set_count = clamp_pin_count(next.set_count);
    next.pull_thresh = clamp_thresh(next.pull_thresh);
    next.push_thresh = clamp_thresh(next.push_thresh);
    if (!next.out_sticky) {
        s->sticky_mask = 0;
    }
    /* Keep the elapsed phase. Whole periods of a shorter divider have
     * already passed and must never generate catch-up pulses. */
    uint32_t period = pio_clkdiv_period(&next);
    if (s->clk_accum >= period) {
        s->clk_accum %= period;
    }
    s->config = next;
}

void pio_sim_sm_init(pio_sim_t *pio, uint8_t sm, uint8_t initial_pc, const pio_sm_config *c)
{
    pio_sim_sm_set_enabled(pio, sm, false);
    pio_sim_sm_clear_status_value(pio, sm);
    pio_sim_sm_set_config(pio, sm, c);
    pio_sim_sm_clear_fifos(pio, sm);
    pio_sim_sm_clear_fdebug(pio, sm, UINT8_MAX);
    pio_sim_sm_restart(pio, sm);
    pio_sim_sm_clkdiv_restart(pio, sm);
    pio_sim_sm_set_pc(pio, sm, initial_pc);
}
