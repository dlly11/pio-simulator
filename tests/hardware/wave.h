/* SPDX-License-Identifier: MIT */
#ifndef PIO_TEST_WAVE_H
#define PIO_TEST_WAVE_H

#include <stdint.h>

enum { TRACE_PIN = 2, TRACE_WORDS = 4, TRACE_SAMPLES = TRACE_WORDS * 32 };

static inline unsigned trace_bit(const uint32_t *words, unsigned cycle)
{
    return (words[cycle / 32U] >> (31U - (cycle % 32U))) & 1U;
}
#endif
