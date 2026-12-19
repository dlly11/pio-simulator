/* SPDX-License-Identifier: MIT */
/** @file
 * Import logic analyser CSVs, replay GPIO inputs and compare output edges.
 */
#ifndef PIO_LOGIC_H
#define PIO_LOGIC_H

#include "pio_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Parsed capture metadata and import diagnostics. */
typedef struct {
    pio_wire_status_t status; /**< OK, NO_SPACE, INVALID or RANGE. */
    size_t row;               /**< Physical input row on failure, zero otherwise. */
    size_t count;             /**< Required sample slots on success or NO_SPACE. */
    uint64_t pins;            /**< Pins present in the header. */
    uint64_t last_tick;       /**< Final elapsed clock in the capture. */
} pio_logic_csv_t;

/** Parse cycle,gpio0,... or Time [s],Channel 0,... text. The first
 * timestamp is the origin. Decimal times use integer Hz, rounded to the
 * nearest clock. A NULL destination of capacity zero measures the trace.
 * On failure the destination is untouched. */
pio_logic_csv_t pio_logic_import_csv(const char *text, uint32_t hz, pio_wire_sample_t *samples,
                                     size_t capacity);

/** Convert transitions to stimulus cycles so an edge at elapsed tick t
 * is visible after t clocks. Drive the first sample on the selected pins
 * and call pio_sim_sync_settle before running. The trace must start at zero. */
pio_wire_result_t pio_logic_replay(pio_wire_trace_t trace, uint64_t inputs,
                                   pio_wire_buffer_t output);

/** Result of a comparison, ordered by clock and then pin. */
typedef enum {
    PIO_LOGIC_MATCH,    /**< All observations so far agree. */
    PIO_LOGIC_INVALID,  /**< Invalid trace or arguments. */
    PIO_LOGIC_INITIAL,  /**< Initial level differs. */
    PIO_LOGIC_TIMING,   /**< Edge outside the tolerance. */
    PIO_LOGIC_MISSING,  /**< Expected edge absent. */
    PIO_LOGIC_EXTRA,    /**< Unexpected edge. */
    PIO_LOGIC_TRUNCATED /**< Observation ends before the capture. */
} pio_logic_status_t;

/** First discrepancy between measured and simulated levels. */
typedef struct {
    pio_logic_status_t status; /**< Result. */
    uint8_t pin;               /**< Absolute GPIO or UINT8_MAX for a trace error. */
    uint64_t expected_tick;    /**< Measured edge tick, or end of the reference. */
    uint64_t actual_tick;      /**< Simulated edge or detection tick. */
    bool expected_high;        /**< Expected level. */
    bool actual_high;          /**< Simulated level. */
} pio_logic_result_t;

/** Online comparison uses bounded state, independent of simulation length. */
typedef struct {
    pio_wire_trace_t reference;    /**< Borrowed, immutable capture. */
    uint64_t pins;                 /**< GPIOs to compare. */
    uint64_t tolerance;            /**< Maximum absolute edge displacement in clocks. */
    size_t next[PIO_SIM_NUM_PINS]; /**< Next measured edge per GPIO. */
    pio_wire_sample_t last;        /**< Last simulated observation. */
    bool started;                  /**< Received an initial sample. */
    pio_logic_result_t result;     /**< First failure, retained across calls. */
} pio_logic_comparator_t;

/** Begin comparing against a capture starting at tick zero. */
bool pio_logic_compare_begin(pio_logic_comparator_t *compare, pio_wire_trace_t reference,
                             uint64_t pins, uint64_t tolerance);
/** Submit the initial state and every tick or every change. Edges are paired
 * in order per pin. Samples beyond the measured interval are ignored. */
pio_logic_result_t pio_logic_compare_sample(pio_logic_comparator_t *compare,
                                            pio_wire_sample_t sample);
/** Check coverage of the final sample and any missing edges. */
pio_logic_result_t pio_logic_compare_end(pio_logic_comparator_t *compare);
/** Compare two traces using the same rules as the online API. */
pio_logic_result_t pio_logic_compare(pio_wire_trace_t reference, pio_wire_trace_t simulated,
                                     uint64_t pins, uint64_t tolerance);

#ifdef __cplusplus
}
#endif
#endif /* PIO_LOGIC_H */
