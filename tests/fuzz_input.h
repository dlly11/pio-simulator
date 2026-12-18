/* SPDX-License-Identifier: MIT */
#ifndef PIO_FUZZ_INPUT_H
#define PIO_FUZZ_INPUT_H

#include <stddef.h>
#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Consume little-endian fields. Missing bytes read as zero. */
typedef struct {
    const uint8_t *p;
    size_t n;
    size_t i;
} fdp_t;

static inline uint8_t rd8(fdp_t *f) { return (f->i < f->n) ? f->p[f->i++] : 0U; }

static inline uint16_t rd16(fdp_t *f)
{
    uint16_t lo = rd8(f);
    uint16_t hi = rd8(f);
    return (uint16_t)(lo | (uint16_t)(hi << 8U));
}

static inline uint32_t rd32(fdp_t *f)
{
    uint32_t lo = rd16(f);
    uint32_t hi = rd16(f);
    return lo | (hi << 16U);
}

#endif
