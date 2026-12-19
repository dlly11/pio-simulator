/* SPDX-License-Identifier: MIT */
#ifndef TEST_PIO_DMA_FIXTURE_H
#define TEST_PIO_DMA_FIXTURE_H

#include "pio_chip.h"
#include "pio_gpio.h"
#include "unity.h"

extern pio_sim_t pio;
extern pio_dma_t dma;
void load_echo_prog(void);
void tick_all(int n);
void configure_echo_pair(uint32_t *in, uint32_t *out, uint32_t n);

#endif
