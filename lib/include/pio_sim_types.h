/* SPDX-License-Identifier: MIT */
/** @file
 * PIO configuration, status and instance storage. Use pio_sm_config and the
 * enums to configure machines. The FIFO, machine, pad, block and group layouts
 * are exposed for allocation. Their internal fields can change between versions.
 */
#ifndef PIO_SIM_TYPES_H
#define PIO_SIM_TYPES_H

#include "pio_sim_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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

/** OSR/ISR shift direction: left shifts MSB-first, right shifts LSB-first. */
typedef enum {
    PIO_SHIFT_LEFT = 0,  /**< MSB first */
    PIO_SHIFT_RIGHT = 1, /**< LSB first */
} pio_shift_dir_t;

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

/** FIFO layout. RP2350 indexed modes retain four TX words and replace the RX queue. */
typedef enum {
    PIO_FIFO_JOIN_NONE = 0,      /**< Four words per queue. */
    PIO_FIFO_JOIN_TX = 1,        /**< Eight TX words. RX disabled. */
    PIO_FIFO_JOIN_RX = 2,        /**< Eight RX words. TX disabled. */
    PIO_FIFO_JOIN_RX_PUT = 3,    /**< RP2350 SM writes indexed slots, host reads. */
    PIO_FIFO_JOIN_RX_GET = 4,    /**< RP2350 host writes indexed slots, SM reads. */
    PIO_FIFO_JOIN_RX_PUTGET = 5, /**< RP2350 SM reads and writes private slots. */
} pio_fifo_join_t;

/** Caller-owned configuration. Pin bases use positions in the 32-pin window.
 * Start with pio_get_default_sm_config and apply with pio_sim_sm_try_init. */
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
    bool sideset_pindirs;       /**< side-set controls pin directions */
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

/* Internal storage for stack allocation. Keep initialised blocks and groups
 * at stable addresses. Use the accessors and snapshot API for observations. */

/** A single PIO TX or RX FIFO: a circular buffer of up to 8 32-bit words. */
typedef struct {
    uint32_t buf[PIO_SIM_FIFO_MAX]; /**< word storage (ring buffer)             */
    uint8_t head;                   /**< index of the next slot to write (put)  */
    uint8_t tail;                   /**< index of the next word to read (get)   */
    uint8_t count;                  /**< words currently queued (0..cap)        */
    uint8_t cap;                    /**< 0, PIO_SIM_FIFO_DEPTH, or PIO_SIM_FIFO_MAX (joined) */
} pio_fifo_t;

/** Execution state of one state machine. Treat fields as read-only. */
typedef struct {
    pio_sm_config config; /**< Configuration applied by the host. */
    bool enabled;         /**< Fetch instructions on clock enables. */
    uint8_t pc;           /**< Program counter. */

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
     * blocks of a shared group). Resolution uses the latched outputs of each block. */
    struct pio_sim *owners[PIO_SIM_NUM_PIO];
    uint8_t owner_count; /**< Slot limit. A vacated FUNCSEL slot has a NULL owner. */
} pio_pads_t;

struct pio_sim_snapshot;
struct pio_stimulus;
struct pio_sim_group;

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
    bool inputs_applied;   /**< The current cycle no longer accepts scheduled inputs. */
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

    pio_pads_t pads_embedded; /**< this block's own pad set (default target of pads) */
    pio_pads_t *pads;         /**< active pad set (embedded, or a shared group's)    */

#if PIO_SIM_HAS_GPIO_BASE
    /** Offset of the state machines’ 32-pin window. */
    uint8_t gpio_base;
#endif

    void (*on_tick)(struct pio_sim *pio, void *ctx); /**< per-tick device callback (or NULL) */
    void *device_ctx;                                /**< opaque context passed to on_tick   */

    void (*on_insn)(const struct pio_sim *pio, uint8_t sm, uint8_t pc, uint16_t insn,
                    void *ctx); /**< per-committed-instruction trace callback (or NULL) */
    void *trace_ctx;            /**< opaque context passed to on_insn                   */

    void (*on_cycle)(const struct pio_sim_snapshot *, void *); /**< Per-clock observer. */
    void *cycle_ctx;                                           /**< Observer context. */
    const struct pio_stimulus *events;                         /**< Next external pin transition. */
    size_t event_count; /**< Number of scheduled transitions left. */

    uint64_t cycle; /**< system clocks elapsed */

    /** Fetches outside allocated or explicitly loaded instruction memory. */
    uint64_t unwritten_fetches;

#if PIO_SIM_HAS_IRQ_PREVNEXT
    struct pio_sim *irq_prev; /**< `prev`-addressed neighbouring PIO (or NULL) */
    struct pio_sim *irq_next; /**< `next`-addressed neighbouring PIO (or NULL) */
#endif
    struct pio_sim_group *group; /**< Current clock group, or NULL for a standalone block. */
#if PIO_SIM_NUM_PIO > 2
    uint64_t peer_levels; /**< Latest levels from the other two blocks on shared pads. */
    uint64_t peer_dirs;   /**< Latest directions from the other two blocks on shared pads. */
#endif
} pio_sim_t;

/** A set of PIO blocks clocked in lockstep (and, on RP2350, IRQ-ring linked),
 * optionally sharing one pad set. */
typedef struct pio_sim_group {
    pio_sim_t *blk[PIO_SIM_NUM_PIO]; /**< member blocks (blk[0..count-1])          */
    uint8_t count;                   /**< Number of members. Zero after the last block leaves. */
    bool shared;                     /**< blocks share `pads` (pio_sim_group_init_shared) */
    pio_pads_t pads;                 /**< the shared pad set, when `shared` */
} pio_sim_group_t;

#ifdef __cplusplus
}
#endif

#endif /* PIO_SIM_TYPES_H */
