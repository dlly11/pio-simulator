/* SPDX-License-Identifier: MIT */
#ifndef PIO_TEST_WAVE_H
#define PIO_TEST_WAVE_H

#include <stdbool.h>
#include <stdint.h>

enum { TRACE_PIN = 2, TRACE_WORDS = 4, TRACE_SAMPLES = TRACE_WORDS * 32, STALL_SAMPLES = 5 };

typedef enum {
    TRACE_SYNC,
    TRACE_BYPASS,
    TRACE_FRACTIONAL,
    TRACE_RISING,
    TRACE_FALLING,
    TRACE_MODES
} trace_mode_t;

#define TRACE_HEADER "mode,sample,level"
static const char *const trace_names[] = {"sync", "bypass", "fractional", "rx-rise", "rx-fall"};

static inline unsigned trace_length(trace_mode_t mode)
{
    return mode >= TRACE_RISING ? STALL_SAMPLES : TRACE_SAMPLES;
}

static inline void unpack_samples(uint8_t *samples, const uint32_t *words)
{
    for (unsigned i = 0; i < TRACE_SAMPLES; i++) {
        samples[i] = (uint8_t)((words[i / 32U] >> (31U - (i % 32U))) & 1U);
    }
}
#endif
