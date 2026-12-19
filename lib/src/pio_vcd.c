/* SPDX-License-Identifier: MIT */
#include "pio_clk_internal.h"
#include "pio_vcd_internal.h"

#include <inttypes.h>

static bool selected(uint64_t mask, uint8_t i) { return (mask & (UINT64_C(1) << i)) != 0U; }

static void write_bits(FILE *stream, uint64_t value, unsigned width)
{
    (void)fputc('b', stream);
    for (unsigned i = width; i != 0U; i--) {
        (void)fputc((value & (UINT64_C(1) << (i - 1U))) ? '1' : '0', stream);
    }
}

void pio_vcd_field(const pio_vcd_scope_t *scope, const char *name, unsigned width, uint64_t value,
                   uint64_t previous)
{
    if (scope->declare) {
        (void)fprintf(scope->stream, "$var wire %u %s%s %s $end\n", width, scope->prefix, name,
                      name);
    } else if (scope->initial || previous != value) {
        write_bits(scope->stream, value, width);
        (void)fprintf(scope->stream, " %s%s\n", scope->prefix, name);
    }
}

void pio_vcd_sm_fields(const pio_vcd_scope_t *scope, const pio_sm_snapshot_t *value,
                       const pio_sm_snapshot_t *previous)
{
#define SIGNAL(field, width) pio_vcd_field(scope, #field, width, value->field, previous->field)
    SIGNAL(enabled, 1);
    SIGNAL(pc, 5);
    SIGNAL(last_pc, 5);
    SIGNAL(last_insn, 16);
    SIGNAL(step, 2);
    SIGNAL(stall, 3);
    SIGNAL(delay, 5);
    SIGNAL(tx, 4);
    SIGNAL(rx, 4);
    SIGNAL(fdebug, 4);
    SIGNAL(x, 32);
    SIGNAL(y, 32);
    SIGNAL(isr, 32);
    SIGNAL(osr, 32);
    SIGNAL(in_count, 6);
    SIGNAL(out_count, 6);
#undef SIGNAL
}

static void sm_signals(pio_vcd_t *writer, uint8_t index, const pio_sm_snapshot_t *sample)
{
    pio_vcd_scope_t scope = {
        .stream = writer->stream, .declare = sample == NULL, .initial = !writer->started};
    (void)snprintf(scope.prefix, sizeof scope.prefix, "s%u", index);
    if (sample == NULL) {
        (void)fprintf(writer->stream, "$scope module sm%u $end\n", index);
        sample = &writer->previous.sm[index];
    }
    pio_vcd_sm_fields(&scope, sample, &writer->previous.sm[index]);
    if (scope.declare) {
        (void)fputs("$upscope $end\n", writer->stream);
    }
}

static bool begin(pio_vcd_t *writer, FILE *stream, pio_clk_ratio_t rate, uint64_t pin_mask,
                  uint8_t sm_mask)
{
    if (writer == NULL || stream == NULL || rate.num == 0U || sm_mask >= (1U << PIO_SIM_NUM_SM)) {
        return false;
    }
    *writer = (pio_vcd_t){.stream = stream,
                          .hz = rate.num,
                          .hz_den = rate.den,
                          .pin_mask = pin_mask,
                          .sm_mask = sm_mask};
    (void)fputs("$timescale 1 ps $end\n$scope module pio $end\n$var wire 8 irq irq $end\n", stream);
    for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
        if (selected(pin_mask, pin)) {
            (void)fprintf(stream, "$var wire 1 p%u gpio%u $end\n", pin, pin);
            (void)fprintf(stream, "$var wire 1 o%u gpio%u_oe $end\n", pin, pin);
            (void)fprintf(stream, "$var wire 1 i%u gpio%u_in $end\n", pin, pin);
        }
    }
    for (uint8_t sm = 0; sm < PIO_SIM_NUM_SM; sm++) {
        if (selected(sm_mask, sm)) {
            sm_signals(writer, sm, NULL);
        }
    }
    (void)fputs("$upscope $end\n$enddefinitions $end\n", stream);
    writer->failed = ferror(stream) != 0;
    return !writer->failed;
}

bool pio_vcd_begin(pio_vcd_t *writer, FILE *stream, uint64_t hz, uint64_t pin_mask, uint8_t sm_mask)
{
    return hz <= UINT32_MAX && begin(writer, stream, (pio_clk_ratio_t){hz, 1}, pin_mask, sm_mask);
}

bool pio_vcd_begin_clock(pio_vcd_t *writer, FILE *stream, const pio_clk_tree_t *clock,
                         uint64_t pin_mask, uint8_t sm_mask)
{
    return clock != NULL && begin(writer, stream, pio_clk_sys_ratio(clock), pin_mask, sm_mask);
}

static void pin_change(pio_vcd_t *writer, uint8_t pin, char id, uint64_t value, uint64_t previous)
{
    if (!writer->started || selected(value ^ previous, pin)) {
        (void)fprintf(writer->stream, "%c%c%u\n", selected(value, pin) ? '1' : '0', id, pin);
    }
}

bool pio_vcd_write(pio_vcd_t *writer, const pio_sim_snapshot_t *sample)
{
    if (writer == NULL || writer->stream == NULL || writer->failed) {
        return false;
    }
    uint64_t ps;
    pio_clk_ratio_t rate = {writer->hz, writer->hz_den};
    const pio_sim_snapshot_t *prev = &writer->previous;
    if (sample == NULL || (writer->started && sample->cycle <= prev->cycle) ||
        !pio_clk_time_ps(sample->cycle, rate, &ps)) {
        writer->failed = true;
        return false;
    }
    FILE *stream = writer->stream;
    (void)fprintf(stream, "#%" PRIu64 "\n", ps);
    if (!writer->started) {
        (void)fputs("$dumpvars\n", stream);
    }
    if (!writer->started || sample->irq != prev->irq) {
        write_bits(stream, sample->irq, 8);
        (void)fputs(" irq\n", stream);
    }
    for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
        if (selected(writer->pin_mask, pin)) {
            pin_change(writer, pin, 'p', sample->pins, prev->pins);
            pin_change(writer, pin, 'o', sample->outputs, prev->outputs);
            pin_change(writer, pin, 'i', sample->inputs, prev->inputs);
        }
    }
    for (uint8_t sm = 0; sm < PIO_SIM_NUM_SM; sm++) {
        if (selected(writer->sm_mask, sm)) {
            sm_signals(writer, sm, &sample->sm[sm]);
        }
    }
    if (!writer->started) {
        (void)fputs("$end\n", stream);
    }
    writer->previous = *sample;
    writer->started = true;
    writer->failed = ferror(stream) != 0;
    return !writer->failed;
}

void pio_vcd_trace(const pio_sim_snapshot_t *sample, void *ctx)
{
    (void)pio_vcd_write(ctx, sample);
}

bool pio_vcd_end(pio_vcd_t *writer)
{
    if (writer == NULL || writer->stream == NULL) {
        return false;
    }
    int status = fflush(writer->stream);
    writer->stream = NULL;
    return !writer->failed && status == 0;
}
