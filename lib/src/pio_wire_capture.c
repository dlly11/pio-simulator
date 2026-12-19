/* SPDX-License-Identifier: MIT */
#include "pio_protocol.h"

bool pio_wire_capture_begin(pio_wire_capture_t *capture, const pio_sim_t *block,
                            pio_wire_sample_t *samples, size_t capacity, uint64_t mask)
{
    if (capture == NULL || block == NULL || samples == NULL || capacity == 0U ||
        capacity > SIZE_MAX / sizeof *samples || mask == 0U) {
        return false;
    }
    *capture = (pio_wire_capture_t){.samples = samples, .capacity = capacity, .mask = mask};
    pio_sim_snapshot_t initial;
    pio_sim_capture(block, &initial);
    pio_wire_capture_sample(&initial, capture);
    return true;
}

void pio_wire_capture_sample(const pio_sim_snapshot_t *sample, void *ctx)
{
    pio_wire_capture_t *capture = ctx;
    if (capture == NULL || capture->failed) {
        return;
    }
    size_t n = capture->count;
    pio_wire_sample_t *samples = capture->samples;
    if (sample == NULL || (n != 0U && sample->cycle <= samples[n - 1U].tick)) {
        capture->failed = true;
        return;
    }
    /* The previous endpoint is redundant if it was not an edge. */
    if (n >= 2U && samples[n - 1U].pins == samples[n - 2U].pins) {
        n--;
    }
    if (n == capture->capacity) {
        capture->failed = true;
        return;
    }
    samples[n] = (pio_wire_sample_t){sample->cycle, sample->pins & capture->mask};
    capture->count = n + 1U;
}

pio_wire_trace_t pio_wire_capture_trace(const pio_wire_capture_t *capture)
{
    if (capture == NULL || capture->failed) {
        return (pio_wire_trace_t){0};
    }
    return (pio_wire_trace_t){capture->samples, capture->count};
}
