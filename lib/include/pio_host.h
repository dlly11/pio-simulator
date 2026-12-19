/* SPDX-License-Identifier: MIT */
/** @file
 * Schedule firmware interactions before specific system clocks.
 */
#ifndef PIO_HOST_H
#define PIO_HOST_H

#include "pio_observe.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Operation performed at a clock boundary. */
typedef enum {
    PIO_HOST_TX,        /**< Write one word to the TX FIFO. */
    PIO_HOST_RX,        /**< Read and optionally save one word from the RX FIFO. */
    PIO_HOST_EXPECT_RX, /**< Read and compare one word from the RX FIFO. */
    PIO_HOST_IRQ,       /**< Force or clear one PIO IRQ flag. */
    PIO_HOST_ENABLE     /**< Change the enable bit of one state machine. */
} pio_host_op_t;

/** Scheduled action. Ties run in array order before the clock's pin events. */
typedef struct {
    uint64_t cycle;     /**< Absolute, zero-based local tick. */
    pio_host_op_t op;   /**< Operation. */
    uint8_t index;      /**< SM index, or IRQ flag number for PIO_HOST_IRQ. */
    uint32_t value;     /**< TX or expected RX word, or 0/1 for IRQ and ENABLE. */
    uint32_t *readback; /**< Optional destination for either RX operation. */
} pio_host_action_t;

/** A failed action stops the schedule before the tick. Earlier actions stand. */
typedef enum {
    PIO_HOST_OK,         /**< All due actions succeeded. */
    PIO_HOST_INVALID,    /**< Invalid argument or attempt to apply mid-tick. */
    PIO_HOST_MISSED,     /**< An action was skipped by another clock driver. */
    PIO_HOST_TX_FULL,    /**< The write failed. */
    PIO_HOST_RX_EMPTY,   /**< The read failed. */
    PIO_HOST_RX_MISMATCH /**< The consumed word did not match. */
} pio_host_status_t;

/** Caller-owned schedule. Keep the block, array and read destinations alive. */
typedef struct {
    pio_sim_t *block;                 /**< Borrowed block. */
    const pio_host_action_t *actions; /**< Immutable ordered actions. */
    size_t count;                     /**< Length of the array. */
    size_t next;                      /**< Next action, or index of the first failure. */
    uint32_t last_read;               /**< Most recent successful read, including mismatches. */
    pio_host_status_t status;         /**< First action failure, retained until reinitialisation. */
} pio_host_schedule_t;

/** Validate the entire list before replacing a schedule. No time elapses. */
bool pio_host_schedule_init(pio_host_schedule_t *schedule, pio_sim_t *block,
                            const pio_host_action_t *actions, size_t count);
/** Apply due actions once. Use before a group or chip tick for each participating block. */
pio_host_status_t pio_host_apply(pio_host_schedule_t *schedule);
/** Apply due actions then advance one standalone clock, optionally recording it. */
pio_host_status_t pio_host_tick(pio_host_schedule_t *schedule, pio_block_tick_t *tick);

#ifdef __cplusplus
}
#endif
#endif /* PIO_HOST_H */
