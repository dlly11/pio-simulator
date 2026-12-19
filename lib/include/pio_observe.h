/* SPDX-License-Identifier: MIT */
/** @file
 * Clock actions, GPIO contention and whole-chip DMA observations.
 */
#ifndef PIO_OBSERVE_H
#define PIO_OBSERVE_H

#include "pio_debug.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Source of the word attempted during a system clock. */
typedef enum {
    PIO_ORIGIN_NONE,  /**< Idle or delay. */
    PIO_ORIGIN_FETCH, /**< Instruction memory. */
    PIO_ORIGIN_EXEC,  /**< MOV or OUT EXEC. */
    PIO_ORIGIN_HOST   /**< Clocked retry of a forced word. */
} pio_origin_t;

/** Action taken before any instruction, device or cycle hooks run. */
typedef struct {
    bool enabled;        /**< Enable bit at entry. */
    pio_step_t step;     /**< Action taken on this clock. */
    pio_stall_t stall;   /**< Pending reason, retained across divider waits. */
    pio_origin_t origin; /**< Source for a commit or stall. */
    uint8_t pc;          /**< Attempted PC or zero for idle or delay. */
    uint16_t word;       /**< Attempted word or zero for idle or delay. */
} pio_sm_action_t;

/** GPIO diagnostics after simultaneous writes and before callbacks. */
typedef struct {
    uint64_t pins;      /**< Conflicting absolute GPIOs on these pads, including other blocks. */
    uint64_t external;  /**< Subset with opposing chip and external drivers. */
    uint64_t chip_high; /**< Conflicting pins driven high by the resolved chip output. */
    uint64_t low[PIO_SIM_NUM_SM];  /**< Low output writes from each local SM. */
    uint64_t high[PIO_SIM_NUM_SM]; /**< High output writes from each local SM. */
} pio_gpio_conflicts_t;

/** Observation of one system clock. Final levels include callbacks and chip DMA. */
typedef struct {
    pio_sm_action_t action[PIO_SIM_NUM_SM]; /**< Clocked actions. */
    pio_sim_snapshot_t end;                 /**< State on return. */
    uint8_t tx_capacity[PIO_SIM_NUM_SM];    /**< Final TX FIFO capacities. */
    uint8_t rx_capacity[PIO_SIM_NUM_SM];    /**< Final RX FIFO capacities. */
    pio_gpio_conflicts_t conflicts;         /**< Optional diagnostics available to the caller. */
} pio_block_tick_t;

/** One conflicting GPIO. Combine per-block writer masks for shared pads. */
typedef struct {
    uint64_t cycle; /**< Local elapsed clock at the end of the tick. */
    uint8_t pin;    /**< Absolute GPIO. */
    uint8_t low;    /**< Local SMs writing low this clock, one bit per SM. */
    uint8_t high;   /**< Local SMs writing high this clock, one bit per SM. */
    bool external;  /**< An external driver opposes the chip output. */
    bool chip_high; /**< Resolved drive after priority and overrides. */
} pio_gpio_conflict_t;

/** Look up a conflict without changing pin resolution. A latched level can
 * conflict with an external driver even if no SM wrote on this clock. */
bool pio_gpio_conflict(const pio_block_tick_t *tick, uint8_t pin, pio_gpio_conflict_t *out);
/** Advance one standalone clock. Invalid pointers leave time unchanged. */
bool pio_sim_tick_capture(pio_sim_t *pio, pio_block_tick_t *out);
/** Advance one group clock. Supply space for at least group->count records in group order. */
bool pio_sim_group_tick_capture(pio_sim_group_t *group, pio_block_tick_t *out, size_t count);

/** Test one standalone breakpoint at a clock boundary without advancing.
 * Supply the initial pin mask for PIN_CHANGE and the current tick for
 * EXECUTE and COMMIT. Pass NULL for the tick at the start of a run. */
bool pio_sim_breakpoint_matches(const pio_sim_t *pio, const pio_breakpoint_t *point,
                                uint64_t initial_pins, const pio_block_tick_t *tick);

/** DMA eligibility after pacing timers advance. */
typedef enum {
    PIO_DMA_DISABLED,   /**< Channel disabled. */
    PIO_DMA_IDLE,       /**< Enabled but idle. */
    PIO_DMA_INVALID,    /**< Invalid endpoint or unsupported request. */
    PIO_DMA_DETACHED,   /**< Dependent PIO slot left the clock group. */
    PIO_DMA_WAIT_TIMER, /**< No timer credit. */
    PIO_DMA_WAIT_DREQ,  /**< FIFO request inactive. */
    PIO_DMA_READY,      /**< Eligible but lost arbitration. */
    PIO_DMA_ISSUED      /**< Issued a transfer. */
} pio_dma_decision_t;

/** Address description without a host pointer. Memory has zero indices. */
typedef struct {
    pio_dma_addr_kind_t kind; /**< Endpoint type. */
    uint8_t slot;             /**< Controller PIO slot. */
    uint8_t sm;               /**< FIFO number. */
    uint8_t byte_offset;      /**< First byte lane. */
} pio_dma_trace_endpoint_t;

/** The one transfer issued during a clock, if any. */
typedef struct {
    bool valid;                     /**< Payload fields are meaningful. */
    uint8_t channel;                /**< Issuing channel. */
    uint8_t bytes;                  /**< Element width in bytes. */
    uint8_t treq;                   /**< Pacing source. */
    pio_dma_trace_endpoint_t read;  /**< Source. */
    pio_dma_trace_endpoint_t write; /**< Destination. */
    uint32_t value;                 /**< After channel byte swap, before narrow TX replication. */
} pio_dma_transfer_t;

/** One chip observation. PIO indices are physical hardware indices. */
typedef struct {
    uint64_t elapsed;                        /**< Clocks since recording began. */
    uint8_t active;                          /**< Mask of chip blocks in the clock group. */
    pio_block_tick_t block[PIO_SIM_NUM_PIO]; /**< Actions and final levels of active blocks. */
    uint8_t tx_before[PIO_SIM_NUM_PIO][PIO_SIM_NUM_SM]; /**< TX depths before DMA. */
    uint8_t rx_before[PIO_SIM_NUM_PIO][PIO_SIM_NUM_SM]; /**< RX depths before DMA. */
    uint32_t dreq;         /**< Active PIO requests before arbitration. */
    uint32_t timer_credit; /**< Available pacing credits before arbitration. */
    pio_dma_decision_t decision[PIO_SIM_DMA_NUM_CHANNELS]; /**< Eligibility on nonzero clocks. */
    pio_dma_transfer_t transfer;                           /**< Transfer event on this clock. */
    uint32_t busy;                                         /**< Final busy flags. */
    uint32_t remaining[PIO_SIM_DMA_NUM_CHANNELS];          /**< Final transfer counts. */
    uint32_t completed;                  /**< Fresh completions, independent of interrupts. */
    uint32_t intr;                       /**< Raw interrupt flags. */
    uint32_t ints[PIO_SIM_DMA_NUM_IRQS]; /**< Masked or forced interrupts on each line. */
} pio_chip_frame_t;

/** Caller-owned recorder. Copy the frame before advancing to retain it. */
typedef struct {
    pio_chip_t *chip;       /**< Borrowed chip. */
    pio_chip_frame_t frame; /**< Initial or most recently completed frame. */
} pio_chip_recorder_t;

/** Begin at elapsed zero without advancing or clearing the chip. */
bool pio_chip_record_begin(pio_chip_recorder_t *rec, pio_chip_t *chip);
/** Replace one chip tick and its frame. Reject elapsed overflow before advancing. */
bool pio_chip_record_tick(pio_chip_recorder_t *rec);

#ifdef __cplusplus
}
#endif
#endif /* PIO_OBSERVE_H */
