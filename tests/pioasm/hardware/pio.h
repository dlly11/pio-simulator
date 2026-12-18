/* SPDX-License-Identifier: MIT */
/* Minimal SDK declarations used by pioasm's generated config.pio.h. */
#pragma once
#include "pio_sim.h"

typedef unsigned int uint;
struct pio_program {
    const uint16_t *instructions;
    uint8_t length;
    int8_t origin;
    uint8_t pio_version;
    uint8_t used_gpio_ranges;
};

#define STATUS_TX_LESSTHAN PIO_STATUS_TX_LEVEL
#if !PIO_SIM_HAS_IN_PIN_COUNT
#define sm_config_set_in_pin_count(c, count) ((void)0)
#endif
