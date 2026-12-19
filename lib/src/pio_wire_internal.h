/* SPDX-License-Identifier: MIT */
#ifndef PIO_WIRE_INTERNAL_H
#define PIO_WIRE_INTERNAL_H
#include "pio_protocol.h"

static inline uint8_t wire_spi_shift(const pio_spi_format_t *format, uint8_t bit)
{
    return format->lsb_first ? bit : (uint8_t)(7U - bit);
}

static inline bool wire_level(uint64_t pins, uint8_t pin)
{
    return (pins & (UINT64_C(1) << pin)) != 0U;
}

static inline pio_wire_result_t wire_problem(pio_wire_status_t status, uint64_t tick, size_t item,
                                             uint8_t bit)
{
    return (pio_wire_result_t){.status = status, .tick = tick, .item = item, .bit = bit};
}

static inline pio_wire_result_t wire_status(pio_wire_status_t status)
{
    return wire_problem(status, 0, SIZE_MAX, UINT8_MAX);
}

static inline bool wire_within(uint64_t duration, uint64_t nominal, uint32_t tolerance)
{
    return duration >= nominal - tolerance && duration <= nominal + tolerance;
}

static inline pio_wire_result_t wire_timing(uint64_t tick, size_t item, uint8_t bit,
                                            uint64_t measured, uint64_t nominal, uint32_t tolerance)
{
    pio_wire_result_t result = wire_problem(PIO_WIRE_TIMING, tick, item, bit);
    result.minimum = nominal - tolerance;
    result.maximum = nominal + tolerance;
    result.measured = measured;
    return result;
}

static inline pio_wire_result_t wire_success(size_t count, uint64_t tick)
{
    pio_wire_result_t result = wire_status(PIO_WIRE_OK);
    result.count = count;
    result.tick = tick;
    return result;
}

pio_wire_result_t wire_check_trace(pio_wire_trace_t input);
#endif
