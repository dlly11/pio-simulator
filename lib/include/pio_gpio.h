/* SPDX-License-Identifier: MIT */
/** @file
 * Digital pad controls, GPIO function selection and overrides.
 * Pins use absolute GPIO numbers. Attached blocks share the same pads.
 * The model stores drive strength, slew and Schmitt settings for readback.
 */

#ifndef PIO_GPIO_H
#define PIO_GPIO_H

#include "pio_sim.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** GPIO function selection. PIO functions map to the corresponding owner
 * slot. Use pio_sim_gpio_set_periph_output for other peripherals. */
typedef enum {
#if PIO_SIM_HAS_FUNCSEL_PIO2
    PIO_GPIO_FUNC_HSTX = 0, /**< High-speed transmitter on RP2350. */
#endif
    PIO_GPIO_FUNC_SPI = 1,  /**< SPI. */
    PIO_GPIO_FUNC_UART = 2, /**< UART. */
    PIO_GPIO_FUNC_I2C = 3,  /**< I²C. */
    PIO_GPIO_FUNC_PWM = 4,  /**< PWM. */
    PIO_GPIO_FUNC_SIO = 5,  /**< Single-cycle IO. */
    PIO_GPIO_FUNC_PIO0 = 6, /**< First PIO block. */
    PIO_GPIO_FUNC_PIO1 = 7, /**< Second PIO block. */
#if PIO_SIM_HAS_FUNCSEL_PIO2
    PIO_GPIO_FUNC_PIO2 = 8,      /**< Third PIO block on RP2350. */
    PIO_GPIO_FUNC_GPCK = 9,      /**< Clock input or output. */
    PIO_GPIO_FUNC_USB = 10,      /**< USB. */
    PIO_GPIO_FUNC_UART_AUX = 11, /**< Auxiliary UART function on RP2350. */
#else
    PIO_GPIO_FUNC_GPCK = 8, /**< Clock input or output. */
    PIO_GPIO_FUNC_USB = 9,  /**< USB. */
#endif
    PIO_GPIO_FUNC_NULL = 0x1F,           /**< Disconnect the output mux. */
    PIO_GPIO_FUNC_LEGACY_ANY_PIO = 0xFF, /**< Accept writes from any PIO (simulator default). */
} pio_gpio_func_t;

/** IO_BANK0 GPIOx_CTRL OUTOVER/OEOVER/INOVER encoding. */
typedef enum {
    PIO_GPIO_OVERRIDE_NORMAL = 0, /**< Pass through. */
    PIO_GPIO_OVERRIDE_INVERT = 1, /**< Invert the signal. */
    PIO_GPIO_OVERRIDE_LOW = 2,    /**< Force low. */
    PIO_GPIO_OVERRIDE_HIGH = 3,   /**< Force high. */
} pio_gpio_override_t;

/** Configure a physical pin for this PIO as the SDK's pio_gpio_init does.
 * Enables input, clears output-disable and overrides, selects the owning
 * PIO, releases RP2350 isolation and preserves pull settings. */
bool pio_sim_gpio_init(pio_sim_t *pio, uint8_t pin);
/** Change only FUNCSEL. Inputs remain visible regardless of the selected function. */
void pio_sim_gpio_set_function(pio_sim_t *pio, uint8_t pin, pio_gpio_func_t f);
/** Read back the FUNCSEL currently routed to `pin`. */
pio_gpio_func_t pio_sim_gpio_get_function(const pio_sim_t *pio, uint8_t pin);

/** Output/OE/input overrides at the mux boundary (GPIOx_CTRL OUTOVER/OEOVER/
 * INOVER). OEOVER_HIGH can drive a pad even with no function output; INOVER
 * applies before the input synchroniser. */
void pio_sim_gpio_set_outover(pio_sim_t *pio, uint8_t pin, pio_gpio_override_t o);
/** As pio_sim_gpio_set_outover, but for the OEOVER field. */
void pio_sim_gpio_set_oeover(pio_sim_t *pio, uint8_t pin, pio_gpio_override_t o);
/** As pio_sim_gpio_set_outover, but for the INOVER field. */
void pio_sim_gpio_set_inover(pio_sim_t *pio, uint8_t pin, pio_gpio_override_t o);

/** Read back the override configured above for `pin`. */
pio_gpio_override_t pio_sim_gpio_get_outover(const pio_sim_t *pio, uint8_t pin);
/** As pio_sim_gpio_get_outover, but for the OEOVER field. */
pio_gpio_override_t pio_sim_gpio_get_oeover(const pio_sim_t *pio, uint8_t pin);
/** As pio_sim_gpio_get_outover, but for the INOVER field. */
pio_gpio_override_t pio_sim_gpio_get_inover(const pio_sim_t *pio, uint8_t pin);

/** Output of the currently selected non-PIO peripheral (SIO, UART, PWM…) on
 * `pin`: reaches the pad only while the pin's FUNCSEL selects a non-PIO
 * function. Models an on-chip driver; for an off-chip device on the wire use
 * pio_sim_set_pin / pio_sim_release_pin. */
void pio_sim_gpio_set_periph_output(pio_sim_t *pio, uint8_t pin, bool oe, bool level);
/** Read back the peripheral output set above (either pointer may be NULL). */
void pio_sim_gpio_get_periph_output(const pio_sim_t *pio, uint8_t pin, bool *oe, bool *level);

/* ── Pad registers (PADS_BANK0) ────────────────────────────────────────────── */

/** Input enable: while false the PIO logic reads the pin as 0 (the host-side
 * pio_sim_get_pin still returns the true wire level). Reset: enabled. */
void pio_sim_pad_set_input_enable(pio_sim_t *pio, uint8_t pin, bool ie);
/** Read back the input-enable (IE) bit set above for `pin`. */
bool pio_sim_pad_get_input_enable(const pio_sim_t *pio, uint8_t pin);

/** Output disable: while true the chip never drives the pad, whatever the mux
 * or the SMs ask for; external drive and pulls still apply. Reset: off. */
void pio_sim_pad_set_output_disable(pio_sim_t *pio, uint8_t pin, bool od);
/** Read back the output-disable (OD) bit set above for `pin`. */
bool pio_sim_pad_get_output_disable(const pio_sim_t *pio, uint8_t pin);

/** Set the pull-up and pull-down. Both enabled selects bus keeper mode
 * (RP2040 §2.19.4.1, RP2350 §9.6.1). Floating pins read low. */
void pio_sim_pad_set_pulls(pio_sim_t *pio, uint8_t pin, bool up, bool down);
/** Read back the pull configuration set above (either pointer may be NULL). */
void pio_sim_pad_get_pulls(const pio_sim_t *pio, uint8_t pin, bool *up, bool *down);

/** Analog pad config, stored for read-back only, with no digital effect.
 * `drive` is the DRIVE field code (0=2mA, 1=4mA, 2=8mA, 3=12mA). */
void pio_sim_pad_set_drive(pio_sim_t *pio, uint8_t pin, uint8_t drive);
/** Store the SLEWFAST bit for `pin` (analog, read-back only, no digital effect). */
void pio_sim_pad_set_slew_fast(pio_sim_t *pio, uint8_t pin, bool fast);
/** Store the SCHMITT bit for `pin` (analog, read-back only, no digital effect). */
void pio_sim_pad_set_schmitt(pio_sim_t *pio, uint8_t pin, bool enable);
/** Read back the DRIVE field code set above for `pin` (0=2mA…3=12mA). */
uint8_t pio_sim_pad_get_drive(const pio_sim_t *pio, uint8_t pin);
/** Read back the SLEWFAST bit set above for `pin`. */
bool pio_sim_pad_get_slew_fast(const pio_sim_t *pio, uint8_t pin);
/** Read back the SCHMITT bit set above for `pin`. */
bool pio_sim_pad_get_schmitt(const pio_sim_t *pio, uint8_t pin);

#if PIO_SIM_HAS_PAD_ISO
/** Latch output drive, pulls and input enable until ISO clears.
 * The input signal itself remains live (RP2350 §9.7). */
void pio_sim_pad_set_iso(pio_sim_t *pio, uint8_t pin, bool iso);
/** Read back the RP2350 pad-isolation latch (see pio_sim_pad_set_iso). */
bool pio_sim_pad_get_iso(const pio_sim_t *pio, uint8_t pin);
#endif

/** Restore power-on pad controls without changing the function mux.
 * Both targets enable pull-downs and Schmitt triggers at 4 mA drive.
 * RP2040 enables input. RP2350 disables input and isolates the pads. */
void pio_sim_pads_reset_hw(pio_sim_t *pio);

#ifdef __cplusplus
}
#endif

#endif /* PIO_GPIO_H */
