/* SPDX-License-Identifier: MIT */
#include "pio_debug.h"
#include "pio_observe.h"
#include "pio_sim_internal.h"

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
    if (count != 0U && pio->inputs_applied && events[0].cycle == pio->cycle) {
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

static bool valid_point(const pio_breakpoint_t *point, bool on_chip)
{
    switch (point->kind) {
    case PIO_BREAK_EXECUTE:
    case PIO_BREAK_COMMIT:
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
    case PIO_BREAK_DMA_COMPLETE:
        return on_chip && point->index < PIO_SIM_DMA_NUM_CHANNELS;
    }
    return false;
}

static bool matched(const pio_sim_t *pio, const pio_breakpoint_t *point, uint64_t initial,
                    uint32_t completed, const pio_block_tick_t *tick)
{
    uint8_t i = point->index;
    switch (point->kind) {
    case PIO_BREAK_PC:
        return pio_sim_sm_get_pc(pio, i) == point->value;
    case PIO_BREAK_EXECUTE:
    case PIO_BREAK_COMMIT:
        return tick != NULL && tick->action[i].origin == PIO_ORIGIN_FETCH &&
               tick->action[i].pc == point->value &&
               (tick->action[i].step == PIO_STEP_COMMIT ||
                (point->kind == PIO_BREAK_EXECUTE && tick->action[i].step == PIO_STEP_STALL));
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
    case PIO_BREAK_DMA_COMPLETE:
        return (completed & (UINT32_C(1) << i)) != 0U;
    }
    return false;
}

bool pio_sim_breakpoint_matches(const pio_sim_t *pio, const pio_breakpoint_t *point,
                                uint64_t initial_pins, const pio_block_tick_t *tick)
{
    return pio != NULL && point != NULL && valid_point(point, false) &&
           (tick == NULL || tick->end.cycle == pio->cycle) &&
           matched(pio, point, initial_pins, 0, tick);
}

/* Normalise either public array one entry at a time. The caller's list can
 * be arbitrarily long, and a standalone block always has index zero. */
typedef struct {
    size_t count;
    uint8_t block;
    const pio_breakpoint_t *single;
    const pio_chip_breakpoint_t *multi;
} breakpoint_list_t;

static pio_chip_breakpoint_t breakpoint_at(const breakpoint_list_t *list, size_t i)
{
    if (list->multi != NULL) {
        return list->multi[i];
    }
    return (pio_chip_breakpoint_t){list->block, list->single[i]};
}

static pio_run_result_t run_until(pio_sim_t *standalone, pio_chip_t *chip, breakpoint_list_t list,
                                  uint64_t max_ticks)
{
    pio_run_result_t result = {PIO_RUN_INVALID, 0, SIZE_MAX};
    pio_sim_t *blocks = chip == NULL ? standalone : chip->blocks;
    uint8_t block_count = chip == NULL ? 1U : PIO_SIM_NUM_PIO;
    if (blocks == NULL || list.count == 0U || (list.single == NULL && list.multi == NULL)) {
        return result;
    }
    /* Blocks clocked together can have private pads. Capture the starting
     * levels once per block with a pin-change breakpoint. */
    uint64_t initial[PIO_SIM_NUM_PIO] = {0};
    bool captured[PIO_SIM_NUM_PIO] = {false};
    bool need_actions = false;
    for (size_t i = 0; i < list.count; i++) {
        pio_chip_breakpoint_t entry = breakpoint_at(&list, i);
        if (entry.block >= block_count || !valid_point(&entry.point, chip != NULL)) {
            return result;
        }
        if (entry.point.kind == PIO_BREAK_EXECUTE || entry.point.kind == PIO_BREAK_COMMIT) {
            need_actions = true;
        }
        if (entry.point.kind == PIO_BREAK_PIN_CHANGE && !captured[entry.block]) {
            initial[entry.block] = pio_pads_live(blocks[entry.block].pads);
            captured[entry.block] = true;
        }
    }
    uint32_t completed = 0;
    pio_chip_recorder_t recorder;
    if (need_actions && chip != NULL) {
        (void)pio_chip_record_begin(&recorder, chip);
    }
    const pio_block_tick_t *ticks = NULL;
    for (;;) {
        for (size_t i = 0; i < list.count; i++) {
            pio_chip_breakpoint_t entry = breakpoint_at(&list, i);
            if (matched(&blocks[entry.block], &entry.point, initial[entry.block], completed,
                        ticks == NULL ? NULL : &ticks[entry.block])) {
                result.status = PIO_RUN_HIT;
                result.breakpoint = i;
                return result;
            }
        }
        if (result.ticks == max_ticks) {
            result.status = PIO_RUN_LIMIT;
            return result;
        }
        if (need_actions) {
            if (chip == NULL) {
                (void)pio_sim_tick_capture(standalone, &recorder.frame.block[0]);
            } else {
                (void)pio_chip_record_tick(&recorder);
                completed = recorder.frame.completed;
            }
            ticks = recorder.frame.block;
        } else if (chip == NULL) {
            pio_sim_tick(standalone);
        } else {
            pio_chip_tick(chip);
            completed = chip->dma.completed;
        }
        result.ticks++;
    }
}

pio_run_result_t pio_sim_run_until(pio_sim_t *pio, const pio_breakpoint_t *points, size_t count,
                                   uint64_t max_ticks)
{
    breakpoint_list_t list = {.count = count, .single = points};
    return run_until(pio, NULL, list, max_ticks);
}

pio_run_result_t pio_chip_run_until(pio_chip_t *chip, uint8_t block, const pio_breakpoint_t *points,
                                    size_t count, uint64_t max_ticks)
{
    breakpoint_list_t list = {.count = count, .block = block, .single = points};
    return run_until(NULL, chip, list, max_ticks);
}

pio_run_result_t pio_chip_run_until_any(pio_chip_t *chip, const pio_chip_breakpoint_t *points,
                                        size_t count, uint64_t max_ticks)
{
    breakpoint_list_t list = {.count = count, .multi = points};
    return run_until(NULL, chip, list, max_ticks);
}
