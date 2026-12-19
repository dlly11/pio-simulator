/* SPDX-License-Identifier: MIT */
/** @file
 * Build 16-bit PIO instructions. Use PIO_MOV_DST_* for MOV and
 * PIO_OUT_DST_* for OUT, as the destination fields differ.
 * Combine an instruction with side-set and delay bits using bitwise OR.
 */
#ifndef PIO_ENCODE_H
#define PIO_ENCODE_H

#include "pio_sim_config.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Encode up to 31 delay cycles. Reserve the upper field bits for side-set. */
uint16_t pio_sim_encode_delay(uint8_t cycles);
/** Encode 1 to 5 mandatory side-set data bits. An invalid width returns zero. */
uint16_t pio_sim_encode_sideset(uint8_t bits, uint8_t value);
/** Encode 1 to 4 optional data bits plus enable. An invalid width returns zero. */
uint16_t pio_sim_encode_sideset_opt(uint8_t bits, uint8_t value);
/** Encode a JMP to `addr` under `condition` (SDK pio_encode_jmp). */
uint16_t pio_sim_encode_jmp(uint8_t condition, uint8_t addr);
/** Encode a SET of `dest` to the 5-bit `value` (SDK pio_encode_set). */
uint16_t pio_sim_encode_set(uint8_t dest, uint8_t value);
/** Encode an OUT of `count` bits to `dest` (SDK pio_encode_out). */
uint16_t pio_sim_encode_out(uint8_t dest, uint8_t count);
/** Encode an IN of `count` bits from `src` (SDK pio_encode_in). */
uint16_t pio_sim_encode_in(uint8_t src, uint8_t count);
/** Encode a PUSH (SDK pio_encode_push): `if_full` conditions on the threshold,
 * `block` stalls on a full RX FIFO. */
uint16_t pio_sim_encode_push(bool if_full, bool block);
/** Encode a PULL (SDK pio_encode_pull): `if_empty` conditions on the threshold,
 * `block` stalls on an empty TX FIFO. */
uint16_t pio_sim_encode_pull(bool if_empty, bool block);
/** Encode a MOV of `src` to `dest` applying `op` (none/invert/reverse; SDK
 * pio_encode_mov and its _not / _reverse variants). */
uint16_t pio_sim_encode_mov(uint8_t dest, uint8_t op, uint8_t src);
#if PIO_SIM_HAS_RXFIFO_MOV
/* RP2350 indexed RX-FIFO moves. `_y` forms take the index from scratch register
 * Y (low 2 bits); the others use the literal `index` (0..3). */
/** Encode `mov rxfifo[index], isr` (RP2350 indexed RX-FIFO put). */
uint16_t pio_sim_encode_mov_to_rxfifo(uint8_t index);
/** Encode `mov osr, rxfifo[index]` (RP2350 indexed RX-FIFO get). */
uint16_t pio_sim_encode_mov_from_rxfifo(uint8_t index);
/** As pio_sim_encode_mov_to_rxfifo, but the index comes from scratch register Y. */
uint16_t pio_sim_encode_mov_to_rxfifo_y(void);
/** As pio_sim_encode_mov_from_rxfifo, but the index comes from scratch register Y. */
uint16_t pio_sim_encode_mov_from_rxfifo_y(void);
#endif
/** Encode an IRQ set/clear of flag `index` (SDK pio_encode_irq_set /
 * _irq_clear / _irq_wait): `clear` clears the flag, `wait` blocks until it
 * clears again. */
uint16_t pio_sim_encode_irq(bool clear, bool wait, uint8_t index);
/** IRQ with the index made SM-relative (the `rel` form): the low two bits of
 * `index` have the SM number added (mod 4) at execution time. */
uint16_t pio_sim_encode_irq_rel(bool clear, bool wait, uint8_t index);
/** Encode a raw WAIT for `polarity` on `source` (GPIO/PIN/IRQ) at `index`.
 * For GPIO, pass a position in the block's 32-pin window. */
uint16_t pio_sim_encode_wait(uint8_t polarity, uint8_t source, uint8_t index);
/** WAIT on an SM-relative IRQ index (`wait <pol> irq <index> rel`). */
uint16_t pio_sim_encode_wait_irq_rel(uint8_t polarity, uint8_t index);
#if PIO_SIM_HAS_WAIT_JMPPIN
/** RP2350: WAIT on the JMP pin (PINCTRL jmp_pin) plus `index` (`wait <pol>
 * jmppin` or `wait <pol> jmppin + <index>`). */
uint16_t pio_sim_encode_wait_jmppin(uint8_t polarity, uint8_t index);
#endif
/** Encode a NOP (SDK pio_encode_nop): assembles as `mov y, y`. */
uint16_t pio_sim_encode_nop(void);

/* Instruction encodings. */
#define PIO_OP_JMP 0U      /**< JMP opcode. */
#define PIO_OP_WAIT 1U     /**< WAIT opcode. */
#define PIO_OP_IN 2U       /**< IN opcode. */
#define PIO_OP_OUT 3U      /**< OUT opcode. */
#define PIO_OP_PUSHPULL 4U /**< PUSH, PULL or indexed RX move opcode. */
#define PIO_OP_MOV 5U      /**< MOV opcode. */
#define PIO_OP_IRQ 6U      /**< IRQ opcode. */
#define PIO_OP_SET 7U      /**< SET opcode. */

/* JMP conditions */
#define PIO_COND_ALWAYS 0U  /**< Unconditional jump. */
#define PIO_COND_NOTX 1U    /**< Jump if X is zero. */
#define PIO_COND_XDEC 2U    /**< Test X before decrementing it. */
#define PIO_COND_NOTY 3U    /**< Jump if Y is zero. */
#define PIO_COND_YDEC 4U    /**< Test Y before decrementing it. */
#define PIO_COND_XNEY 5U    /**< Jump if X differs from Y. */
#define PIO_COND_PIN 6U     /**< Jump if the JMP pin is high. */
#define PIO_COND_NOTOSRE 7U /**< Jump if OSR has bits left. */

/* IN sources / OUT-MOV-SET destinations (subset shared encodings) */
#define PIO_SRC_PINS 0U   /**< Read pins. */
#define PIO_SRC_X 1U      /**< Read scratch X. */
#define PIO_SRC_Y 2U      /**< Read scratch Y. */
#define PIO_SRC_NULL 3U   /**< Read zero. */
#define PIO_SRC_STATUS 5U /**< Read status. */
#define PIO_SRC_ISR 6U    /**< Read ISR. */
#define PIO_SRC_OSR 7U    /**< Read OSR. */

/* Generic destination aliases (OUT/SET numbering); kept for compatibility.
 * OUT and MOV number some destinations differently; use the per-instruction
 * families below where the instruction matters. */
#define PIO_DST_PINS 0U    /**< Destination for pin values. */
#define PIO_DST_X 1U       /**< Destination for scratch X. */
#define PIO_DST_Y 2U       /**< Destination for scratch Y. */
#define PIO_DST_NULL 3U    /**< Destination for discarded bits. */
#define PIO_DST_PINDIRS 4U /**< Destination for pin directions. */
#define PIO_DST_EXEC 4U    /**< MOV alias for an injected instruction. */
#define PIO_DST_PC 5U      /**< Destination for the program counter. */
#define PIO_DST_ISR 6U     /**< Destination for ISR. */
#define PIO_DST_OSR 7U     /**< MOV alias for OSR. */

/* OUT instruction destinations. */
#define PIO_OUT_DST_PINS 0U    /**< OUT to pin values. */
#define PIO_OUT_DST_X 1U       /**< OUT to scratch X. */
#define PIO_OUT_DST_Y 2U       /**< OUT to scratch Y. */
#define PIO_OUT_DST_NULL 3U    /**< Discard the shifted bits. */
#define PIO_OUT_DST_PINDIRS 4U /**< OUT to pin directions. */
#define PIO_OUT_DST_PC 5U      /**< OUT to the program counter. */
#define PIO_OUT_DST_ISR 6U     /**< OUT to ISR. */
#define PIO_OUT_DST_EXEC 7U    /**< OUT to an injected instruction. */

/* MOV instruction destinations (PINDIRS is RP2350-only; EXEC differs from OUT). */
#define PIO_MOV_DST_PINS 0U    /**< MOV to pin values. */
#define PIO_MOV_DST_X 1U       /**< MOV to scratch X. */
#define PIO_MOV_DST_Y 2U       /**< MOV to scratch Y. */
#define PIO_MOV_DST_PINDIRS 3U /**< MOV to directions on RP2350. */
#define PIO_MOV_DST_EXEC 4U    /**< MOV to an injected instruction. */
#define PIO_MOV_DST_PC 5U      /**< MOV to the program counter. */
#define PIO_MOV_DST_ISR 6U     /**< MOV to ISR. */
#define PIO_MOV_DST_OSR 7U     /**< MOV to OSR. */

#if PIO_SIM_HAS_RXFIFO_MOV
/* Indexed RX-FIFO MOV operand bits (RP2350; shares the PUSH/PULL opcode).
 * Plain PUSH/PULL encode operand bit 4 as 0, so it discriminates the two. */
#define PIO_MOV_RXFIFO_BIT 0x10U /**< Select indexed RX storage. */
#define PIO_MOV_RXFIFO_GET 0x80U /**< Read a slot into OSR. */
#define PIO_MOV_RXFIFO_IDX 0x08U /**< Use a literal slot index. */
#endif

/* WAIT sources */
#define PIO_WAIT_GPIO 0U   /**< GPIO in the current window. */
#define PIO_WAIT_PIN 1U    /**< GPIO relative to IN base. */
#define PIO_WAIT_IRQ 2U    /**< IRQ flag. */
#define PIO_WAIT_JMPPIN 3U /**< RP2350 JMP pin plus offset. */

/* IRQ / WAIT-IRQ index field, bits [4:3] select the addressing mode; bits [2:0]
 * are the IRQ flag index.
 *   0x00 = this PIO    0x10 = SM-relative    0x08 = previous PIO    0x18 = next PIO
 * prev/next address a neighbouring PIO block, linked via pio_sim_set_irq_neighbors
 * or pio_sim_group_init; an unlinked direction has no effect. */
#define PIO_IRQ_MODE_MASK 0x18U /**< IRQ addressing bits. */
#define PIO_IRQ_REL 0x10U       /**< Add the SM index modulo four. */
#define PIO_IRQ_PREV 0x08U      /**< Previous PIO on RP2350. */
#define PIO_IRQ_NEXT 0x18U      /**< Next PIO on RP2350. */

/* MOV operations */
#define PIO_MOV_NONE 0U    /**< Copy the source. */
#define PIO_MOV_INVERT 1U  /**< Invert every bit. */
#define PIO_MOV_REVERSE 2U /**< Reverse the order of all 32 bits. */

#ifdef __cplusplus
}
#endif

#endif /* PIO_ENCODE_H */
