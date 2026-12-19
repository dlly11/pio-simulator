/* SPDX-License-Identifier: MIT */
#ifndef PIO_CLK_INTERNAL_H
#define PIO_CLK_INTERNAL_H

#include "pio_clk.h"

/* Exact system frequency in Hz. Invalid trees produce 0/1. */
typedef struct {
    uint64_t num;
    uint64_t den;
} pio_clk_ratio_t;

pio_clk_ratio_t pio_clk_sys_ratio(const pio_clk_tree_t *t);

/* Round once to the nearest picosecond. A trace cannot represent overflow. */
bool pio_clk_time_ps(uint64_t ticks, pio_clk_ratio_t rate, uint64_t *result);

/* Nearest elapsed clock at an integer sample rate. */
uint64_t pio_clk_ps_to_ticks(uint64_t ps, uint32_t hz);

#endif
