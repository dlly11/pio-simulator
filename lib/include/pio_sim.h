/* SPDX-License-Identifier: MIT */
/** @file
 * One PIO block and its state machines. Each pio_sim_tick advances one
 * system clock. Use accessors to observe or change state. Keep shared
 * pad groups alive for as long as their blocks use them.
 * Legacy accessors wrap hardware indices by default. A strict build
 * aborts on invalid indices. Checked setup functions return errors.
 */
#ifndef PIO_SIM_H
#define PIO_SIM_H

#include "pio_encode.h"
#include "pio_sim_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PIO_SIM_NUM_SM 4U      /**< State machines per block. */
#define PIO_SIM_INSN_COUNT 32U /**< Shared instruction slots per block. */
#define PIO_SIM_FIFO_DEPTH 4U  /**< Words in an unjoined FIFO. */
#define PIO_SIM_FIFO_MAX 8U    /**< Words in a joined FIFO. */
/* A state machine sees a 32-pin window into the GPIOs; on RP2350 that window can
 * be offset (GPIOBASE) so the device may expose up to 48 physical GPIOs. */
#define PIO_SIM_PIN_WINDOW 32U /**< GPIO positions visible to one block. */
#if PIO_SIM_HAS_GPIO_BASE
#define PIO_SIM_NUM_PINS 48U /**< Physical GPIO slots modelled by the simulator. */
#else
#define PIO_SIM_NUM_PINS 32U /**< Physical GPIO slots modelled by the simulator. */
#endif
#define PIO_SIM_NUM_IRQ 8U /**< Internal IRQ flags per block. */

/* ── FIFO ──────────────────────────────────────────────────────────────────── */

/** A single PIO TX or RX FIFO: a circular buffer of up to 8 32-bit words. */
typedef struct {
    uint32_t buf[PIO_SIM_FIFO_MAX]; /**< word storage (ring buffer)             */
    uint8_t head;                   /**< index of the next slot to write (put)  */
    uint8_t tail;                   /**< index of the next word to read (get)   */
    uint8_t count;                  /**< words currently queued (0..cap)        */
    uint8_t cap;                    /**< 0, PIO_SIM_FIFO_DEPTH, or PIO_SIM_FIFO_MAX (joined) */
} pio_fifo_t;

/* ── Shift direction ───────────────────────────────────────────────────────── */

/** OSR/ISR shift direction: left shifts MSB-first, right shifts LSB-first. */
typedef enum {
    PIO_SHIFT_LEFT = 0,  /**< MSB first */
    PIO_SHIFT_RIGHT = 1, /**< LSB first */
} pio_shift_dir_t;

/** Inert SM configuration value (SDK pio_sm_config): built with sm_config_set_*
 * and applied by pio_sim_sm_init / _set_config. */
typedef struct {
    uint8_t out_base;           /**< OUT pin span: first pin */
    uint8_t out_count;          /**< OUT pin span: pin count */
    uint8_t set_base;           /**< SET pin span: first pin */
    uint8_t set_count;          /**< SET pin span: pin count */
    uint8_t in_base;            /**< IN pin base */
    uint8_t in_count;           /**< IN pin count (32 = unmasked) */
    uint8_t sideset_base;       /**< first side-set pin */
    uint8_t sideset_total_bits; /**< data bits + opt-enable bit (SDK convention) */
    bool sideset_opt;           /**< side-set field includes the opt-enable bit */
    bool sideset_pindirs;       /**< side-set writes pindirs rather than pin levels */
    uint8_t jmp_pin;            /**< pin tested by JMP PIN */
    pio_shift_dir_t out_dir;    /**< OSR shift direction */
    pio_shift_dir_t in_dir;     /**< ISR shift direction */
    bool autopull;              /**< automatic OSR refill */
    bool autopush;              /**< automatic ISR flush */
    uint8_t pull_thresh;        /**< autopull threshold (1..32) */
    uint8_t push_thresh;        /**< autopush threshold (1..32) */
    uint16_t clkdiv_int;        /**< clock-divider integer part (0 = 65536) */
    uint8_t clkdiv_frac;        /**< clock-divider fractional part */
    uint8_t wrap_bottom;        /**< inclusive wrap range: bottom (wrap target) */
    uint8_t wrap_top;           /**< inclusive wrap range: top (wrap) */
    uint8_t fifo_join;          /**< pio_fifo_join_t */
    uint8_t status_sel;         /**< pio_status_sel_t */
    uint8_t status_n;           /**< MOV STATUS compare level or IRQ index */
    bool out_sticky;            /**< EXECCTRL sticky output (re-assert last pins each cycle) */
    bool out_inline_en;         /**< EXECCTRL inline OUT-enable */
    uint8_t out_en_sel;         /**< OUT-data bit index for the inline enable */
} pio_sm_config;

/** Reason the current instruction could not finish. */
typedef enum {
    PIO_STALL_NONE,   /**< Not stalled. */
    PIO_STALL_TX,     /**< Blocking PULL or an OUT waiting for TX data. */
    PIO_STALL_RX,     /**< Blocking PUSH or IN waiting for RX space. */
    PIO_STALL_REFILL, /**< OUT waiting one cycle after an automatic pull. */
    PIO_STALL_PIN,    /**< WAIT on a pin. */
    PIO_STALL_IRQ,    /**< WAIT IRQ or IRQ WAIT. */
} pio_stall_t;

/** Action on the latest system tick. */
typedef enum {
    PIO_STEP_IDLE,   /**< Disabled or waiting for a clock enable. */
    PIO_STEP_DELAY,  /**< Consumed one delay cycle. */
    PIO_STEP_STALL,  /**< Instruction pending. */
    PIO_STEP_COMMIT, /**< Instruction completed. */
} pio_step_t;

/** Execution state of one state machine. Treat fields as read-only. */
typedef struct {
    pio_sm_config config; /**< Configuration applied by the host. */
    bool enabled;         /**< Fetch instructions on clock enables. */
    uint8_t pc;           /**< Program counter. */

    /** Scratch + shift registers */
    uint32_t x;        /**< scratch register X                                */
    uint32_t y;        /**< scratch register Y                                */
    uint32_t osr;      /**< output shift register                             */
    uint32_t isr;      /**< input shift register                              */
    uint8_t osr_count; /**< bits consumed from the OSR: 0 = full (fresh word), 32 = exhausted */
    uint8_t isr_count; /**< bits accumulated in the ISR: 0 = empty, 32 = full                 */

    uint64_t out_pin_val;      /**< Pending output values. */
    uint64_t out_pin_oe;       /**< Pending directions. */
    uint64_t wrote_this_cycle; /**< Output write mask. */
    uint64_t dir_driven;       /**< Direction write mask. */
    uint64_t sticky_mask;      /**< Last sticky write, released on restart. */
    uint64_t sticky_value;     /**< Data for that write, before side-set. */
    bool sticky_dirs;          /**< Sticky write targets directions. */

    bool status_override;  /**< true: read_source returns status_value verbatim */
    uint32_t status_value; /**< fixed STATUS value when status_override is set    */

    uint32_t clk_accum; /**< fractional accumulator, 8-bit frac scaled */

    /** Execution bookkeeping */
    uint8_t delay;            /**< remaining delay cycles                    */
    bool stalled;             /**< last cycle the instruction could not run  */
    pio_step_t step;          /**< Most recent action. */
    uint8_t last_pc;          /**< PC at the start of the last instruction. */
    uint16_t last_insn;       /**< Most recent instruction presented. */
    pio_stall_t stall_reason; /**< Cause of the most recent stall. */
    bool forced;              /**< A stalled host instruction retries even if disabled. */
    bool exec_pending;        /**< an instruction was injected via OUT/MOV EXEC or sm_exec */
    uint16_t exec_insn;       /**< the injected instruction                  */

    /** Sticky FIFO-debug flags (FDEBUG): set on the corresponding event, cleared
     * by the host. See PIO_FDEBUG_* and pio_sim_sm_get_fdebug/clear_fdebug. */
    uint8_t fdebug;

    pio_fifo_t tx; /**< TX FIFO (host puts, SM pulls into the OSR)         */
    pio_fifo_t rx; /**< RX FIFO (SM pushes from the ISR, host gets)        */
} pio_sm_t;

struct pio_sim;
/** Shared electrical state of the GPIOs: one bit per physical pin, driven and
 * sampled by the owning PIO block(s) and any external device. */
typedef struct {
    uint64_t pin_levels; /**< PIO-driven line level per GPIO   */
    uint64_t pin_dirs;   /**< 1 = driven as output by the PIO  */

    uint64_t legacy_mask;   /**< Simulator-only pins accepting writes from any PIO. */
    uint64_t legacy_levels; /**< Latest writes across PIO blocks. */
    uint64_t legacy_dirs;   /**< Latest direction writes across PIO blocks. */

    uint64_t ext_drive;  /**< pins currently driven off-chip (host/device)   */
    uint64_t ext_levels; /**< level of the externally driven pins            */

    uint64_t pad_ie;     /**< Input enable.          */
    uint64_t pad_od;     /**< output disable                          */
    uint64_t pad_pue;    /**< pull-up enable                          */
    uint64_t pad_pde;    /**< pull-down enable                        */
    uint64_t keep_state; /**< Bus keeper, last sampled wire level.     */
#if PIO_SIM_HAS_PAD_ISO
    uint64_t pad_iso;    /**< RP2350 pad control isolation. */
    uint64_t iso_ie;     /**< Input enable latched when ISO was set. */
    uint64_t iso_pue;    /**< Latched pull-up control. */
    uint64_t iso_pde;    /**< Latched pull-down control. */
    uint64_t iso_levels; /**< output level latched when ISO was set   */
    uint64_t iso_oe;     /**< output enable latched when ISO was set  */
#endif
    uint8_t pad_cfg[PIO_SIM_NUM_PINS]; /**< stored-only: DRIVE[1:0]|SLEW<<2|SCHMITT<<3 */

    uint8_t funcsel[PIO_SIM_NUM_PINS];       /**< per-pad FUNCSEL (0xFF = legacy any-PIO) */
    uint64_t pio_func_mask[PIO_SIM_NUM_PIO]; /**< pins routed to owner slot i (cache) */
    uint64_t periph_sel_mask;                /**< pins routed to a non-PIO function   */
    uint64_t periph_oe;                      /**< selected peripheral's output enable per pin */
    uint64_t periph_level;                   /**< selected peripheral's output level per pin  */
    uint64_t outover_inv;                    /**< OUTOVER INVERT per-pin mask */
    uint64_t outover_low;                    /**< OUTOVER force-LOW per-pin mask */
    uint64_t outover_high;                   /**< OUTOVER force-HIGH per-pin mask */
    uint64_t oeover_inv;                     /**< OEOVER INVERT per-pin mask */
    uint64_t oeover_low;                     /**< OEOVER force-LOW (output disabled) per-pin mask */
    uint64_t oeover_high;                    /**< OEOVER force-HIGH (output enabled) per-pin mask */
    uint64_t inover_inv;                     /**< INOVER INVERT per-pin mask */
    uint64_t inover_low;                     /**< INOVER force-LOW per-pin mask */
    uint64_t inover_high;                    /**< INOVER force-HIGH per-pin mask */

    /** PIO blocks whose state machines drive this pad set (this block alone, or all
     * blocks of a shared group). Resolution scans their per-SM output registers. */
    struct pio_sim *owners[PIO_SIM_NUM_PIO];
    uint8_t owner_count; /**< number of valid entries in owners[]             */
} pio_pads_t;

/* ── PIO block ─────────────────────────────────────────────────────────────── */

struct pio_sim_snapshot;
struct pio_stimulus;

/** One PIO block: shared instruction memory, four state machines, IRQ flags,
 * the pad model, and the external-device / trace hooks. */
typedef struct pio_sim {
    uint16_t insn[PIO_SIM_INSN_COUNT];  /**< shared 32-word instruction memory */
    bool insn_used[PIO_SIM_INSN_COUNT]; /**< per-word: written by pio_sim_load  */

    uint8_t program_length[PIO_SIM_INSN_COUNT]; /**< Allocated length at each program start. */
    uint8_t claimed_sm; /**< Host resource claims, independent of SM enables. */

    pio_sm_t sm[PIO_SIM_NUM_SM]; /**< the four state machines                    */

    uint8_t irq; /**< 8 IRQ flags packed into the low byte */

    uint8_t irq_set;       /**< Flag sets queued for this tick. */
    uint8_t irq_clear;     /**< Flag clears queued for this tick. */
    bool ticking;          /**< Hold shared writes until all machines have run. */
    uint64_t pin_levels;   /**< Block output latch before the GPIO function mux. */
    uint64_t pin_dirs;     /**< Block direction latch before the GPIO function mux. */
    uint64_t level_writes; /**< Pins with a level to carry into a new group. */
    uint64_t dir_writes;   /**< Pins with a direction to carry into a new group. */
    uint64_t in_sync[2];   /**< Two input synchroniser stages. */
    uint64_t sync_bypass;  /**< Per-pin bypass bits for this PIO. */
    uint64_t inputs;       /**< Registered pin values used by instructions. */

    /** System interrupt lines IRQ0/IRQ1: per-line enable (INTE) and force (INTF)
     * masks over the INTR source bits (see PIO_INTR_*). The line asserts when
     * (INTR & INTE) | INTF is non-zero. */
    uint32_t irq_inte[2]; /**< per-line enable mask (INTE)                 */
    uint32_t irq_intf[2]; /**< per-line force mask (INTF)                  */

    /** Pad model. By default `pads` points at the embedded set, so each block has
     * its own wires; pio_sim_group_init_shared can repoint several blocks at one
     * shared pio_pads_t. Access pads only through `pads`. */
    pio_pads_t pads_embedded; /**< this block's own pad set (default target of pads) */
    pio_pads_t *pads;         /**< active pad set (embedded, or a shared group's)    */

#if PIO_SIM_HAS_GPIO_BASE
    /** RP2350 GPIOBASE: offset (0 or 16) applied to every pin the state machines
     * access (IN/OUT/SET/side-set/MOV pins, WAIT GPIO/PIN, JMP PIN), so the
     * 32-pin window maps to GPIO 0-31 or 16-47. Host pin access
     * (pio_sim_get_pin / set_pin) is always absolute and unaffected. */
    uint8_t gpio_base;
#endif

    /** External device hook, invoked once per system tick *after* the SMs run.
     * It may read pin_levels / pin_dirs and drive pins the PIO has released. */
    void (*on_tick)(struct pio_sim *pio, void *ctx); /**< per-tick device callback (or NULL) */
    void *device_ctx;                                /**< opaque context passed to on_tick   */

    /** Per-instruction trace hook (see pio_sim_set_trace): fires when an
     * instruction *commits*, never on stall or delay cycles, including
     * instructions injected via OUT/MOV EXEC or pio_sim_sm_exec. `pc` is the
     * address the word was fetched from (the parked PC for injected words);
     * read pio->sm[sm] through the pointer for the post-execute registers. */
    void (*on_insn)(const struct pio_sim *pio, uint8_t sm, uint8_t pc, uint16_t insn,
                    void *ctx); /**< per-committed-instruction trace callback (or NULL) */
    void *trace_ctx;            /**< opaque context passed to on_insn                   */

    void (*on_cycle)(const struct pio_sim_snapshot *, void *); /**< Per-clock observer. */
    void *cycle_ctx;                                           /**< Observer context. */
    const struct pio_stimulus *events;                         /**< Next external pin transition. */
    size_t event_count; /**< Number of scheduled transitions left. */

    uint64_t cycle; /**< system clocks elapsed */

    /** Diagnostic: counts instruction fetches from addresses never written by
     * pio_sim_load (an unwritten word decodes as `jmp 0`). A non-zero value
     * after a run usually means a runaway PC / mis-set wrap. Behaviour is
     * otherwise unchanged. */
    uint64_t unwritten_fetches;

#if PIO_SIM_HAS_IRQ_PREVNEXT
    /** RP2350: neighbouring PIO blocks addressed by `irq/wait ... prev|next`.
     * NULL (the default) means unlinked, so prev/next set & clear have no effect
     * and a prev/next wait is never satisfied. Wire two or more blocks together
     * with pio_sim_set_irq_neighbors to model cross-PIO IRQ signalling. */
    struct pio_sim *irq_prev; /**< `prev`-addressed neighbouring PIO (or NULL) */
    struct pio_sim *irq_next; /**< `next`-addressed neighbouring PIO (or NULL) */
#endif
} pio_sim_t;

/* ── Lifecycle ─────────────────────────────────────────────────────────────── */

/** Reset the whole block: clears instruction memory, all SMs, pins, and IRQs. */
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

/** MOV STATUS returns all ones when the selected condition holds, zero otherwise. */
typedef enum {
    PIO_STATUS_TX_LEVEL = 0, /**< TX level below N. */
    PIO_STATUS_RX_LEVEL = 1, /**< RX level below N. */
    PIO_STATUS_IRQ_SET = 2,  /**< Local IRQ N set (RP2350). */
#if PIO_SIM_HAS_IRQ_STATUS && PIO_SIM_HAS_IRQ_PREVNEXT
    PIO_STATUS_IRQ_SET_PREV = 3, /**< Previous PIO's IRQ N set. */
    PIO_STATUS_IRQ_SET_NEXT = 4, /**< Next PIO's IRQ N set. */
#endif
} pio_status_sel_t;

/** Override MOV STATUS until cleared or reinitialised. */
void pio_sim_sm_set_status_value(pio_sim_t *pio, uint8_t sm, uint32_t value);

/** Restore the configured MOV STATUS source. */
void pio_sim_sm_clear_status_value(pio_sim_t *pio, uint8_t sm);

/** Return true for an active override, copying it to value if supplied. */
bool pio_sim_sm_get_status_value(const pio_sim_t *pio, uint8_t sm, uint32_t *value);

/** FIFO layout. RP2350 indexed modes retain four TX words and replace the RX queue. */
typedef enum {
    PIO_FIFO_JOIN_NONE = 0,      /**< Four words per queue. */
    PIO_FIFO_JOIN_TX = 1,        /**< Eight TX words. RX disabled. */
    PIO_FIFO_JOIN_RX = 2,        /**< Eight RX words. TX disabled. */
    PIO_FIFO_JOIN_RX_PUT = 3,    /**< RP2350 SM writes indexed slots, host reads. */
    PIO_FIFO_JOIN_RX_GET = 4,    /**< RP2350 host writes indexed slots, SM reads. */
    PIO_FIFO_JOIN_RX_PUTGET = 5, /**< RP2350 SM reads and writes private slots. */
} pio_fifo_join_t;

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
/** Apply configuration without restarting the machine. Changing FIFO join
 * clears both FIFOs. NULL selects defaults. */
void pio_sim_sm_set_config(pio_sim_t *pio, uint8_t sm, const pio_sm_config *c);

/** Read the current SM configuration by value. */
pio_sm_config pio_sim_sm_get_config(const pio_sim_t *pio, uint8_t sm);
/** Whether an instruction written by the host is stalled (EXEC_STALLED). */
bool pio_sim_sm_is_exec_stalled(const pio_sim_t *pio, uint8_t sm);
/** Get the cause of the current stall, or PIO_STALL_NONE. */
pio_stall_t pio_sim_sm_get_stall_reason(const pio_sim_t *pio, uint8_t sm);

/** Register the external device callback (NULL to clear). */
void pio_sim_set_device(pio_sim_t *pio, void (*on_tick)(pio_sim_t *, void *), void *ctx);

/** Per-instruction trace callback type. `pc` is the fetch address of the
 * committed word (parked PC for injected instructions); `insn` the executed
 * word. The SM's post-execute registers are readable via `pio->sm[sm]`. */
typedef void (*pio_sim_trace_fn)(const pio_sim_t *pio, uint8_t sm, uint8_t pc, uint16_t insn,
                                 void *ctx);

/** Install (or clear, with NULL) the per-instruction trace hook. It fires once
 * per committed instruction on any SM of this block. Stall retries and delay
 * cycles do not fire it. */
void pio_sim_set_trace(pio_sim_t *pio, pio_sim_trace_fn fn, void *ctx);

#if PIO_SIM_HAS_IRQ_PREVNEXT
/** RP2350: link the neighbouring PIO blocks addressed by `irq/wait ... prev|next`.
 * Either pointer may be NULL to leave that direction unlinked (the default, in
 * which case prev/next set & clear have no effect and a prev/next wait never
 * completes). Pass `pio` itself to alias a direction back to this block. */
void pio_sim_set_irq_neighbors(pio_sim_t *pio, pio_sim_t *prev, pio_sim_t *next);
#endif

#if PIO_SIM_HAS_GPIO_BASE
/** RP2350: set the GPIOBASE window offset (0 or 16) for this PIO block. All pins
 * the state machines access are shifted by this amount, so a 32-pin window can
 * map to GPIO 0-31 (base 0, default) or 16-47 (base 16). Mirrors the SDK's
 * pio_set_gpio_base. Values other than 0 or 16 are clamped to those. */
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

/* Current FIFO occupancy (SDK pio_sm_get_*_fifo_level), 0..cap. */
/** TX FIFO occupancy of `sm` (SDK pio_sm_get_tx_fifo_level), 0..cap. */
uint8_t pio_sim_sm_get_tx_fifo_level(const pio_sim_t *pio, uint8_t sm);
/** RX FIFO occupancy of `sm` (SDK pio_sm_get_rx_fifo_level), 0..cap. */
uint8_t pio_sim_sm_get_rx_fifo_level(const pio_sim_t *pio, uint8_t sm);

/* Sticky FIFO-debug flags (FDEBUG), set on the event and cleared by the host. */
#define PIO_FDEBUG_TXSTALL 0x1U /**< Blocking read from empty TX. */
#define PIO_FDEBUG_TXOVER 0x2U  /**< Host write to full TX. */
#define PIO_FDEBUG_RXUNDER 0x4U /**< Host read from empty RX. */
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

/** A set of PIO blocks clocked in lockstep (and, on RP2350, IRQ-ring linked),
 * optionally sharing one pad set. */
typedef struct {
    pio_sim_t *blk[PIO_SIM_NUM_PIO]; /**< member blocks (blk[0..count-1])          */
    uint8_t count;                   /**< number of member blocks (1..PIO_SIM_NUM_PIO) */
    bool shared;                     /**< blocks share `pads` (pio_sim_group_init_shared) */
    pio_pads_t pads;                 /**< the shared pad set, when `shared` */
} pio_sim_group_t;

/** Initialise a group from `count` (1..PIO_SIM_NUM_PIO) already-initialised
 * blocks with their private pads. This detaches them from any previous
 * shared pads. On RP2350 it also connects the IRQ ring. */
void pio_sim_group_init(pio_sim_group_t *g, pio_sim_t *const *blocks, uint8_t count);

/** Create fresh shared pads and connect the IRQ ring. Blocks retain their
 * output latches and input pipelines. For conflicting initial writes the
 * last block wins. Configure pulls, functions and external drivers after joining. */
void pio_sim_group_init_shared(pio_sim_group_t *g, pio_sim_t *const *blocks, uint8_t count);

/** Advance every block in the group by one system clock (lockstep). */
void pio_sim_group_tick(pio_sim_group_t *g);

/** Advance the whole group by `n` system clocks. */
void pio_sim_group_run(pio_sim_group_t *g, uint64_t n);

/** Start machines across the group in phase. masks[i] selects machines
 * on block i. Equal dividers run in lockstep. */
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

#endif /* PIO_SIM_H */
