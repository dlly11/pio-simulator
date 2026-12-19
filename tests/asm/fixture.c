/* SPDX-License-Identifier: MIT */
#include "fixture.h"

pio_sim_t pio;

void setUp(void) { pio_sim_init(&pio); }
void tearDown(void) { (void)0; }
