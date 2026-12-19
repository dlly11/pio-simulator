/* SPDX-License-Identifier: MIT */
#ifndef PIO_TEST_TRACE_H
#define PIO_TEST_TRACE_H

#include "pio.h"

#include <stdlib.h>

void compare_execution(void);
void compare_dma(void);
void compare_breakpoints(void);

/* Stable values only. Addresses and compiler-inserted padding can differ. */
void observe(const char *name, const uint64_t *fields, size_t count);
void observe_block(const pio_sim_t *pio, uint8_t first, uint8_t count);
void observe_chip(const pio_chip_t *chip);
void checkpoint(const char *name, unsigned index, unsigned tick);

#define OBSERVE(name, ...)                                                                         \
    do {                                                                                           \
        const uint64_t fields[] = {__VA_ARGS__};                                                   \
        observe(name, fields, sizeof(fields) / sizeof(fields[0]));                                 \
    } while (0)

extern uint32_t seed;

static inline uint32_t next_word(void)
{
    seed ^= seed << 13U;
    seed ^= seed >> 17U;
    seed ^= seed << 5U;
    return seed;
}

static inline uint8_t choose(unsigned count) { return (uint8_t)(next_word() % count); }

#endif
