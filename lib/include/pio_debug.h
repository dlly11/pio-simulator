/* SPDX-License-Identifier: MIT */
/** @file
 * Cycle traces, scheduled inputs, disassembly and bounded breakpoints.
 */
#ifndef PIO_DEBUG_H
#define PIO_DEBUG_H

#include "pio_chip.h"
#include "pio_sim.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Format a raw instruction with the supplied side-set layout. NULL selects
 * no side-set. WAIT GPIO shows the encoded position in the 32-pin window.
 * Reserved encodings are emitted as .word. False indicates an invalid layout
 * or insufficient space. A 64-byte buffer always suffices. */
bool pio_sim_disassemble(uint16_t word, const pio_sm_config *config, char *text, size_t size);

/** Format a loaded or injected word with this machine's side-set layout
 * and the block's absolute WAIT GPIO numbering. */
bool pio_sim_sm_disassemble(const pio_sim_t *pio, uint8_t sm, uint16_t word, char *text,
                            size_t size);

/** Inspect a queued TX word without consuming it or changing debug flags.
 * Index zero is the oldest word. Invalid requests leave the destination unchanged. */
bool pio_sim_sm_peek_tx(const pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t *word);
/** Inspect an RX word in FIFO order with the same rules as pio_sim_sm_peek_tx.
 * An indexed RX slot is not a queued word. */
bool pio_sim_sm_peek_rx(const pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t *word);

/** Describe the current stall, including the instruction and fetch address.
 * WAIT GPIO shows the absolute pin for the block's current GPIO base.
 * Returns false if the SM is running, the index is invalid or the buffer is too small. */
bool pio_sim_describe_stall(const pio_sim_t *pio, uint8_t sm, char *text, size_t size);

/** Per-machine state at the end of a clock. */
typedef struct {
    pio_step_t step;    /**< Idle, delay, stall or commit in this cycle. */
    pio_stall_t stall;  /**< Reason for a pending stall. */
    bool enabled;       /**< SM enable bit. */
    uint8_t pc;         /**< Next instruction address. */
    uint8_t last_pc;    /**< Address of last attempted instruction. */
    uint16_t last_insn; /**< Last attempted instruction, including injected words. */
    uint8_t delay;      /**< Remaining delay cycles. */
    uint8_t tx;         /**< TX FIFO occupancy in words. */
    uint8_t rx;         /**< RX FIFO occupancy in words. */
    uint8_t fdebug;     /**< Sticky FIFO debug flags. */
    uint32_t x;         /**< Scratch X. */
    uint32_t y;         /**< Scratch Y. */
    uint32_t isr;       /**< Input shift register. */
    uint32_t osr;       /**< Output shift register. */
    uint8_t in_count;   /**< Bits accumulated in ISR. */
    uint8_t out_count;  /**< Bits consumed from OSR. */
} pio_sm_snapshot_t;

/** A sample of a whole PIO block. Masks use absolute GPIO numbers. */
typedef struct pio_sim_snapshot {
    uint64_t cycle;                       /**< Elapsed system clocks. */
    uint64_t pins;                        /**< Resolved pad levels. */
    uint64_t outputs;                     /**< Chip output enables after mux and overrides. */
    uint64_t inputs;                      /**< Registered input levels for the next clock. */
    uint8_t irq;                          /**< Eight PIO flags. */
    pio_sm_snapshot_t sm[PIO_SIM_NUM_SM]; /**< All machines on the block. */
} pio_sim_snapshot_t;

/** Capture current state without advancing the simulator. */
void pio_sim_capture(const pio_sim_t *pio, pio_sim_snapshot_t *sample);
/** The callback may copy a sample. The pointer is valid only during the call. */
typedef void (*pio_cycle_trace_fn)(const pio_sim_snapshot_t *sample, void *ctx);
/** Attach a per-clock trace, or pass NULL to detach. Runs after devices and
 * after every block in the group advances its cycle counter, before chip DMA. */
void pio_sim_set_cycle_trace(pio_sim_t *pio, pio_cycle_trace_fn fn, void *ctx);

/** External driver action. */
typedef enum {
    PIO_DRIVE_LOW,  /**< Actively drive the pin low. */
    PIO_DRIVE_HIGH, /**< Actively drive the pin high. */
    PIO_RELEASE     /**< Let the pad's other drivers and pulls determine its level. */
} pio_drive_t;

/** External pin transition applied before sampling on the indicated tick. */
typedef struct pio_stimulus {
    uint64_t cycle;    /**< Zero-based, absolute tick number. */
    uint8_t pin;       /**< Absolute GPIO number. */
    pio_drive_t drive; /**< New external drive. */
} pio_stimulus_t;

/** Install an ordered list. Ties run in array order. Invalid or past events
 * leave the old list intact. During a tick, instruction and device callbacks
 * can schedule from the next cycle. A cycle trace sees the advanced counter.
 * Keep the array alive and unchanged until consumed or detached with (NULL, 0). */
bool pio_sim_set_stimulus(pio_sim_t *pio, const pio_stimulus_t *events, size_t count);

/** Breakpoints are sampled before the first tick and after each complete tick. */
typedef enum {
    PIO_BREAK_PC,           /**< SM PC equals value. */
    PIO_BREAK_STALL,        /**< SM stalled. Zero matches any reason, else a pio_stall_t. */
    PIO_BREAK_RX_READY,     /**< SM has a readable word. */
    PIO_BREAK_TX_EMPTY,     /**< SM TX FIFO empty. */
    PIO_BREAK_IRQ,          /**< PIO IRQ flag equals value (0 or 1). */
    PIO_BREAK_PIN,          /**< Pad level equals value (0 or 1). */
    PIO_BREAK_PIN_CHANGE,   /**< Pad differs from its level at the start of the run. */
    PIO_BREAK_DMA_COMPLETE, /**< Chip only. Channel finished a transfer block during this run. */
    PIO_BREAK_EXECUTE,      /**< SM attempted a fetch at value this clock, including a stall. */
    PIO_BREAK_COMMIT        /**< SM completed a fetched instruction at value this clock. */
} pio_break_kind_t;

/** One stop condition. */
typedef struct {
    pio_break_kind_t kind; /**< Condition to check. */
    uint8_t index;         /**< SM, flag, absolute GPIO or DMA channel index. */
    uint8_t value;         /**< Expected value, ignored for unconditional events. */
} pio_breakpoint_t;

/** A condition on one block of a chip. Pin conditions use that block's pads.
 * DMA completion refers to the chip's controller. */
typedef struct {
    uint8_t block;          /**< PIO block index. */
    pio_breakpoint_t point; /**< Stop condition. */
} pio_chip_breakpoint_t;

/** Reason for stopping a bounded run. */
typedef enum {
    PIO_RUN_HIT,    /**< A breakpoint matched. */
    PIO_RUN_LIMIT,  /**< The clock budget expired. */
    PIO_RUN_INVALID /**< Invalid arguments. No clocks elapsed. */
} pio_run_status_t;

/** Result of a run with breakpoints. */
typedef struct {
    pio_run_status_t status; /**< Stop reason. */
    uint64_t ticks;          /**< Elapsed clocks for this run. */
    size_t breakpoint;       /**< First matching array index, or SIZE_MAX. */
} pio_run_result_t;

/** Run a standalone block for up to max_ticks clocks, checking all breakpoints. */
pio_run_result_t pio_sim_run_until(pio_sim_t *pio, const pio_breakpoint_t *points, size_t count,
                                   uint64_t max_ticks);
/** Advance the chip group and DMA, watching breakpoints on one block. */
pio_run_result_t pio_chip_run_until(pio_chip_t *chip, uint8_t block, const pio_breakpoint_t *points,
                                    size_t count, uint64_t max_ticks);
/** Watch several PIO blocks and DMA in one bounded run. The first matching
 * array entry wins. DMA completion includes quiet and self-triggered blocks,
 * independent of interrupt flags. */
pio_run_result_t pio_chip_run_until_any(pio_chip_t *chip, const pio_chip_breakpoint_t *points,
                                        size_t count, uint64_t max_ticks);

#ifdef __cplusplus
}
#endif

#endif
