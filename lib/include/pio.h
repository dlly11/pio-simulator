/* SPDX-License-Identifier: MIT */
/** @file
 * Public API for the simulator, assembler, hardware models and debug tools.
 * Keep initialised instances at stable addresses. Each instance is independent.
 * Synchronise access to any shared instances, pads or buffers in the caller.
 */
#ifndef PIO_H
#define PIO_H

#include "pio_sim.h"

#include "pio_asm.h"
#include "pio_chip.h"
#include "pio_clk.h"
#include "pio_debug.h"
#include "pio_dma.h"
#include "pio_encode.h"
#include "pio_gpio.h"
#include "pio_host.h"
#include "pio_logic.h"
#include "pio_observe.h"
#include "pio_profile.h"
#include "pio_protocol.h"
#include "pio_source.h"
#include "pio_vcd.h"

#endif /* PIO_H */
