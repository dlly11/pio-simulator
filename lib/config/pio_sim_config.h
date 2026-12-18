/* SPDX-License-Identifier: MIT */
/** @file
 * Target selection and compile-time feature gates. Use the same
 * PIO_SIM_PIO_VERSION in every translation unit, including consumers.
 */
#ifndef PIO_SIM_CONFIG_H
#define PIO_SIM_CONFIG_H

#ifndef PIO_SIM_PIO_VERSION
#define PIO_SIM_PIO_VERSION 1 /**< PIO version 0 for RP2040 or 1 for RP2350. */
#endif
#if (PIO_SIM_PIO_VERSION != 0) && (PIO_SIM_PIO_VERSION != 1)
#error "PIO_SIM_PIO_VERSION must be 0 (RP2040) or 1 (RP2350)"
#endif

#define PIO_SIM_HAS_RXFIFO_MOV (PIO_SIM_PIO_VERSION >= 1)   /**< Indexed RX FIFO moves. */
#define PIO_SIM_HAS_IRQ_STATUS (PIO_SIM_PIO_VERSION >= 1)   /**< MOV STATUS from an IRQ. */
#define PIO_SIM_HAS_WAIT_JMPPIN (PIO_SIM_PIO_VERSION >= 1)  /**< WAIT on JMP PIN. */
#define PIO_SIM_HAS_IRQ_PREVNEXT (PIO_SIM_PIO_VERSION >= 1) /**< Neighbouring PIO IRQs. */
#define PIO_SIM_HAS_GPIO_BASE (PIO_SIM_PIO_VERSION >= 1)    /**< Selectable GPIO window. */
#define PIO_SIM_HAS_MOV_PINDIRS (PIO_SIM_PIO_VERSION >= 1)  /**< MOV to directions. */
#define PIO_SIM_HAS_IN_PIN_COUNT (PIO_SIM_PIO_VERSION >= 1) /**< Input pin count. */
#define PIO_SIM_HAS_INTR_IRQ8 (PIO_SIM_PIO_VERSION >= 1)    /**< Eight IRQ sources in INTR. */
#define PIO_SIM_HAS_PAD_ISO (PIO_SIM_PIO_VERSION >= 1)      /**< Pad isolation latches. */
#define PIO_SIM_HAS_FUNCSEL_PIO2 (PIO_SIM_PIO_VERSION >= 1) /**< PIO2 function select. */
#define PIO_SIM_HAS_DMA_MODES (PIO_SIM_PIO_VERSION >= 1)    /**< Extended DMA modes. */

#if PIO_SIM_PIO_VERSION >= 1
#define PIO_SIM_NUM_PIO 3U                  /**< PIO blocks on the chip. */
#define PIO_SIM_DMA_NUM_CHANNELS 16U        /**< DMA channels. */
#define PIO_SIM_DMA_NUM_IRQS 4U             /**< DMA interrupt lines. */
#define PIO_SIM_CLK_SYS_DIV_FRAC_BITS 16U   /**< Fractional width of CLK_SYS_DIV. */
#define PIO_SIM_CLK_SYS_DIV_INT_MAX 0xFFFFU /**< Largest integer part of CLK_SYS_DIV. */
#define PIO_SIM_CLK_SYS_BOOT_POSTDIV1 5U    /**< PLL divider for 150 MHz. */
#define PIO_SIM_XOSC_MAX_HZ 50000000ULL     /**< Maximum crystal frequency in Hz. */
#define PIO_SIM_PLL_SYS_MAX_HZ 150000000ULL /**< Maximum PLL_SYS output in Hz. */
#else
#define PIO_SIM_NUM_PIO 2U                    /**< PIO blocks on the chip. */
#define PIO_SIM_DMA_NUM_CHANNELS 12U          /**< DMA channels. */
#define PIO_SIM_DMA_NUM_IRQS 2U               /**< DMA interrupt lines. */
#define PIO_SIM_CLK_SYS_DIV_FRAC_BITS 8U      /**< Fractional width of CLK_SYS_DIV. */
#define PIO_SIM_CLK_SYS_DIV_INT_MAX 0xFFFFFFU /**< Largest integer part of CLK_SYS_DIV. */
#define PIO_SIM_CLK_SYS_BOOT_POSTDIV1 6U      /**< PLL divider for 125 MHz. */
#define PIO_SIM_XOSC_MAX_HZ 15000000ULL       /**< Maximum crystal frequency in Hz. */
#define PIO_SIM_PLL_SYS_MAX_HZ 133000000ULL   /**< Maximum PLL_SYS output in Hz. */
#endif
#define PIO_SIM_DMA_NUM_TIMERS 4U            /**< Fractional DMA pacing timers. */
#define PIO_SIM_PLL_VCO_MIN_HZ 750000000ULL  /**< Minimum VCO frequency in Hz. */
#define PIO_SIM_PLL_VCO_MAX_HZ 1600000000ULL /**< Maximum VCO frequency in Hz. */

#endif /* PIO_SIM_CONFIG_H */
