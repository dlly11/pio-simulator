/* SPDX-License-Identifier: MIT */
/** @file
 * Stream cycle traces to a Value Change Dump (VCD) file for waveform viewers.
 */
#ifndef PIO_VCD_H
#define PIO_VCD_H

#include "pio_clk.h"
#include "pio_debug.h"

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Caller-owned VCD writer. Keep the stream open until pio_vcd_end returns. */
typedef struct {
    FILE *stream;                /**< Output opened by the caller. */
    uint64_t hz;                 /**< Frequency numerator in Hz. */
    uint64_t pin_mask;           /**< Selected physical pads. */
    uint8_t sm_mask;             /**< Selected machines. */
    bool started;                /**< Initial sample written. */
    bool failed;                 /**< An earlier write failed. */
    pio_sim_snapshot_t previous; /**< Last sample for change detection. */
    uint64_t hz_den;             /**< Frequency denominator, one for integer Hz. */
} pio_vcd_t;

/** Write signal declarations for an integer clock rate of 1..UINT32_MAX Hz.
 * The time unit is one picosecond. */
bool pio_vcd_begin(pio_vcd_t *writer, FILE *stream, uint64_t hz, uint64_t pin_mask,
                   uint8_t sm_mask);
/** Write signal declarations using the exact rate of a valid clock tree.
 * The writer captures the rate here. Each absolute timestamp is rounded to
 * the nearest picosecond, even when the frequency is a fraction of a hertz. */
bool pio_vcd_begin_clock(pio_vcd_t *writer, FILE *stream, const pio_clk_tree_t *clock,
                         uint64_t pin_mask, uint8_t sm_mask);
/** Write one sample at its absolute cycle. Cycles must strictly increase. */
bool pio_vcd_write(pio_vcd_t *writer, const pio_sim_snapshot_t *sample);
/** Pass this callback and a pio_vcd_t to pio_sim_set_cycle_trace. */
void pio_vcd_trace(const pio_sim_snapshot_t *sample, void *ctx);
/** Flush the writer and report errors. The caller closes the stream. */
bool pio_vcd_end(pio_vcd_t *writer);

#ifdef __cplusplus
}
#endif

#endif
