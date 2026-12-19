/* SPDX-License-Identifier: MIT */
#include "pio_protocol.h"

bool pio_uart_format_is_valid(const pio_uart_format_t *f)
{
    return f != NULL && f->pin < PIO_SIM_NUM_PINS && f->bit_ticks >= 2U &&
           (uint64_t)f->tolerance * 2U < f->bit_ticks;
}

bool pio_spi_format_is_valid(const pio_spi_format_t *f)
{
    return f != NULL && f->clock_pin < PIO_SIM_NUM_PINS && f->data_pin < PIO_SIM_NUM_PINS &&
           f->clock_pin != f->data_pin && f->mode < 4U && f->half_ticks > f->tolerance &&
           (f->select_pin == UINT8_MAX ||
            (f->select_pin < PIO_SIM_NUM_PINS && f->select_pin != f->data_pin &&
             f->select_pin != f->clock_pin));
}

bool pio_i2c_format_is_valid(const pio_i2c_format_t *f)
{
    return f != NULL && f->clock_pin < PIO_SIM_NUM_PINS && f->data_pin < PIO_SIM_NUM_PINS &&
           f->clock_pin != f->data_pin && f->low_ticks > f->tolerance &&
           f->high_ticks > f->tolerance;
}

bool pio_ws2812_format_is_valid(const pio_ws2812_format_t *f)
{
    return f != NULL && f->pin < PIO_SIM_NUM_PINS && f->reset_min != 0U &&
           f->zero_high > f->tolerance &&
           f->zero_high + (2U * (uint64_t)f->tolerance) < f->one_high &&
           (uint64_t)f->one_high + f->tolerance < f->period;
}
