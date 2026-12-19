/* SPDX-License-Identifier: MIT */
#include "pio_clk_internal.h"
#include "pio_vcd_internal.h"

#include <inttypes.h>

#define PIN_MASK ((UINT64_C(1) << PIO_SIM_NUM_PINS) - 1U)
#define CHANNEL_MASK ((UINT32_C(1) << PIO_SIM_DMA_NUM_CHANNELS) - 1U)
#define SM_MASK ((1U << PIO_SIM_NUM_SM) - 1U)

static bool valid_selection(const pio_chip_vcd_selection_t *selection)
{
    if ((selection->pins & ~PIN_MASK) != 0U || (selection->channels & ~CHANNEL_MASK) != 0U) {
        return false;
    }
    for (uint8_t i = 0; i < PIO_SIM_NUM_PIO; i++) {
        if (selection->machines[i] > SM_MASK) {
            return false;
        }
    }
    return true;
}

static void begin_scope(const pio_vcd_scope_t *scope, const char *name, unsigned index)
{
    if (scope->declare) {
        (void)fprintf(scope->stream, "$scope module %s%u $end\n", name, index);
    }
}

static void end_scope(const pio_vcd_scope_t *scope)
{
    if (scope->declare) {
        (void)fputs("$upscope $end\n", scope->stream);
    }
}

static void sm_fields(const pio_chip_vcd_t *writer, pio_vcd_scope_t scope, uint8_t b, uint8_t s)
{
    const pio_chip_frame_t *v = &writer->recorder->frame;
    const pio_chip_frame_t *p = &writer->previous;
    begin_scope(&scope, "sm", s);
    (void)snprintf(scope.prefix, sizeof scope.prefix, "p%us%u_", b, s);
    pio_vcd_sm_fields(&scope, &v->block[b].end.sm[s], &p->block[b].end.sm[s]);
#define ACTION(name, width, field)                                                                 \
    pio_vcd_field(&scope, name, width, v->block[b].action[s].field, p->block[b].action[s].field)
    ACTION("action_enabled", 1, enabled);
    ACTION("action_step", 2, step);
    ACTION("action_stall", 3, stall);
    ACTION("origin", 2, origin);
    ACTION("attempt_pc", 5, pc);
    ACTION("attempt_word", 16, word);
#undef ACTION
    pio_vcd_field(&scope, "tx_before", 4, v->tx_before[b][s], p->tx_before[b][s]);
    pio_vcd_field(&scope, "rx_before", 4, v->rx_before[b][s], p->rx_before[b][s]);
    end_scope(&scope);
}

static void pin_field(const pio_vcd_scope_t *scope, uint8_t pin, const char *suffix,
                      uint64_t current, uint64_t old)
{
    uint64_t bit = UINT64_C(1) << pin;
    if (!scope->declare && !scope->initial && ((current ^ old) & bit) == 0U) {
        return;
    }
    char name[32];
    (void)snprintf(name, sizeof name, "gpio%u%s", pin, suffix);
    pio_vcd_field(scope, name, 1, (current & bit) != 0U, (old & bit) != 0U);
}

static void block_fields(const pio_chip_vcd_t *writer, pio_vcd_scope_t scope, uint8_t b)
{
    const pio_chip_frame_t *v = &writer->recorder->frame;
    const pio_chip_frame_t *p = &writer->previous;
    const pio_sim_snapshot_t *current = &v->block[b].end;
    const pio_sim_snapshot_t *old = &p->block[b].end;
    begin_scope(&scope, "pio", b);
    (void)snprintf(scope.prefix, sizeof scope.prefix, "p%u_", b);
    pio_vcd_field(&scope, "active", 1, (v->active >> b) & 1U, (p->active >> b) & 1U);
    pio_vcd_field(&scope, "cycle", 64, current->cycle, old->cycle);
    pio_vcd_field(&scope, "irq", 8, current->irq, old->irq);
    for (uint8_t i = 0; i < PIO_SIM_NUM_PINS; i++) {
        if ((writer->selection.pins & (UINT64_C(1) << i)) != 0U) {
            pin_field(&scope, i, "", current->pins, old->pins);
            pin_field(&scope, i, "_oe", current->outputs, old->outputs);
            pin_field(&scope, i, "_in", current->inputs, old->inputs);
            pin_field(&scope, i, "_conflict", v->block[b].conflicts.pins,
                      p->block[b].conflicts.pins);
        }
    }
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        if ((writer->selection.machines[b] & (1U << i)) != 0U) {
            sm_fields(writer, scope, b, i);
        }
    }
    end_scope(&scope);
}

static void channel_fields(const pio_chip_vcd_t *writer, pio_vcd_scope_t scope, uint8_t c)
{
    const pio_chip_frame_t *v = &writer->recorder->frame;
    const pio_chip_frame_t *p = &writer->previous;
    begin_scope(&scope, "ch", c);
    (void)snprintf(scope.prefix, sizeof scope.prefix, "d%u_", c);
    pio_vcd_field(&scope, "decision", 3, v->decision[c], p->decision[c]);
    pio_vcd_field(&scope, "busy", 1, (v->busy >> c) & 1U, (p->busy >> c) & 1U);
    pio_vcd_field(&scope, "remaining", 32, v->remaining[c], p->remaining[c]);
    const pio_dma_transfer_t empty = {0};
    const pio_dma_transfer_t *now = v->transfer.channel == c ? &v->transfer : &empty;
    const pio_dma_transfer_t *old = p->transfer.channel == c ? &p->transfer : &empty;
#define TRANSFER(name, width, field) pio_vcd_field(&scope, name, width, now->field, old->field)
    TRANSFER("valid", 1, valid);
    TRANSFER("bytes", 3, bytes);
    TRANSFER("treq", 6, treq);
    TRANSFER("read_kind", 2, read.kind);
    TRANSFER("read_slot", 2, read.slot);
    TRANSFER("read_sm", 2, read.sm);
    TRANSFER("read_byte_offset", 2, read.byte_offset);
    TRANSFER("write_kind", 2, write.kind);
    TRANSFER("write_slot", 2, write.slot);
    TRANSFER("write_sm", 2, write.sm);
    TRANSFER("write_byte_offset", 2, write.byte_offset);
    TRANSFER("value", 32, value);
#undef TRANSFER
    end_scope(&scope);
}

static void signals(const pio_chip_vcd_t *writer, bool declare, bool initial)
{
    const pio_chip_frame_t *v = &writer->recorder->frame;
    const pio_chip_frame_t *p = &writer->previous;
    pio_vcd_scope_t scope = {.stream = writer->stream, .declare = declare, .initial = initial};
    pio_vcd_field(&scope, "elapsed", 64, v->elapsed, p->elapsed);
    for (uint8_t i = 0; i < PIO_SIM_NUM_PIO; i++) {
        block_fields(writer, scope, i);
    }
    if (declare) {
        (void)fputs("$scope module dma $end\n", writer->stream);
    }
    uint32_t mask = writer->selection.channels;
    pio_vcd_field(&scope, "dreq", PIO_SIM_NUM_PIO * 8U, v->dreq, p->dreq);
    pio_vcd_field(&scope, "timer_credit", PIO_SIM_DMA_NUM_TIMERS, v->timer_credit, p->timer_credit);
    pio_vcd_field(&scope, "completed", PIO_SIM_DMA_NUM_CHANNELS, v->completed & mask,
                  p->completed & mask);
    pio_vcd_field(&scope, "intr", PIO_SIM_DMA_NUM_CHANNELS, v->intr & mask, p->intr & mask);
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_IRQS; i++) {
        char name[16];
        (void)snprintf(name, sizeof name, "ints%u", i);
        pio_vcd_field(&scope, name, PIO_SIM_DMA_NUM_CHANNELS, v->ints[i] & mask, p->ints[i] & mask);
    }
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_CHANNELS; i++) {
        if ((mask & (UINT32_C(1) << i)) != 0U) {
            channel_fields(writer, scope, i);
        }
    }
    end_scope(&scope);
}

bool pio_chip_vcd_begin(pio_chip_vcd_t *writer, FILE *stream, const pio_chip_recorder_t *rec,
                        const pio_chip_vcd_selection_t *selection)
{
    if (writer == NULL || stream == NULL || rec == NULL || rec->chip == NULL ||
        rec->frame.elapsed != 0U || (selection != NULL && !valid_selection(selection))) {
        return false;
    }
    pio_clk_ratio_t rate = pio_clk_sys_ratio(&rec->chip->clk);
    if (rate.num == 0U) {
        return false;
    }
    pio_chip_vcd_selection_t all = {.pins = PIN_MASK, .channels = CHANNEL_MASK};
    for (uint8_t i = 0; i < PIO_SIM_NUM_PIO; i++) {
        all.machines[i] = SM_MASK;
    }
    *writer = (pio_chip_vcd_t){.stream = stream,
                               .recorder = rec,
                               .hz = rate.num,
                               .hz_den = rate.den,
                               .selection = selection == NULL ? all : *selection};
    (void)fputs("$timescale 1 ps $end\n$scope module chip $end\n", stream);
    signals(writer, true, true);
    (void)fputs("$upscope $end\n$enddefinitions $end\n#0\n$dumpvars\n", stream);
    signals(writer, false, true);
    (void)fputs("$end\n", stream);
    writer->previous = rec->frame;
    writer->failed = ferror(stream) != 0;
    return !writer->failed;
}

bool pio_chip_vcd_write(pio_chip_vcd_t *writer)
{
    if (writer == NULL || writer->stream == NULL || writer->failed) {
        return false;
    }
    const pio_chip_recorder_t *rec = writer->recorder;
    pio_clk_ratio_t rate = pio_clk_sys_ratio(&rec->chip->clk);
    uint64_t ps;
    if (rate.num != writer->hz || rate.den != writer->hz_den ||
        writer->previous.elapsed == UINT64_MAX ||
        rec->frame.elapsed != writer->previous.elapsed + 1U ||
        !pio_clk_time_ps(rec->frame.elapsed, rate, &ps)) {
        writer->failed = true;
        return false;
    }
    (void)fprintf(writer->stream, "#%" PRIu64 "\n", ps);
    signals(writer, false, false);
    writer->previous = rec->frame;
    writer->failed = ferror(writer->stream) != 0;
    return !writer->failed;
}

bool pio_chip_vcd_end(pio_chip_vcd_t *writer)
{
    if (writer == NULL || writer->stream == NULL) {
        return false;
    }
    int status = fflush(writer->stream);
    writer->stream = NULL;
    return !writer->failed && status == 0;
}
