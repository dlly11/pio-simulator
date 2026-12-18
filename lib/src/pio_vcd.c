/* SPDX-License-Identifier: MIT */
#include "pio_vcd.h"

#include <inttypes.h>

static bool selected(uint64_t mask, uint8_t i) { return (mask & (UINT64_C(1) << i)) != 0U; }

/* Split at whole seconds and then nanoseconds to avoid overflowing the
 * fractional product even for a 32-bit clock rate. */
static bool time_ps(uint64_t cycle, uint64_t hz, uint64_t *result)
{
    if (hz == 0U || hz > UINT32_MAX) {
        return false;
    }
    uint64_t seconds = cycle / hz;
    uint64_t fraction = (cycle % hz) * UINT64_C(1000000000);
    uint64_t remainder = (fraction % hz) * 1000U;
    uint64_t ps = ((fraction / hz) * 1000U) + ((remainder + (hz / 2U)) / hz);
    const uint64_t second = UINT64_C(1000000000000);
    if (seconds > (UINT64_MAX - ps) / second) {
        return false;
    }
    *result = (seconds * second) + ps;
    return true;
}

static void write_bits(FILE *stream, uint32_t value, unsigned width)
{
    (void)fputc('b', stream);
    for (unsigned i = width; i != 0U; i--) {
        (void)fputc((value & (UINT32_C(1) << (i - 1U))) ? '1' : '0', stream);
    }
}

static void sm_signals(FILE *stream, uint8_t index, const pio_sm_snapshot_t *value,
                       const pio_sm_snapshot_t *previous)
{
    if (value == NULL) {
        (void)fprintf(stream, "$scope module sm%u $end\n", index);
    }
#define SIGNAL(field, width)                                                                       \
    do {                                                                                           \
        if (value == NULL) {                                                                       \
            (void)fprintf(stream, "$var wire %u s%u" #field " " #field " $end\n",                  \
                          (unsigned)(width), index);                                               \
        } else if (previous == NULL || previous->field != value->field) {                          \
            write_bits(stream, (uint32_t)value->field, width);                                     \
            (void)fprintf(stream, " s%u" #field "\n", index);                                      \
        }                                                                                          \
    } while (0)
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
    if (value == NULL) {
        (void)fputs("$upscope $end\n", stream);
    }
}

bool pio_vcd_begin(pio_vcd_t *writer, FILE *stream, uint64_t hz, uint64_t pin_mask, uint8_t sm_mask)
{
    if (writer == NULL || stream == NULL || hz == 0U || hz > UINT32_MAX ||
        sm_mask >= (1U << PIO_SIM_NUM_SM)) {
        return false;
    }
    *writer = (pio_vcd_t){.stream = stream, .hz = hz, .pin_mask = pin_mask, .sm_mask = sm_mask};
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
            sm_signals(stream, sm, NULL, NULL);
        }
    }
    (void)fputs("$upscope $end\n$enddefinitions $end\n", stream);
    writer->failed = ferror(stream) != 0;
    return !writer->failed;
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
    const pio_sim_snapshot_t *prev = &writer->previous;
    if (sample == NULL || (writer->started && sample->cycle <= prev->cycle) ||
        !time_ps(sample->cycle, writer->hz, &ps)) {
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
            sm_signals(stream, sm, &sample->sm[sm], writer->started ? &prev->sm[sm] : NULL);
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
