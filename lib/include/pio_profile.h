/* SPDX-License-Identifier: MIT */
/** @file
 * Per-machine execution and FIFO occupancy profiles.
 */
#ifndef PIO_PROFILE_H
#define PIO_PROFILE_H

#include "pio_observe.h"
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Statistics for one contiguous interval with a fixed FIFO layout. */
typedef struct {
    uint8_t sm;                                 /**< Machine being measured. */
    uint8_t tx_capacity;                        /**< TX capacity during the interval. */
    uint8_t rx_capacity;                        /**< RX capacity during the interval. */
    uint64_t samples;                           /**< Total clocks. */
    uint64_t last_cycle;                        /**< Most recent local cycle. */
    uint64_t disabled;                          /**< Disabled idle clocks. */
    uint64_t divider_wait;                      /**< Enabled idle clocks. */
    uint64_t delay;                             /**< Delay clocks. */
    uint64_t stalled;                           /**< Stalled attempts. */
    uint64_t committed;                         /**< Completed instructions. */
    uint64_t stall_attempts[PIO_STALL_IRQ + 1]; /**< Attempts by reason. */
    uint64_t
        waiting_clocks[PIO_STALL_IRQ + 1];   /**< Stall clocks including enabled divider waits. */
    uint64_t pc_commits[PIO_SIM_INSN_COUNT]; /**< Fetched commits by address. */
    uint64_t pc_stalls[PIO_SIM_INSN_COUNT];  /**< Fetched stalls by address. */
    uint64_t exec_commits;                   /**< Committed MOV or OUT EXEC words. */
    uint64_t host_commits;                   /**< Committed clocked host retries. */
    uint64_t tx_level[PIO_SIM_FIFO_MAX + 1]; /**< End-of-clock TX depth histogram. */
    uint64_t rx_level[PIO_SIM_FIFO_MAX + 1]; /**< End-of-clock RX depth histogram. */
} pio_profile_t;

/** Start or reset a profile. */
bool pio_profile_init(pio_profile_t *profile, uint8_t sm);
/** Add a completed clock from one block. Reject invalid values, skipped
 * or repeated cycles and layout changes without modifying the profile. */
bool pio_profile_add(pio_profile_t *profile, const pio_block_tick_t *tick);
/** Write a deterministic sm,metric,index,value table. Caller flushes and closes. */
bool pio_profile_write_csv(const pio_profile_t *profile, FILE *stream);

#ifdef __cplusplus
}
#endif
#endif /* PIO_PROFILE_H */
