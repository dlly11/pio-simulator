/* SPDX-License-Identifier: MIT */
/** @file
 * Stream cycle traces to a Value Change Dump (VCD) file for waveform viewers.
 */
#ifndef PIO_VCD_H
#define PIO_VCD_H

#include "pio_clk.h"
#include "pio_observe.h"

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

/** Rolling history. Keep the buffer and, once triggered, the writer alive. */
typedef struct {
    pio_sim_snapshot_t *buffer; /**< Borrowed array for pre-trigger clocks. */
    size_t capacity;            /**< Maximum number of previous samples. */
    size_t count;               /**< How many samples have been retained. */
    size_t next;                /**< Next insertion position. */
    pio_vcd_t *writer;          /**< Non-null after triggering. */
} pio_vcd_history_t;

/** Arm or rearm with caller-owned storage. Zero history is allowed. */
bool pio_vcd_history_init(pio_vcd_history_t *history, pio_sim_snapshot_t *buffer, size_t capacity);
/** Before triggering, retain the most recent samples. After triggering,
 * stream subsequent samples until the caller ends the writer. */
bool pio_vcd_history_push(pio_vcd_history_t *history, const pio_sim_snapshot_t *sample);
/** Flush the rolling window to a freshly begun writer and include the
 * triggering sample. Call instead of push on this clock. */
bool pio_vcd_history_trigger(pio_vcd_history_t *history, pio_vcd_t *writer,
                             const pio_sim_snapshot_t *sample);

/** Signals to include in a whole-chip trace. */
typedef struct {
    uint64_t pins;                     /**< Absolute GPIO mask. */
    uint8_t machines[PIO_SIM_NUM_PIO]; /**< SM masks by hardware block. */
    uint32_t channels;                 /**< DMA channel mask. */
} pio_chip_vcd_selection_t;

/** Caller-owned stream state for a whole-chip recording. */
typedef struct {
    FILE *stream;                        /**< Output opened by caller. */
    const pio_chip_recorder_t *recorder; /**< Borrowed recorder. */
    pio_chip_vcd_selection_t selection;  /**< Signal masks. */
    pio_chip_frame_t previous;           /**< Previous frame for change detection. */
    uint64_t hz;                         /**< Clock numerator. */
    uint64_t hz_den;                     /**< Clock denominator. */
    bool failed;                         /**< An earlier write failed. */
} pio_chip_vcd_t;

/** Begin at recorder frame zero. A NULL selection includes every signal. */
bool pio_chip_vcd_begin(pio_chip_vcd_t *writer, FILE *stream, const pio_chip_recorder_t *rec,
                        const pio_chip_vcd_selection_t *selection);
/** Write the next consecutive frame. Clock rate must stay constant. */
bool pio_chip_vcd_write(pio_chip_vcd_t *writer);
/** Flush and detach. The caller owns the stream. */
bool pio_chip_vcd_end(pio_chip_vcd_t *writer);

#ifdef __cplusplus
}
#endif

#endif
