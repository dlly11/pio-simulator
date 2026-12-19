/* SPDX-License-Identifier: MIT */
/** @file
 * DMA transfers between host memory and PIO FIFOs. One controller can
 * move one element per tick. PIO requests are sampled as levels. Each
 * pacing timer holds one pending request shared by its users. Transfers
 * are atomic, so abort takes effect immediately. Call pio_dma_tick after
 * the PIO tick or use pio_chip_tick to run both.
 */
#ifndef PIO_DMA_H
#define PIO_DMA_H

#include "pio_sim.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Transfer endpoints ────────────────────────────────────────────────────── */

/** Element size, SDK-spelled (enum dma_channel_transfer_size). */
typedef enum {
    DMA_SIZE_8 = 0,  /**< byte transfers     */
    DMA_SIZE_16 = 1, /**< halfword transfers */
    DMA_SIZE_32 = 2, /**< word transfers     */
} pio_dma_size_t;

/** Kind of transfer endpoint an address refers to. */
typedef enum {
    PIO_DMA_ADDR_MEM = 0,     /**< host memory (a real pointer)          */
    PIO_DMA_ADDR_PIO_TXF = 1, /**< a state machine's TX FIFO (write end) */
    PIO_DMA_ADDR_PIO_RXF = 2, /**< a state machine's RX FIFO (read end)  */
} pio_dma_addr_kind_t;

/** A transfer endpoint: host memory or a PIO FIFO of an attached block.
 *  FIFO endpoints never increment; the ring applies to MEM endpoints only. */
typedef struct {
    pio_dma_addr_kind_t kind; /**< which endpoint flavour this address is */
    unsigned char *mem;       /**< Current host memory address.    */
    uint8_t pio_index;        /**< TXF/RXF: index into the attached blocks  */
    uint8_t sm;               /**< TXF/RXF: state-machine index within the block */
    uint8_t byte_offset;      /**< RXF read lane, zero for other endpoints. */
} pio_dma_addr_t;

/** Memory endpoint at `p`. The buffer must outlive every transfer that uses it
 *  (the engine holds the pointer, it does not copy). */
pio_dma_addr_t pio_dma_addr_mem(void *p);
/** TX-FIFO endpoint of state machine `sm` on attached block `pio_index`. */
pio_dma_addr_t pio_dma_addr_txf(uint8_t pio_index, uint8_t sm);
/** RX-FIFO endpoint of state machine `sm` on attached block `pio_index`. */
pio_dma_addr_t pio_dma_addr_rxf(uint8_t pio_index, uint8_t sm);
/** Read a byte at RXF + offset (0..3) or halfword at offset 0 or 2.
 * Offset 3 selects a right-shifted UART byte in bits 31..24. */
pio_dma_addr_t pio_dma_addr_rxf_offset(uint8_t pio_index, uint8_t sm, uint8_t offset);

/* ── TREQ / DREQ numbering (matches the datasheet DREQ table) ──────────────── */

/** Request when the selected TX FIFO has space. */
#define PIO_DMA_DREQ_PIO_TX(pio_index, sm) ((uint8_t)(((pio_index) * 8U) + (sm)))
/** Request when the selected RX FIFO has data. */
#define PIO_DMA_DREQ_PIO_RX(pio_index, sm) ((uint8_t)(((pio_index) * 8U) + 4U + (sm)))
/** Request from fractional timer n. */
#define PIO_DMA_TREQ_TIMER(n) ((uint8_t)(0x3BU + (n)))
#define PIO_DMA_TREQ_FORCE 0x3FU /**< Always ready. */

/** Address change after each transfer, in units of transfer size. */
typedef enum {
    DMA_ADDRESS_UPDATE_NONE = 0,      /**< Fixed endpoint. */
    DMA_ADDRESS_UPDATE_INCREMENT = 1, /**< Advance by one element. */
#if PIO_SIM_HAS_DMA_MODES
    DMA_ADDRESS_UPDATE_INCREMENT_BY_TWO = 2, /**< Skip alternate elements. */
    DMA_ADDRESS_UPDATE_DECREMENT = 3,        /**< Move back by one element. */
#endif
} dma_address_update_type_t;

/** Encode a finite sequence (32-bit count on RP2040, 28-bit on RP2350). */
uint32_t dma_encode_transfer_count(uint32_t count);
#if PIO_SIM_HAS_DMA_MODES
/** Reload count and continue at the current addresses after each sequence. */
uint32_t dma_encode_transfer_count_with_self_trigger(uint32_t count);
/** Run until aborted, without completion interrupts or chaining. */
uint32_t dma_encode_endless_transfer_count(void);
#endif

/** Per-channel CHx_CTRL image; build via pio_dma_channel_get_default_config()
 *  and the channel_config_set_* mutators, not by writing fields directly. */
typedef struct {
    bool high_priority;                     /**< Set via channel_config_set_high_priority */
    pio_dma_size_t data_size;               /**< Set via channel_config_set_transfer_data_size */
    dma_address_update_type_t read_update;  /**< Source stepping mode. */
    dma_address_update_type_t write_update; /**< Destination stepping mode. */
    uint8_t ring_size;                      /**< Set via channel_config_set_ring */
    bool ring_sel;                          /**< private, 2^ring_size-byte-aligned wrap */
    uint8_t chain_to;                       /**< Set via channel_config_set_chain_to */
    uint8_t treq_sel;                       /**< Set via channel_config_set_dreq */
    bool bswap;                             /**< Set via channel_config_set_bswap */
    bool irq_quiet;                         /**< Set via channel_config_set_irq_quiet */
    bool sniff_en;                          /**< Set via channel_config_set_sniff_enable */
} dma_channel_config;

/** Set the source address stepping mode. */
void channel_config_set_read_address_update_type(dma_channel_config *c,
                                                 dma_address_update_type_t mode);
/** Set the destination address stepping mode. */
void channel_config_set_write_address_update_type(dma_channel_config *c,
                                                  dma_address_update_type_t mode);
/** Enable/disable read-address increment (SDK channel_config_set_read_increment). */
void channel_config_set_read_increment(dma_channel_config *c, bool incr);
/** Enable/disable write-address increment (SDK channel_config_set_write_increment). */
void channel_config_set_write_increment(dma_channel_config *c, bool incr);
/** Select a PIO FIFO, timer or PIO_DMA_TREQ_FORCE. An unknown request never fires. */
void channel_config_set_dreq(dma_channel_config *c, uint8_t dreq);
/** Trigger another channel on completion. Chain to self to disable chaining.
 * Invalid channels wrap in normal builds and abort in strict builds. */
void channel_config_set_chain_to(dma_channel_config *c, uint8_t chain_to);
/** Element size 8/16/32-bit (SDK channel_config_set_transfer_data_size;
 *  clamped to DMA_SIZE_32). */
void channel_config_set_transfer_data_size(dma_channel_config *c, pio_dma_size_t size);
/** Ring wrap: `write` selects the address (false = read, true = write) and
 * `size_bits` the 2^size_bits-byte window (0 = none). The hardware RING_SIZE
 * field is 4 bits, so `size_bits` is clamped to 0..15. */
void channel_config_set_ring(dma_channel_config *c, bool write, uint8_t size_bits);
/** Enable/disable per-word byte swap (SDK channel_config_set_bswap; CHx_CTRL BSWAP). */
void channel_config_set_bswap(dma_channel_config *c, bool bswap);
/** IRQ_QUIET: suppress the per-transfer completion IRQ, so only a NULL trigger
 *  raises it (SDK channel_config_set_irq_quiet; CHx_CTRL IRQ_QUIET). */
void channel_config_set_irq_quiet(dma_channel_config *c, bool irq_quiet);
/** High/normal priority for round-robin arbitration (SDK
 *  channel_config_set_high_priority; CHx_CTRL HIGH_PRIORITY). */
void channel_config_set_high_priority(dma_channel_config *c, bool high_priority);
/** Route this channel's data through the CRC sniffer (SDK
 *  channel_config_set_sniff_enable; CHx_CTRL SNIFF_EN). */
void channel_config_set_sniff_enable(dma_channel_config *c, bool sniff_enable);

/* ── Controller ────────────────────────────────────────────────────────────── */

struct pio_dma;
/** Per-channel completion hook (sim extension; no SDK analogue). */
typedef void (*pio_dma_callback_t)(struct pio_dma *d, uint8_t ch, void *ctx);

/** One DMA channel: its CHx_CTRL config, endpoints, run state and hook. */
typedef struct {
    dma_channel_config ctrl;        /**< CHx_CTRL configuration image        */
    pio_dma_addr_t read_addr;       /**< source cursor (CHx_READ_ADDR)       */
    pio_dma_addr_t write_addr;      /**< destination cursor (CHx_WRITE_ADDR) */
    uint32_t trans_count;           /**< transfers remaining in this run       */
    uint8_t count_mode;             /**< Active TRANS_COUNT.MODE, zero on RP2040. */
    uint32_t trans_count_reload;    /**< value a (re)trigger loads             */
    bool en;                        /**< CTRL.EN: channel participates at all  */
    bool busy;                      /**< CTRL.BUSY: a run is in progress       */
    pio_dma_callback_t on_complete; /**< completion hook (sim extension)     */
    void *cb_ctx;                   /**< user context passed to on_complete  */
} pio_dma_channel_t;

/** Sniffer CALC values (SNIFF_CTRL). Seed the accumulator with
 *  pio_dma_sniffer_set_data_accumulator (0xFFFFFFFF for the standard CRC
 *  presets) and read the result with pio_dma_sniffer_get_data_accumulator,
 *  which applies the invert/reverse output options. */
typedef enum {
    PIO_DMA_SNIFF_CRC32 = 0x0,  /**< poly 0x04C11DB7, MSB-first             */
    PIO_DMA_SNIFF_CRC32R = 0x1, /**< reverse each input byte   */
    PIO_DMA_SNIFF_CRC16 = 0x2,  /**< CRC-16-CCITT, poly 0x1021, MSB-first   */
    PIO_DMA_SNIFF_CRC16R = 0x3, /**< reverse each input byte   */
    PIO_DMA_SNIFF_EVEN = 0xE,   /**< 1 if the number of set bits is odd         */
    PIO_DMA_SNIFF_SUM = 0xF,    /**< simple 32-bit summation                */
} pio_dma_sniff_calc_t;

/** Fractional pacing timer. The rate is clk_sys × num / den. */
typedef struct {
    uint16_t num;   /**< Numerator. */
    uint16_t den;   /**< Denominator. Zero disables the timer. */
    uint32_t accum; /**< Current phase. */
    bool credit;    /**< One request pending. */
} pio_dma_timer_t;

/** CRC or checksum accumulator and input/output transforms. */
typedef struct {
    bool en;       /**< Sniffer enabled. */
    uint8_t chan;  /**< Selected DMA channel. */
    uint8_t calc;  /**< Algorithm from pio_dma_sniff_calc_t. */
    bool bswap;    /**< Swap input bytes after any channel swap. */
    bool out_rev;  /**< Reverse the result on read. */
    bool out_inv;  /**< Invert the result on read. */
    uint32_t data; /**< Raw SNIFF_DATA. */
} pio_dma_sniffer_t;

/** The DMA controller: channels, attached PIO blocks, pacing timers, the CRC
 *  sniffer and the INTR/INTE/INTF interrupt image. */
typedef struct pio_dma {
    pio_dma_channel_t ch[PIO_SIM_DMA_NUM_CHANNELS]; /**< the DMA channels */

    /** Attached PIO blocks: index n serves DREQ numbers n*8+…; must match the
     *  FIFO endpoints' pio_index. */
    pio_sim_t *pio[PIO_SIM_NUM_PIO];
    uint8_t pio_count; /**< number of attached PIO blocks */

    pio_dma_timer_t timer[PIO_SIM_DMA_NUM_TIMERS]; /**< Pacing timers. */
    pio_dma_sniffer_t sniff;                       /**< Shared CRC and checksum unit. */

    uint32_t intr;      /**< raw completion flags (W1C)   */
    uint32_t completed; /**< Channels that finished a block on the last DMA tick. */
    uint32_t inte[PIO_SIM_DMA_NUM_IRQS]; /**< per-line enable              */
    uint32_t intf[PIO_SIM_DMA_NUM_IRQS]; /**< per-line force               */
    uint8_t high_next;                   /**< Next high-priority slot within this round. */
    uint8_t rr_next;                     /**< round-robin arbitration seat */
    const pio_sim_group_t *pio_group; /**< Required group for chip DMA, NULL for explicit wiring. */
} pio_dma_t;

/** Attach the controller to `pio_count` PIO blocks (slot n serves the DREQs
 * and FIFO endpoints with pio_index n). These explicit connections follow
 * the blocks across group changes. All channels reset disabled. */
void pio_dma_init(pio_dma_t *d, pio_sim_t *const *pios, uint8_t pio_count);

/** The pico-sdk-shaped default config (returned by value, like
 * dma_channel_get_default_config): 32-bit, increment read, don't increment
 * write, no ring, chain to `ch` itself (none), TREQ_FORCE, normal priority. */
dma_channel_config pio_dma_channel_get_default_config(uint8_t ch);

/** Program a channel and optionally trigger it (SDK dma_channel_configure,
 * with the controller passed explicitly). Enables the channel. Use the
 * dma_encode_* helpers for the count. A narrow FIFO write repeats the byte
 * or halfword across all 32 bits. Only TREQ paces the transfer. Unpaced full
 * TX writes are dropped and empty RX reads return zero, setting FDEBUG.
 * Memory remains caller-owned. Provide valid
 * storage for every address reached, including reverse and repeating runs. */
void pio_dma_channel_configure(pio_dma_t *d, uint8_t ch, const dma_channel_config *c,
                               pio_dma_addr_t write_addr, pio_dma_addr_t read_addr,
                               uint32_t trans_count, bool trigger);
/** Validate indices, endpoint roles, pacing and transfer mode before changing
 * an idle channel. Chip DMA rejects FIFO endpoints and requests from blocks
 * outside the chip group. The caller remains responsible for host buffer bounds. */
bool pio_dma_channel_try_configure(pio_dma_t *d, uint8_t ch, const dma_channel_config *c,
                                   pio_dma_addr_t write_addr, pio_dma_addr_t read_addr,
                                   uint32_t trans_count, bool trigger);

/** CTRL.EN: a disabled channel keeps its state but never transfers. */
void pio_dma_channel_set_enabled(pio_dma_t *d, uint8_t ch, bool en);

/** Trigger enabled, idle channels in the mask without rewinding addresses.
 * A null trigger on a quiet channel signals the end of a chain. */
void pio_dma_start_channel_mask(pio_dma_t *d, uint32_t mask);

/** Stop the selected channels immediately without raising completion IRQs. */
void pio_dma_channel_abort_mask(pio_dma_t *d, uint32_t mask);

/** Abort a single channel `ch` (SDK dma_channel_abort). */
void pio_dma_channel_abort(pio_dma_t *d, uint8_t ch);

/** True while the channel is transferring (CTRL.BUSY). */
bool pio_dma_channel_is_busy(const pio_dma_t *d, uint8_t ch);
/** Live remaining transfer count for `ch` (not the reload value). */
uint32_t pio_dma_channel_get_trans_count(const pio_dma_t *d, uint8_t ch);

/** Per-channel completion hook (sim extension), called whenever the channel's
 * INTR bit is raised (respecting IRQ_QUIET). */
void pio_dma_channel_set_callback(pio_dma_t *d, uint8_t ch, pio_dma_callback_t fn, void *ctx);

/** Move at most one element. A round serves all ready high-priority channels
 * and one normal channel. Returns true if any transfer occurred. */
bool pio_dma_tick(pio_dma_t *d);

/* ── Pacing timers ─────────────────────────────────────────────────────────── */

/** Set a transfer rate of clk_sys times numerator / denominator. Zero denominator disables pacing.
 */
void pio_dma_timer_set_fraction(pio_dma_t *d, uint8_t timer, uint16_t numerator,
                                uint16_t denominator);

/* ── Sniffer (SDK dma_sniffer_*) ───────────────────────────────────────────── */

/** Enable the sniffer on channel `ch` with CRC/checksum `mode`. */
void pio_dma_sniffer_enable(pio_dma_t *d, uint8_t ch, pio_dma_sniff_calc_t mode,
                            bool force_channel_enable);
/** Clear sniffer controls and preserve the accumulator. */
void pio_dma_sniffer_disable(pio_dma_t *d);
/** Reverse element bytes after the channel swap, for the sniffer only. */
void pio_dma_sniffer_set_byte_swap_enabled(pio_dma_t *d, bool swap);
/** Bit-invert the value returned by the accumulator getter (SNIFF_CTRL OUT_INV). */
void pio_dma_sniffer_set_output_invert_enabled(pio_dma_t *d, bool invert);
/** Bit-reverse the value returned by the accumulator getter (SNIFF_CTRL OUT_REV). */
void pio_dma_sniffer_set_output_reverse_enabled(pio_dma_t *d, bool reverse);
/** Seed the sniff accumulator (SNIFF_DATA), e.g. a CRC preload. */
void pio_dma_sniffer_set_data_accumulator(pio_dma_t *d, uint32_t seed_value);
/** SNIFF_DATA with the invert/reverse output options applied. */
uint32_t pio_dma_sniffer_get_data_accumulator(const pio_dma_t *d);

/* ── Interrupts (SDK dma_irqn_*) ───────────────────────────────────────────── */

/** Enable/disable channel `ch`'s completion IRQ on system line `irq_index`
 * (INTE). Toggle-with-bool, matching dma_irqn_set_channel_enabled. */
void pio_dma_irqn_set_channel_enabled(pio_dma_t *d, uint8_t irq_index, uint8_t ch, bool enabled);
/** Same for every channel in `channel_mask` (dma_irqn_set_channel_mask_enabled). */
void pio_dma_irqn_set_channel_mask_enabled(pio_dma_t *d, uint8_t irq_index, uint32_t channel_mask,
                                           bool enabled);
/** INTS bit for `ch` on line `irq_index` (dma_irqn_get_channel_status). */
bool pio_dma_irqn_get_channel_status(const pio_dma_t *d, uint8_t irq_index, uint8_t ch);
/** Clear the shared channel flag on a valid IRQ line. Invalid lines are
 * ignored in normal builds and abort in strict builds. */
void pio_dma_irqn_acknowledge_channel(pio_dma_t *d, uint8_t irq_index, uint8_t ch);

/** Raw completion flags, INTR (sim extension read-back). */
uint32_t pio_dma_get_intr(const pio_dma_t *d);
/** Line status, INTS = (INTR & INTE) | INTF (sim extension read-back). */
uint32_t pio_dma_get_ints(const pio_dma_t *d, uint8_t irq_index);
/** INTE / INTF register read-back for `irq_index` (sim extensions). */
uint32_t pio_dma_get_inte(const pio_dma_t *d, uint8_t irq_index);
/** INTF force register read-back for `irq_index` (sim extension). */
uint32_t pio_dma_get_intf(const pio_dma_t *d, uint8_t irq_index);
/** Force (or clear) channel `ch`'s IRQ on line `irq_index`, the INTF path. Sim
 * extension: the SDK exposes no DMA force helper. */
void pio_dma_irqn_force_channel(pio_dma_t *d, uint8_t irq_index, uint8_t ch, bool on);

#ifdef __cplusplus
}
#endif

#endif /* PIO_DMA_H */
