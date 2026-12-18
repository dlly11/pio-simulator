/* SPDX-License-Identifier: MIT */
#include "pio_debug.h"
#include "pio_sim_internal.h"

#include <stdio.h>

void pio_sim_capture(const pio_sim_t *pio, pio_sim_snapshot_t *sample)
{
    uint64_t levels;
    pio_pads_chip_drive(pio->pads, &sample->outputs, &levels);
    sample->cycle = pio->cycle;
    sample->irq = pio->irq;
    sample->inputs = pio->inputs;
    sample->pins = pio_pads_live(pio->pads);
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        const pio_sm_t *s = &pio->sm[i];
        sample->sm[i] = (pio_sm_snapshot_t){
            .step = s->step,
            .stall = s->stall_reason,
            .enabled = s->enabled,
            .pc = s->pc,
            .last_pc = s->last_pc,
            .last_insn = s->last_insn,
            .delay = s->delay,
            .tx = s->tx.count,
            .rx = s->rx.count,
            .fdebug = s->fdebug,
            .x = s->x,
            .y = s->y,
            .isr = s->isr,
            .osr = s->osr,
            .in_count = s->isr_count,
            .out_count = s->osr_count,
        };
    }
}

void pio_trace_cycle(const pio_sim_t *pio)
{
    pio_sim_snapshot_t sample;
    pio_sim_capture(pio, &sample);
    pio->on_cycle(&sample, pio->cycle_ctx);
}

void pio_sim_set_cycle_trace(pio_sim_t *pio, pio_cycle_trace_fn fn, void *ctx)
{
    pio->on_cycle = fn;
    pio->cycle_ctx = ctx;
}

bool pio_sim_set_stimulus(pio_sim_t *pio, const pio_stimulus_t *events, size_t count)
{
    if (pio == NULL || (events == NULL && count != 0U)) {
        return false;
    }
    uint64_t first = pio->cycle;
    for (size_t i = 0; i < count; i++) {
        const pio_stimulus_t *e = &events[i];
        if (e->cycle < first || e->pin >= PIO_SIM_NUM_PINS ||
            (unsigned)e->drive > (unsigned)PIO_RELEASE) {
            return false;
        }
        first = e->cycle;
    }
    pio->events = count == 0U ? NULL : events;
    pio->event_count = count;
    return true;
}

void pio_apply_events(pio_sim_t *pio)
{
    while (pio->event_count != 0U && pio->events->cycle == pio->cycle) {
        const pio_stimulus_t *e = pio->events++;
        if (e->drive == PIO_RELEASE) {
            pio_sim_release_pin(pio, e->pin);
        } else {
            pio_sim_set_pin(pio, e->pin, e->drive == PIO_DRIVE_HIGH);
        }
        pio->event_count--;
    }
    if (pio->event_count == 0U) {
        pio->events = NULL;
    }
}

static const char *stall_description(pio_stall_t reason)
{
    switch (reason) {
    case PIO_STALL_TX:
        return "TX FIFO empty";
    case PIO_STALL_RX:
        return "RX FIFO full";
    case PIO_STALL_REFILL:
        return "waiting one clock for autopull";
    case PIO_STALL_PIN:
        return "waiting for pin level";
    case PIO_STALL_IRQ:
        return "waiting for IRQ flag";
    case PIO_STALL_NONE:
        return "running";
    }
    return "unknown stall";
}

bool pio_sim_describe_stall(const pio_sim_t *pio, uint8_t sm, char *text, size_t size)
{
    if (pio == NULL || sm >= PIO_SIM_NUM_SM || text == NULL || size == 0U) {
        return false;
    }
    const pio_sm_t *s = &pio->sm[sm];
    char insn[64];
    if (!s->stalled || !pio_sim_disassemble(s->last_insn, &s->config, insn, sizeof(insn))) {
        text[0] = '\0';
        return false;
    }
    int n = snprintf(text, size, "SM%u PC %u (%s) %s", sm, s->last_pc, insn,
                     stall_description(s->stall_reason));
    return n >= 0 && (size_t)n < size;
}

static bool valid_point(const pio_breakpoint_t *point)
{
    switch (point->kind) {
    case PIO_BREAK_PC:
        return point->index < PIO_SIM_NUM_SM && point->value < PIO_SIM_INSN_COUNT;
    case PIO_BREAK_STALL:
        return point->index < PIO_SIM_NUM_SM && point->value <= PIO_STALL_IRQ;
    case PIO_BREAK_TX_EMPTY:
    case PIO_BREAK_RX_READY:
        return point->index < PIO_SIM_NUM_SM;
    case PIO_BREAK_IRQ:
        return point->index < PIO_SIM_NUM_IRQ && point->value < 2U;
    case PIO_BREAK_PIN:
        return point->index < PIO_SIM_NUM_PINS && point->value < 2U;
    case PIO_BREAK_PIN_CHANGE:
        return point->index < PIO_SIM_NUM_PINS;
    }
    return false;
}

static bool matched(const pio_sim_t *pio, const pio_breakpoint_t *point, uint64_t initial)
{
    uint8_t i = point->index;
    switch (point->kind) {
    case PIO_BREAK_PC:
        return pio_sim_sm_get_pc(pio, i) == point->value;
    case PIO_BREAK_STALL:
        return pio_sim_sm_is_stalled(pio, i) &&
               (point->value == 0U || pio_sim_sm_get_stall_reason(pio, i) == point->value);
    case PIO_BREAK_TX_EMPTY:
        return pio_sim_sm_is_tx_fifo_empty(pio, i);
    case PIO_BREAK_RX_READY:
        return !pio_sim_sm_is_rx_fifo_empty(pio, i);
    case PIO_BREAK_IRQ:
        return pio_sim_irq_get(pio, i) == (point->value != 0U);
    case PIO_BREAK_PIN:
        return pio_sim_get_pin(pio, i) == (point->value != 0U);
    case PIO_BREAK_PIN_CHANGE:
        return pio_sim_get_pin(pio, i) != ((initial & (UINT64_C(1) << i)) != 0U);
    }
    return false;
}

static pio_run_result_t run_until(pio_chip_t *chip, pio_sim_t *pio, const pio_breakpoint_t *points,
                                  size_t count, uint64_t max_ticks)
{
    pio_run_result_t result = {PIO_RUN_INVALID, 0, SIZE_MAX};
    if (pio == NULL || points == NULL || count == 0U) {
        return result;
    }
    for (size_t i = 0; i < count; i++) {
        if (!valid_point(&points[i])) {
            return result;
        }
    }
    uint64_t initial = pio_pads_live(pio->pads);
    for (;;) {
        for (size_t i = 0; i < count; i++) {
            if (matched(pio, &points[i], initial)) {
                result.status = PIO_RUN_HIT;
                result.breakpoint = i;
                return result;
            }
        }
        if (result.ticks == max_ticks) {
            result.status = PIO_RUN_LIMIT;
            return result;
        }
        if (chip == NULL) {
            pio_sim_tick(pio);
        } else {
            pio_chip_tick(chip);
        }
        result.ticks++;
    }
}

pio_run_result_t pio_sim_run_until(pio_sim_t *pio, const pio_breakpoint_t *points, size_t count,
                                   uint64_t max_ticks)
{
    return run_until(NULL, pio, points, count, max_ticks);
}

pio_run_result_t pio_chip_run_until(pio_chip_t *chip, uint8_t block, const pio_breakpoint_t *points,
                                    size_t count, uint64_t max_ticks)
{
    return run_until(chip, pio_chip_pio(chip, block), points, count, max_ticks);
}
