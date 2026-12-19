/* SPDX-License-Identifier: MIT */
#include "pio_logic.h"
#include "pio_wire_internal.h"

static bool valid_pins(uint64_t pins) { return pins != 0U && (pins >> PIO_SIM_NUM_PINS) == 0U; }

static bool valid_trace(pio_wire_trace_t trace)
{
    return wire_check_trace(trace).status == PIO_WIRE_OK && trace.samples[0].tick == 0U;
}

pio_wire_result_t pio_logic_replay(pio_wire_trace_t trace, uint64_t inputs,
                                   pio_wire_buffer_t output)
{
    if (!valid_pins(inputs) || !valid_trace(trace) ||
        (output.events == NULL && output.capacity != 0U)) {
        return wire_status(PIO_WIRE_INVALID);
    }
    const pio_wire_sample_t *s = trace.samples;
    if (s[trace.count - 1U].tick > UINT64_MAX - output.start) {
        return wire_status(PIO_WIRE_RANGE);
    }
    size_t count = 0;
    uint64_t last = output.start;
    for (size_t i = 1; i < trace.count; i++) {
        uint64_t changed = inputs & (s[i].pins ^ s[i - 1U].pins);
        while (changed != 0U) {
            if (count == SIZE_MAX / sizeof *output.events) {
                return wire_status(PIO_WIRE_RANGE);
            }
            count++;
            changed &= changed - 1U;
            last = output.start + (s[i].tick - 1U);
        }
    }
    pio_wire_result_t result = wire_success(count, last);
    if (output.events == NULL) {
        return result;
    }
    if (count > output.capacity) {
        result.status = PIO_WIRE_NO_SPACE;
        return result;
    }
    size_t pos = 0;
    for (size_t i = 1; i < trace.count; i++) {
        uint64_t changed = inputs & (s[i].pins ^ s[i - 1U].pins);
        for (uint8_t pin = 0; changed != 0U; pin++, changed >>= 1U) {
            if ((changed & 1U) != 0U) {
                pio_drive_t level = wire_level(s[i].pins, pin) ? PIO_DRIVE_HIGH : PIO_DRIVE_LOW;
                output.events[pos++] =
                    (pio_stimulus_t){output.start + (s[i].tick - 1U), pin, level};
            }
        }
    }
    return result;
}

static pio_logic_result_t invalid(void)
{
    return (pio_logic_result_t){.status = PIO_LOGIC_INVALID, .pin = UINT8_MAX};
}

static size_t next_edge(pio_wire_trace_t ref, size_t index, uint8_t pin)
{
    for (size_t i = index + 1U; i < ref.count; i++) {
        if (wire_level(ref.samples[i].pins ^ ref.samples[index].pins, pin)) {
            return i;
        }
    }
    return ref.count;
}

bool pio_logic_compare_begin(pio_logic_comparator_t *compare, pio_wire_trace_t reference,
                             uint64_t pins, uint64_t tolerance)
{
    if (compare == NULL || !valid_pins(pins) || !valid_trace(reference)) {
        return false;
    }
    *compare = (pio_logic_comparator_t){.reference = reference,
                                        .pins = pins,
                                        .tolerance = tolerance,
                                        .result = {.status = PIO_LOGIC_MATCH, .pin = UINT8_MAX}};
    for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
        if (wire_level(pins, pin)) {
            compare->next[pin] = next_edge(reference, 0, pin);
        }
    }
    return true;
}

static uint64_t distance(uint64_t a, uint64_t b) { return a >= b ? a - b : b - a; }

static pio_logic_status_t check_pin(pio_logic_comparator_t *c, pio_wire_sample_t actual,
                                    uint8_t pin, pio_wire_sample_t *expected)
{
    pio_wire_trace_t ref = c->reference;
    if (!c->started) {
        *expected = ref.samples[0];
        return wire_level(actual.pins ^ expected->pins, pin) ? PIO_LOGIC_INITIAL : PIO_LOGIC_MATCH;
    }
    bool changed = wire_level(actual.pins ^ c->last.pins, pin);
    size_t i = c->next[pin];
    if (i == ref.count) {
        *expected = ref.samples[ref.count - 1U];
        return changed ? PIO_LOGIC_EXTRA : PIO_LOGIC_MATCH;
    }
    *expected = ref.samples[i];
    if (actual.tick > expected->tick && actual.tick - expected->tick > c->tolerance) {
        /* A sparse trace may skip the whole deadline. Classify a late
         * edge on the first failing tick exactly as a dense trace would. */
        return changed && actual.tick - expected->tick - 1U == c->tolerance ? PIO_LOGIC_TIMING
                                                                            : PIO_LOGIC_MISSING;
    }
    if (changed) {
        if (distance(actual.tick, expected->tick) > c->tolerance) {
            return PIO_LOGIC_TIMING;
        }
        c->next[pin] = next_edge(ref, i, pin);
    }
    return PIO_LOGIC_MATCH;
}

pio_logic_result_t pio_logic_compare_sample(pio_logic_comparator_t *c, pio_wire_sample_t sample)
{
    if (c == NULL || c->reference.count == 0U) {
        return invalid();
    }
    if (c->result.status != PIO_LOGIC_MATCH) {
        return c->result;
    }
    if (c->started ? sample.tick <= c->last.tick : sample.tick != 0U) {
        c->result = invalid();
        return c->result;
    }
    uint64_t end = c->reference.samples[c->reference.count - 1U].tick;
    uint64_t observed = sample.tick;
    if (sample.tick > end) {
        /* A sparse sample after the measured interval closes the previous
         * level. Its own transition is outside the comparison window. */
        sample.pins = c->last.pins;
        sample.tick = end;
    }
    for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
        if (!wire_level(c->pins, pin)) {
            continue;
        }
        pio_wire_sample_t expected;
        pio_logic_status_t status = check_pin(c, sample, pin, &expected);
        if (status == PIO_LOGIC_MATCH) {
            continue;
        }
        /* A missing edge has a known deadline strictly inside the observed
         * interval. Compare all selected pins before choosing the first error. */
        uint64_t tick =
            status == PIO_LOGIC_MISSING ? expected.tick + c->tolerance + 1U : sample.tick;
        if (c->result.status == PIO_LOGIC_MATCH || tick < c->result.actual_tick) {
            uint64_t levels = status == PIO_LOGIC_MISSING ? c->last.pins : sample.pins;
            c->result = (pio_logic_result_t){status,
                                             pin,
                                             expected.tick,
                                             tick,
                                             wire_level(expected.pins, pin),
                                             wire_level(levels, pin)};
        }
    }
    c->started = true;
    c->last = sample;
    c->last.tick = observed;
    return c->result;
}

pio_logic_result_t pio_logic_compare_end(pio_logic_comparator_t *c)
{
    if (c == NULL || c->reference.count == 0U) {
        return invalid();
    }
    if (c->result.status != PIO_LOGIC_MATCH) {
        return c->result;
    }
    pio_wire_trace_t ref = c->reference;
    uint64_t end = ref.samples[ref.count - 1U].tick;
    if (!c->started || c->last.tick < end) {
        c->result = (pio_logic_result_t){.status = PIO_LOGIC_TRUNCATED,
                                         .pin = UINT8_MAX,
                                         .expected_tick = end,
                                         .actual_tick = c->last.tick};
        return c->result;
    }
    for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
        if (wire_level(c->pins, pin) && c->next[pin] < ref.count) {
            pio_wire_sample_t e = ref.samples[c->next[pin]];
            if (c->result.status == PIO_LOGIC_MATCH || e.tick < c->result.expected_tick) {
                c->result = (pio_logic_result_t){PIO_LOGIC_MISSING,
                                                 pin,
                                                 e.tick,
                                                 end,
                                                 wire_level(e.pins, pin),
                                                 wire_level(c->last.pins, pin)};
            }
        }
    }
    return c->result;
}

pio_logic_result_t pio_logic_compare(pio_wire_trace_t reference, pio_wire_trace_t simulated,
                                     uint64_t pins, uint64_t tolerance)
{
    pio_logic_comparator_t c;
    if (!valid_trace(simulated) || !pio_logic_compare_begin(&c, reference, pins, tolerance)) {
        return invalid();
    }
    for (size_t i = 0; i < simulated.count; i++) {
        pio_logic_result_t result = pio_logic_compare_sample(&c, simulated.samples[i]);
        if (result.status != PIO_LOGIC_MATCH) {
            return result;
        }
    }
    return pio_logic_compare_end(&c);
}
