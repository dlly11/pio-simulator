/* SPDX-License-Identifier: MIT */
/** @file
 * One PIO block and its state machines. Each pio_sim_tick advances one
 * system clock. Use accessors or pio_sim_capture to inspect state. Keep groups
 * alive for as long as their blocks use them.
 * Legacy accessors wrap hardware indices by default. A strict build
 * aborts on invalid indices. Checked setup functions return errors.
 */
#ifndef PIO_SIM_H
#define PIO_SIM_H

#include "pio_encode.h"
#include "pio_sim_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Lifecycle ─────────────────────────────────────────────────────────────── */

/** Reset the whole block, clearing instruction memory, all SMs, pins and IRQs.
 * Release a grouped block with pio_sim_group_deinit before resetting it. */
void pio_sim_init(pio_sim_t *pio);

/** Copy raw words, discarding any past the end of instruction memory.
 * A partial overwrite invalidates the previous allocation. The remaining
 * words stay occupied until cleared. */
void pio_sim_load(pio_sim_t *pio, uint8_t offset, const uint16_t *insns, uint8_t count);

/** Hardware SM_RESTART. Clears ISR, shift counts, stalls, delay, pending
 * instructions and sticky writes. Preserves PC, X/Y, OSR, FIFOs, debug flags
 * and divider phase. */
void pio_sim_sm_restart(pio_sim_t *pio, uint8_t sm);

/** Enable or disable a state machine. */
void pio_sim_sm_set_enabled(pio_sim_t *pio, uint8_t sm, bool enabled);

/** Whether state machine `sm` is currently enabled. */
bool pio_sim_sm_is_enabled(const pio_sim_t *pio, uint8_t sm);

/** True when the last attempted instruction could not complete. */
bool pio_sim_sm_is_stalled(const pio_sim_t *pio, uint8_t sm);

/** Set the enabled/disabled state of the state machines in `sm_mask` (SDK
 * pio_set_sm_mask_enabled). Does not touch the clock dividers; use
 * pio_sim_enable_sm_mask_in_sync when phase alignment is required. */
void pio_sim_set_sm_mask_enabled(pio_sim_t *pio, uint8_t sm_mask, bool enabled);

/** Enable the state machines in `sm_mask` and restart their clock dividers in
 * phase (SDK pio_enable_sm_mask_in_sync) so equal-divider SMs run in lockstep. */
void pio_sim_enable_sm_mask_in_sync(pio_sim_t *pio, uint8_t sm_mask);

/** Reset the selected clock dividers to a common phase. */
void pio_sim_clkdiv_restart_sm_mask(pio_sim_t *pio, uint8_t sm_mask);
/** Per-SM clock-divider restart (SDK pio_sm_clkdiv_restart). */
void pio_sim_sm_clkdiv_restart(pio_sim_t *pio, uint8_t sm);
/** Set the PC without cancelling delays, stalls or pending instructions. */
void pio_sim_sm_set_pc(pio_sim_t *pio, uint8_t sm, uint8_t pc);

/** Read the current program counter. */
uint8_t pio_sim_sm_get_pc(const pio_sim_t *pio, uint8_t sm);

/** Read scratch register X. */
uint32_t pio_sim_sm_get_x(const pio_sim_t *pio, uint8_t sm);
/** Read scratch register Y. */
uint32_t pio_sim_sm_get_y(const pio_sim_t *pio, uint8_t sm);
/** Read the input shift register. */
uint32_t pio_sim_sm_get_isr(const pio_sim_t *pio, uint8_t sm);
/** Read the output shift register. */
uint32_t pio_sim_sm_get_osr(const pio_sim_t *pio, uint8_t sm);
/** Bits accumulated in ISR. */
uint8_t pio_sim_sm_get_isr_count(const pio_sim_t *pio, uint8_t sm);
/** Bits consumed from OSR. An empty OSR has a count of 32. */
uint8_t pio_sim_sm_get_osr_count(const pio_sim_t *pio, uint8_t sm);

/** Return the pending injected instruction, or the word at the current PC. */
uint16_t pio_sim_sm_get_instruction(const pio_sim_t *pio, uint8_t sm);

/** Override MOV STATUS until cleared or reinitialised. */
void pio_sim_sm_set_status_value(pio_sim_t *pio, uint8_t sm, uint32_t value);

/** Restore the configured MOV STATUS source. */
void pio_sim_sm_clear_status_value(pio_sim_t *pio, uint8_t sm);

/** Return true for an active override, copying it to value if supplied. */
bool pio_sim_sm_get_status_value(const pio_sim_t *pio, uint8_t sm, uint32_t *value);

/** Set the direction of count consecutive pins in the PIO window. */
void pio_sim_sm_set_consecutive_pindirs(pio_sim_t *pio, uint8_t sm, uint8_t base, uint8_t count,
                                        bool is_out);

/** The reset-default config (SDK pio_get_default_sm_config): wrap over the
 * whole instruction memory, shift right, thresholds 32, clkdiv 1.0, no
 * autopush/pull, IN pin count unmasked. */
pio_sm_config pio_get_default_sm_config(void);

/** Set the OUT pin span (SDK sm_config_set_out_pins): base pin and count. */
void sm_config_set_out_pins(pio_sm_config *c, uint8_t out_base, uint8_t out_count);
/** Set the first OUT pin. */
void sm_config_set_out_pin_base(pio_sm_config *c, uint8_t out_base);
/** Set the number of OUT pins, up to 32. */
void sm_config_set_out_pin_count(pio_sm_config *c, uint8_t out_count);
/** Set the SET pin span (SDK sm_config_set_set_pins): base pin and count. */
void sm_config_set_set_pins(pio_sm_config *c, uint8_t set_base, uint8_t set_count);
/** Set the first SET pin. */
void sm_config_set_set_pin_base(pio_sm_config *c, uint8_t set_base);
/** Set the number of SET pins. Hardware accepts zero through five. */
void sm_config_set_set_pin_count(pio_sm_config *c, uint8_t set_count);
/** Set the IN pin base (SDK sm_config_set_in_pins): first pin sampled by IN. */
void sm_config_set_in_pins(pio_sm_config *c, uint8_t in_base);
/** Set the first IN pin. */
void sm_config_set_in_pin_base(pio_sm_config *c, uint8_t in_base);
#if PIO_SIM_HAS_IN_PIN_COUNT
/** RP2350: IN PINS / MOV x,PINS / WAIT PIN see only this many low pins; higher
 * bits read 0. `count` 1..32 (32 = unmasked default). */
void sm_config_set_in_pin_count(pio_sm_config *c, uint8_t in_count);
#endif
/** Set the side-set base pin (SDK sm_config_set_sideset_pins): first pin
 * written by side-set. */
void sm_config_set_sideset_pins(pio_sm_config *c, uint8_t sideset_base);
/** `bit_count` is the SDK convention: data bits + the enable bit when
 * `optional` (so `.side_set 2 opt` passes 3). */
void sm_config_set_sideset(pio_sm_config *c, uint8_t bit_count, bool optional, bool pindirs);
/** Inclusive wrap: `wrap_target` is the bottom, `wrap` the top. */
void sm_config_set_wrap(pio_sm_config *c, uint8_t wrap_target, uint8_t wrap);
/** Clock divider 16.8 fixed point; `div_int` 0 encodes 65536. */
void sm_config_set_clkdiv_int_frac(pio_sm_config *c, uint16_t div_int, uint8_t div_frac);
/** Float convenience (SDK sm_config_set_clkdiv). */
void sm_config_set_clkdiv(pio_sm_config *c, float div);
/** `shift_right` matches the SDK bool; threshold 0 (or >32) means 32. */
void sm_config_set_out_shift(pio_sm_config *c, bool shift_right, bool autopull,
                             uint8_t pull_threshold);
/** As sm_config_set_out_shift, but the ISR / IN autopush direction and threshold
 * (SDK sm_config_set_in_shift): `shift_right` matches the SDK bool; threshold 0
 * (or >32) means 32. */
void sm_config_set_in_shift(pio_sm_config *c, bool shift_right, bool autopush,
                            uint8_t push_threshold);
/** Set the FIFO-join mode (SDK sm_config_set_fifo_join): see pio_fifo_join_t. */
void sm_config_set_fifo_join(pio_sm_config *c, pio_fifo_join_t join);
/** Select the MOV STATUS source (SDK sm_config_set_mov_status): `status_sel`
 * (pio_status_sel_t) and its compare level / IRQ index `status_n`. */
void sm_config_set_mov_status(pio_sm_config *c, pio_status_sel_t status_sel, uint8_t status_n);
/** Set the pin tested by JMP PIN (SDK sm_config_set_jmp_pin). */
void sm_config_set_jmp_pin(pio_sm_config *c, uint8_t pin);
/** Sticky mode reasserts the last write each cycle. Inline enable uses one
 * OUT bit to gate writes. A zero bit releases a sticky write and leaves
 * the latched direction unchanged. */
void sm_config_set_out_special(pio_sm_config *c, bool sticky, bool has_enable_pin,
                               uint8_t enable_bit_index);

/** Claim a free state machine. Returns its index or -1 if all are claimed. */
int pio_sim_claim_unused_sm(pio_sim_t *pio);
/** Reserve one SM. Fails on invalid or already claimed indices. */
bool pio_sim_sm_claim(pio_sim_t *pio, uint8_t sm);
/** Reserve all SMs in a mask atomically with respect to allocation failure. */
bool pio_sim_claim_sm_mask(pio_sim_t *pio, uint8_t mask);
/** Release a claim without disabling or resetting the SM. */
bool pio_sim_sm_unclaim(pio_sim_t *pio, uint8_t sm);
/** Query a host claim. Claims are advisory. */
bool pio_sim_sm_is_claimed(const pio_sim_t *pio, uint8_t sm);
/** Validate the stored fields for this PIO version. NULL selects defaults. */
bool pio_sim_sm_config_is_valid(const pio_sm_config *c);
/** Reject invalid indices or configuration without modifying the block. */
bool pio_sim_sm_try_init(pio_sim_t *pio, uint8_t sm, uint8_t initial_pc, const pio_sm_config *c);

/** Disable the machine, apply config (NULL selects defaults), clear FIFOs
 * and FDEBUG, restart execution and divider, and set the initial PC. */
void pio_sim_sm_init(pio_sim_t *pio, uint8_t sm, uint8_t initial_pc, const pio_sm_config *c);
/** Apply configuration without restarting the machine. The elapsed divider
 * phase is retained modulo the new period. Changing FIFO join clears both
 * FIFOs. NULL selects defaults. */
void pio_sim_sm_set_config(pio_sim_t *pio, uint8_t sm, const pio_sm_config *c);

/** Read the current SM configuration by value. */
pio_sm_config pio_sim_sm_get_config(const pio_sim_t *pio, uint8_t sm);
/** Whether an instruction written by the host is stalled (EXEC_STALLED). */
bool pio_sim_sm_is_exec_stalled(const pio_sim_t *pio, uint8_t sm);
/** Get the cause of the current stall, or PIO_STALL_NONE. */
pio_stall_t pio_sim_sm_get_stall_reason(const pio_sim_t *pio, uint8_t sm);

/** Register the external device callback (NULL to clear). */
void pio_sim_set_device(pio_sim_t *pio, void (*on_tick)(pio_sim_t *, void *), void *ctx);

/** Per-instruction trace callback type. `pc` is the fetch address or the
 * parked PC for injected and host instructions. `insn` is the executed word.
 * These arguments survive intervening host instructions. Register accessors
 * read the live state when the callback runs. */
typedef void (*pio_sim_trace_fn)(const pio_sim_t *pio, uint8_t sm, uint8_t pc, uint16_t insn,
                                 void *ctx);

/** Install (or clear, with NULL) the per-instruction trace hook. It fires once
 * per committed instruction on any SM of this block. Stalled attempts and delay
 * cycles do not fire it. Changes made by a callback take effect before the
 * next dispatch, even on the same tick. */
void pio_sim_set_trace(pio_sim_t *pio, pio_sim_trace_fn fn, void *ctx);

#if PIO_SIM_HAS_IRQ_PREVNEXT
/** RP2350: link the neighbouring PIO blocks addressed by `irq/wait ... prev|next`.
 * Either pointer may be NULL to leave that direction unlinked (the default, in
 * which case prev/next set & clear have no effect and a prev/next wait never
 * completes). Pass `pio` itself to alias a direction back to this block. */
void pio_sim_set_irq_neighbors(pio_sim_t *pio, pio_sim_t *prev, pio_sim_t *next);
#endif

#if PIO_SIM_HAS_GPIO_BASE
/** Select GPIO 0–31 or 16–47. Reject an invalid base or a window change
 * while an assembled program occupies instruction memory. */
bool pio_sim_try_set_gpio_base(pio_sim_t *pio, uint8_t base);
/** Clamp the base to 0 or 16. Loaded programs keep their window. */
void pio_sim_set_gpio_base(pio_sim_t *pio, uint8_t base);

/** Get the GPIO window offset, either 0 or 16. */
uint8_t pio_sim_get_gpio_base(const pio_sim_t *pio);
#endif

/** Prime this block's synchroniser and input register from stable pins. */
void pio_sim_sync_settle(pio_sim_t *pio);

/** Set pull-up or pull-down for the selected physical pins. */
void pio_sim_set_pull_level(pio_sim_t *pio, uint64_t mask, bool level);

/** Skip the two synchroniser stages for selected physical pins on this block.
 * The input mapping register still adds one clock. */
void pio_sim_set_input_sync_bypass(pio_sim_t *pio, uint64_t mask);

/* ── FIFO access (host side), SDK pio_sm_* names ───────────────────────────── */

/** True if `sm`'s TX FIFO is full (mirrors pio_sm_is_tx_fifo_full). */
bool pio_sim_sm_is_tx_fifo_full(const pio_sim_t *pio, uint8_t sm);
/** True if `sm`'s TX FIFO is empty (mirrors pio_sm_is_tx_fifo_empty). */
bool pio_sim_sm_is_tx_fifo_empty(const pio_sim_t *pio, uint8_t sm);
/** True if `sm`'s RX FIFO is full (mirrors pio_sm_is_rx_fifo_full). */
bool pio_sim_sm_is_rx_fifo_full(const pio_sim_t *pio, uint8_t sm);
/** True if `sm`'s RX FIFO is empty (mirrors pio_sm_is_rx_fifo_empty). */
bool pio_sim_sm_is_rx_fifo_empty(const pio_sim_t *pio, uint8_t sm);

/** Queue one word. A full TX FIFO sets TXOVER and returns false. */
bool pio_sim_sm_put(pio_sim_t *pio, uint8_t sm, uint32_t word);

/** Read a word into a non-null output. An empty RX FIFO sets RXUNDER,
 * leaves the output unchanged and returns false. */
bool pio_sim_sm_get(pio_sim_t *pio, uint8_t sm, uint32_t *word);

/** Empty both FIFOs of `sm` (mirrors pio_sm_clear_fifos); keeps the join config. */
void pio_sim_sm_clear_fifos(pio_sim_t *pio, uint8_t sm);

#if PIO_SIM_HAS_RXFIFO_MOV
/** Read a host-visible RP2350 RX slot in PUT mode. On error the output is unchanged. */
bool pio_sim_sm_rxfifo_try_get(const pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t *word);
/** Write an RP2350 RX slot in GET mode. Other modes or invalid indices return false. */
bool pio_sim_sm_rxfifo_try_put(pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t word);
/** Debug read of an RX slot, bypassing hardware access restrictions. */
uint32_t pio_sim_sm_rxfifo_get(const pio_sim_t *pio, uint8_t sm, uint8_t index);
/** Debug write to an RX slot, bypassing hardware access restrictions. */
void pio_sim_sm_rxfifo_put(pio_sim_t *pio, uint8_t sm, uint8_t index, uint32_t word);
#endif

/** Number of queued TX words. */
uint8_t pio_sim_sm_get_tx_fifo_level(const pio_sim_t *pio, uint8_t sm);
/** Number of queued RX words. */
uint8_t pio_sim_sm_get_rx_fifo_level(const pio_sim_t *pio, uint8_t sm);

/* Sticky FIFO-debug flags (FDEBUG), set on the event and cleared by the host. */
#define PIO_FDEBUG_TXSTALL 0x1U /**< Blocking read from empty TX. */
#define PIO_FDEBUG_TXOVER 0x2U  /**< CPU or DMA write to full TX. */
#define PIO_FDEBUG_RXUNDER 0x4U /**< CPU or DMA read from empty RX. */
#define PIO_FDEBUG_RXSTALL 0x8U /**< Push to full RX. */

/** Read the packed FDEBUG flags for `sm`. */
uint8_t pio_sim_sm_get_fdebug(const pio_sim_t *pio, uint8_t sm);
/** Clear the FDEBUG flags selected by `mask` for `sm`. */
void pio_sim_sm_clear_fdebug(pio_sim_t *pio, uint8_t sm, uint8_t mask);

/* ── Pin access (external device / test harness) ───────────────────────────── */

/** Resolved line level of `pin`: the PIO-driven value where the PIO drives it,
 * else the external (set_pin) level, else the pull level, else 0 (floating). */
bool pio_sim_get_pin(const pio_sim_t *pio, uint8_t pin);
/** Externally drive `pin` to `level` (host/device). The PIO wins on pins it also
 * drives as outputs; otherwise this level is what the pin reads. */
void pio_sim_set_pin(pio_sim_t *pio, uint8_t pin, bool level);
/** Stop externally driving `pin` (undo set_pin): the pin then reads its pull level,
 * or floats (reads 0) if no driver and no pull. */
void pio_sim_release_pin(pio_sim_t *pio, uint8_t pin);
/** True where the PIO is driving `pin` as an output (resolved across state machines). */
bool pio_sim_pin_is_pio_output(const pio_sim_t *pio, uint8_t pin);

/* ── IRQ access ────────────────────────────────────────────────────────────── */

/** Read SM IRQ flag `irq` (masked to the 8 flags: irq & 7). */
bool pio_sim_irq_get(const pio_sim_t *pio, uint8_t irq);
/** Clear SM IRQ flag `irq` (masked: irq & 7). The host-side acknowledge. */
void pio_sim_irq_clear(pio_sim_t *pio, uint8_t irq);
/** Force SM IRQ flag `irq` on/off from the host (masked: irq & 7). Models the
 * IRQ_FORCE register, the SET counterpart to pio_sim_irq_clear (e.g. to unblock a
 * `wait 1 irq` from the host side). */
void pio_sim_irq_force(pio_sim_t *pio, uint8_t irq, bool on);

/** IRQ source indices used by pio_sim_set_irqn_source_enabled. */
typedef enum {
    pis_sm0_rx_fifo_not_empty = 0, /**< SM0 RX has data. */
    pis_sm1_rx_fifo_not_empty = 1, /**< SM1 RX has data. */
    pis_sm2_rx_fifo_not_empty = 2, /**< SM2 RX has data. */
    pis_sm3_rx_fifo_not_empty = 3, /**< SM3 RX has data. */
    pis_sm0_tx_fifo_not_full = 4,  /**< SM0 TX has room. */
    pis_sm1_tx_fifo_not_full = 5,  /**< SM1 TX has room. */
    pis_sm2_tx_fifo_not_full = 6,  /**< SM2 TX has room. */
    pis_sm3_tx_fifo_not_full = 7,  /**< SM3 TX has room. */
    pis_interrupt0 = 8,            /**< Internal IRQ 0. */
    pis_interrupt1 = 9,            /**< Internal IRQ 1. */
    pis_interrupt2 = 10,           /**< Internal IRQ 2. */
    pis_interrupt3 = 11,           /**< Internal IRQ 3. */
#if PIO_SIM_HAS_INTR_IRQ8
    pis_interrupt4 = 12, /**< Internal IRQ 4 on RP2350. */
    pis_interrupt5 = 13, /**< Internal IRQ 5 on RP2350. */
    pis_interrupt6 = 14, /**< Internal IRQ 6 on RP2350. */
    pis_interrupt7 = 15, /**< Internal IRQ 7 on RP2350. */
#endif
} pio_interrupt_source_t;

/* Bit masks for the INTR, INTE, INTF and INTS registers. */
#define PIO_INTR_SM_RXNEMPTY(sm) ((uint32_t)1U << (sm))       /**< RX FIFO has data. */
#define PIO_INTR_SM_TXNFULL(sm) ((uint32_t)1U << (4U + (sm))) /**< TX FIFO has room. */
#define PIO_INTR_SM_IRQ(i) ((uint32_t)1U << (8U + (i)))       /**< Internal IRQ flag source. */

/** Raw interrupt source word (INTR), independent of the enable/force masks. */
uint32_t pio_sim_get_intr(const pio_sim_t *pio);
/** Toggle the PIO_INTR_* mask on line 0 or 1 without changing other sources. */
void pio_sim_set_irqn_source_mask_enabled(pio_sim_t *pio, uint8_t line, uint32_t source_mask,
                                          bool enabled);
/** Toggle one source by index from pio_interrupt_source_t on line 0 or 1. */
void pio_sim_set_irqn_source_enabled(pio_sim_t *pio, uint8_t line, uint32_t source, bool enabled);
/** Read back the enable mask (INTE) for system line `line` (0 or 1). */
uint32_t pio_sim_get_inte(const pio_sim_t *pio, uint8_t line);
/** Force the sources in `mask` on line `line` (INTF), toggling with `on`. Sim
 * extension: the SDK exposes no PIO IRQ-force helper. */
void pio_sim_set_intf(pio_sim_t *pio, uint8_t line, uint32_t mask, bool on);
/** Read back the force mask (INTF) for system line `line` (0 or 1). */
uint32_t pio_sim_get_intf(const pio_sim_t *pio, uint8_t line);
/** Masked interrupt status (INTS) for `line`: (INTR & INTE) | INTF. */
uint32_t pio_sim_get_ints(const pio_sim_t *pio, uint8_t line);
/** Whether system interrupt line `line` is currently asserted (INTS != 0). */
bool pio_sim_get_irqn_asserted(const pio_sim_t *pio, uint8_t line);

/* ── Stepping ──────────────────────────────────────────────────────────────── */

/** Advance the PIO by one system clock. */
void pio_sim_tick(pio_sim_t *pio);
/** Read elapsed system clocks. */
uint64_t pio_sim_get_cycle(const pio_sim_t *pio);
/** Number of instruction fetches from unallocated addresses. */
uint64_t pio_sim_get_unwritten_fetches(const pio_sim_t *pio);

/** Advance by `n` system clocks. */
void pio_sim_run(pio_sim_t *pio, uint64_t n);

/** Run until RX has data or max_ticks elapse. Return the elapsed ticks. */
uint64_t pio_sim_run_until_rx(pio_sim_t *pio, uint8_t sm, uint64_t max_ticks);

/** Run until TX is empty or max_ticks elapse. OSR may still contain data. */
uint64_t pio_sim_run_until_tx_empty(pio_sim_t *pio, uint8_t sm, uint64_t max_ticks);

/** Clear TXSTALL and run until it sets again or max_ticks elapse. Returns
 * elapsed ticks. Use with a loop that stalls after sending its final word. */
uint64_t pio_sim_run_until_tx_drained(pio_sim_t *pio, uint8_t sm, uint64_t max_ticks);

/** Group 1..PIO_SIM_NUM_PIO initialised blocks with private pads. Duplicate
 * members tick once. Moving a block removes it from its former group and
 * reconnects the remaining RP2350 IRQ ring. Change membership between ticks.
 * Keep the group alive until all members move or pio_sim_group_deinit runs. */
void pio_sim_group_init(pio_sim_group_t *g, pio_sim_t *const *blocks, uint8_t count);

/** Group blocks as in pio_sim_group_init, with fresh shared pads. Blocks
 * retain their output latches and input pipelines. For conflicting initial
 * writes the last block wins. Configure pulls, functions and external drivers
 * after joining. */
void pio_sim_group_init_shared(pio_sim_group_t *g, pio_sim_t *const *blocks, uint8_t count);

/** Return all members to standalone operation with their private pads.
 * Call before resetting individual members or reusing group storage with
 * an entirely different set of blocks. */
void pio_sim_group_deinit(pio_sim_group_t *g);

/** Advance every block in the group by one system clock (lockstep). */
void pio_sim_group_tick(pio_sim_group_t *g);

/** Advance the whole group by `n` system clocks. */
void pio_sim_group_run(pio_sim_group_t *g, uint64_t n);

/** Start machines across the group in phase. masks[i] selects machines
 * on the ith current member, skipping blocks that have left the group.
 * Equal dividers run in lockstep. */
void pio_sim_group_enable_sm_mask_in_sync(pio_sim_group_t *g, const uint8_t *masks);

/* ── DMA data requests ─────────────────────────────────────────────────────────
 * The PIO-side DREQ levels. The full DMA controller model (channels, chaining,
 * IRQs, sniffer, pacing timers) lives in pio_dma.h. */

/** TX DREQ: true when the SM's TX FIFO can accept another word. */
bool pio_sim_sm_is_dreq_tx(const pio_sim_t *pio, uint8_t sm);
/** RX DREQ: true when the SM's RX FIFO holds a word to read. */
bool pio_sim_sm_is_dreq_rx(const pio_sim_t *pio, uint8_t sm);

/** Execute a host instruction immediately. Side-set applies and delay is
 * ignored. A stalled word retries every system tick, even while disabled.
 * The next host word replaces a stalled one. Only explicit PC writes redirect
 * execution. MOV EXEC and OUT EXEC issue their word on a later SM cycle. */
void pio_sim_sm_exec(pio_sim_t *pio, uint8_t sm, uint16_t insn);

#ifdef __cplusplus
}
#endif

#endif /* PIO_SIM_H */
