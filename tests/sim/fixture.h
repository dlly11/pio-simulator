/* SPDX-License-Identifier: MIT */
#ifndef TEST_PIO_SIM_FIXTURE_H
#define TEST_PIO_SIM_FIXTURE_H

#include "pio_sim.h"
#include "unity.h"

extern pio_sim_t pio;
extern pio_sm_config cfg;
void load_prog(const uint16_t *prog, uint8_t n);

#endif
