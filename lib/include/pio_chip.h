/* SPDX-License-Identifier: MIT */
/** @file
 * All PIO blocks, shared GPIO, DMA and the system clock.
 * Each chip tick advances the PIO group before scheduling one DMA transfer.
 */
#ifndef PIO_CHIP_H
#define PIO_CHIP_H

#include <stdint.h>

#include "pio_clk.h"
#include "pio_dma.h"
#include "pio_sim.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Whole-chip composition: all PIO blocks + shared pads + DMA + clock tree. */
typedef struct {
    pio_sim_t blocks[PIO_SIM_NUM_PIO]; /**< the device's PIO blocks (2 RP2040, 3 RP2350) */
    pio_sim_group_t grp;               /**< shared pads + lockstep ticking */
    pio_dma_t dma;                     /**< DMA controller attached to all blocks */
    pio_clk_tree_t clk;                /**< clk_sys clock tree */
} pio_chip_t;

/** Initialise every block, share one pad set across them (owner slot n =
 * FUNC_PIOn), attach the DMA controller to all blocks, and load the default
 * clock tree (125/150 MHz).
 *
 * DMA slot n always refers to blocks[n]. Moving a block out of the chip's
 * group pauses channels using its FIFOs or DREQs until the block rejoins
 * or the channels are aborted. Other channels continue normally. */
void pio_chip_init(pio_chip_t *c);

/** One clk_sys cycle for the whole chip: PIO group tick, then one DMA bus
 * cycle. */
void pio_chip_tick(pio_chip_t *c);

/** Run `n` chip ticks. */
void pio_chip_run(pio_chip_t *c, uint64_t n);

/** Return the selected block or NULL for an invalid chip or block index. */
pio_sim_t *pio_chip_pio(pio_chip_t *c, uint8_t index);

/** Convert ticks to nanoseconds, rounded to nearest. */
uint64_t pio_chip_ticks_to_ns(const pio_chip_t *c, uint64_t ticks);
/** As pio_chip_ticks_to_ns, but to microseconds. */
uint64_t pio_chip_ticks_to_us(const pio_chip_t *c, uint64_t ticks);
/** Chip cycles that cover `ns` nanoseconds (rounded up). */
uint64_t pio_chip_ns_to_ticks(const pio_chip_t *c, uint64_t ns);
/** Chip cycles that cover `us` microseconds (rounded up). */
uint64_t pio_chip_us_to_ticks(const pio_chip_t *c, uint64_t us);

#ifdef __cplusplus
}
#endif

#endif /* PIO_CHIP_H */
