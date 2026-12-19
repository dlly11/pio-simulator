/* SPDX-License-Identifier: MIT */
/** @file
 * System clock model for converting ticks to elapsed time.
 * Clock limits follow RP2040 §2.16 and §2.18, RP2350 §8.2 and §8.6. CLK_SYS_DIV is 24.8 on
 * RP2040 and 16.16 on RP2350. Every simulator tick remains one system clock.
 */
#ifndef PIO_CLK_H
#define PIO_CLK_H

#include "pio_sim_config.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** XOSC → PLL_SYS → clk_sys clock-tree configuration. */
typedef struct {
    uint64_t xosc_hz;         /**< crystal frequency (typically 12 MHz) */
    uint16_t pll_refdiv;      /**< reference divider, 1..63 */
    uint16_t pll_fbdiv;       /**< feedback divider, 16..320 */
    uint8_t pll_postdiv1;     /**< post divider 1, 1..7 */
    uint8_t pll_postdiv2;     /**< post divider 2, 1..7 */
    uint32_t clksys_div_int;  /**< clk_sys divider ≥ 1. RP2040 requires 1 or ≥ 2. */
    uint32_t clksys_div_frac; /**< fractional part: /256ths (RP2040, 8-bit)
                               * or /65536ths (RP2350, 16-bit) */
    bool bypass_pll;          /**< clk_sys sourced from XOSC directly */
} pio_clk_tree_t;

/** Validation result for a pio_clk_tree_t. */
typedef enum {
    PIO_CLK_OK = 0,            /**< configuration is legal */
    PIO_CLK_ERR_XOSC_RANGE,    /**< Crystal outside the chip range. */
    PIO_CLK_ERR_REFDIV_RANGE,  /**< refdiv outside 1..63 or FREF < 5 MHz */
    PIO_CLK_ERR_FBDIV_RANGE,   /**< fbdiv outside 16..320 */
    PIO_CLK_ERR_VCO_RANGE,     /**< VCO outside the per-chip min..1600 MHz */
    PIO_CLK_ERR_POSTDIV_RANGE, /**< postdiv1/2 outside 1..7 */
    PIO_CLK_ERR_DIV_RANGE,     /**< Unsupported clk_sys divider. */
    PIO_CLK_ERR_SYS_RANGE,     /**< PLL_SYS output exceeds the clock generator limit. */
} pio_clk_err_t;

/** The chip's boot-firmware default tree: 12 MHz crystal, PLL_SYS at
 * 125 MHz (RP2040: 12×125/6/2) or 150 MHz (RP2350: 12×125/5/2), divider 1. */
void pio_clk_init_default(pio_clk_tree_t *t);

/** Validate every field against the datasheet ranges. */
pio_clk_err_t pio_clk_validate(const pio_clk_tree_t *t);

/** Update the PLL only if the resulting tree passes validation. */
pio_clk_err_t pio_clk_configure_pll(pio_clk_tree_t *t, uint16_t refdiv, uint16_t fbdiv,
                                    uint8_t postdiv1, uint8_t postdiv2);

/** VCO frequency in Hz rounded to nearest. A zero refdiv returns zero. */
uint64_t pio_clk_vco_hz(const pio_clk_tree_t *t);

/** System clock in Hz, rounded to nearest. Invalid trees return zero.
 * Use pio_clk_validate to distinguish a valid frequency below 0.5 Hz. */
uint64_t pio_clk_sys_hz(const pio_clk_tree_t *t);

/** Convert ticks to nanoseconds using the full clock ratio. Round to nearest.
 * All time conversions return zero on invalid trees and saturate at UINT64_MAX. */
uint64_t pio_clk_ticks_to_ns(const pio_clk_tree_t *t, uint64_t ticks);
/** Convert ticks to microseconds, rounded to nearest. */
uint64_t pio_clk_ticks_to_us(const pio_clk_tree_t *t, uint64_t ticks);
/** Ticks needed to cover a nanosecond duration, rounded up. */
uint64_t pio_clk_ns_to_ticks(const pio_clk_tree_t *t, uint64_t ns);
/** Ticks needed to cover a microsecond duration, rounded up. */
uint64_t pio_clk_us_to_ticks(const pio_clk_tree_t *t, uint64_t us);

#ifdef __cplusplus
}
#endif

#endif /* PIO_CLK_H */
