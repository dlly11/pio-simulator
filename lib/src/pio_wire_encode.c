/* SPDX-License-Identifier: MIT */
#include "pio_wire_internal.h"

/* Prove every array index and event time fits before writing the first
 * event. A stimulus at UINT64_MAX would never have an observable end. */
static pio_wire_result_t prepare(pio_wire_buffer_t out, const void *data, size_t n,
                                 size_t fixed_events, size_t events_per_item, uint64_t fixed_ticks,
                                 uint64_t ticks_per_item)
{
    if (data == NULL || n == 0U || (out.events == NULL && out.capacity != 0U)) {
        return wire_status(PIO_WIRE_INVALID);
    }
    if (n > (SIZE_MAX / sizeof *out.events - fixed_events) / events_per_item ||
        out.start >= UINT64_MAX - fixed_ticks ||
        n > (UINT64_MAX - 1U - out.start - fixed_ticks) / ticks_per_item) {
        return wire_status(PIO_WIRE_RANGE);
    }
    size_t required = fixed_events + (n * events_per_item);
    pio_wire_result_t result =
        wire_success(required, out.start + fixed_ticks + (n * ticks_per_item));
    if (out.events != NULL && out.capacity < required) {
        result.status = PIO_WIRE_NO_SPACE;
    }
    return result;
}

static pio_stimulus_t drive(uint64_t cycle, uint8_t pin, bool high)
{
    return (pio_stimulus_t){cycle, pin, high ? PIO_DRIVE_HIGH : PIO_DRIVE_LOW};
}

pio_wire_result_t pio_uart_encode(const pio_uart_format_t *format, const uint8_t *data,
                                  size_t count, pio_wire_buffer_t output)
{
    if (!pio_uart_format_is_valid(format)) {
        return wire_status(PIO_WIRE_INVALID);
    }
    uint64_t period = format->bit_ticks;
    pio_wire_result_t result = prepare(output, data, count, 2, 10, period, 10U * period);
    pio_stimulus_t *event = output.events;
    if (result.status != PIO_WIRE_OK || event == NULL) {
        return result;
    }
    uint64_t t = output.start;
    *event++ = drive(t, format->pin, true);
    for (size_t i = 0; i < count; i++) {
        t += period;
        *event++ = drive(t, format->pin, false);
        for (unsigned b = 0; b < 8U; b++) {
            t += period;
            *event++ = drive(t, format->pin, (data[i] & (1U << b)) != 0U);
        }
        t += period;
        *event++ = drive(t, format->pin, true);
    }
    *event = drive(result.tick, format->pin, true);
    return result;
}

pio_wire_result_t pio_spi_encode(const pio_spi_format_t *format, const uint8_t *data, size_t count,
                                 pio_wire_buffer_t output)
{
    if (!pio_spi_format_is_valid(format)) {
        return wire_status(PIO_WIRE_INVALID);
    }
    bool select = format->select_pin != UINT8_MAX;
    uint64_t half = format->half_ticks;
    pio_wire_result_t result =
        prepare(output, data, count, select ? 5U : 3U, 24, 2U * half, 16U * half);
    pio_stimulus_t *event = output.events;
    if (result.status != PIO_WIRE_OK || event == NULL) {
        return result;
    }
    bool idle = (format->mode & 2U) != 0U;
    bool phase = (format->mode & 1U) != 0U;
    uint64_t t = output.start;
    *event++ = drive(t, format->clock_pin, idle);
    *event++ = drive(t, format->data_pin, false);
    if (select) {
        *event++ = drive(t, format->select_pin, true);
        *event++ = drive(t + half, format->select_pin, false);
    }
    t += half;
    for (size_t i = 0; i < count; i++) {
        for (uint8_t b = 0; b < 8U; b++) {
            bool high = (data[i] & (1U << wire_spi_shift(format, b))) != 0U;
            *event++ = drive(phase ? t + half : t, format->data_pin, high);
            t += half;
            *event++ = drive(t, format->clock_pin, !idle);
            t += half;
            *event++ = drive(t, format->clock_pin, idle);
        }
    }
    *event = select ? drive(result.tick, format->select_pin, true)
                    : drive(result.tick, format->clock_pin, idle);
    return result;
}

pio_wire_result_t pio_i2c_encode(const pio_i2c_format_t *format, const pio_i2c_byte_t *data,
                                 size_t count, pio_wire_buffer_t output)
{
    if (!pio_i2c_format_is_valid(format)) {
        return wire_status(PIO_WIRE_INVALID);
    }
    uint64_t low = format->low_ticks;
    uint64_t high = format->high_ticks;
    pio_wire_result_t result =
        prepare(output, data, count, 7, 27, (3U * high) + low, 9U * (high + low));
    pio_stimulus_t *event = output.events;
    if (result.status != PIO_WIRE_OK || event == NULL) {
        return result;
    }
    uint8_t scl = format->clock_pin;
    uint8_t sda = format->data_pin;
    uint64_t t = output.start;
    *event++ = (pio_stimulus_t){t, scl, PIO_RELEASE};
    *event++ = (pio_stimulus_t){t, sda, PIO_RELEASE};
    t += high;
    *event++ = drive(t, sda, false);
    t += high;
    for (size_t i = 0; i < count; i++) {
        for (unsigned b = 0; b < 9U; b++) {
            bool released = b == 8U ? !data[i].ack : (data[i].value & (1U << (7U - b))) != 0U;
            *event++ = drive(t, scl, false);
            *event++ = (pio_stimulus_t){t, sda, released ? PIO_RELEASE : PIO_DRIVE_LOW};
            t += low;
            *event++ = (pio_stimulus_t){t, scl, PIO_RELEASE};
            t += high;
        }
    }
    *event++ = drive(t, scl, false);
    *event++ = drive(t, sda, false);
    *event++ = (pio_stimulus_t){t + low, scl, PIO_RELEASE};
    *event = (pio_stimulus_t){result.tick, sda, PIO_RELEASE};
    return result;
}

pio_wire_result_t pio_ws2812_encode(const pio_ws2812_format_t *format, const uint32_t *data,
                                    size_t count, pio_wire_buffer_t output)
{
    if (!pio_ws2812_format_is_valid(format)) {
        return wire_status(PIO_WIRE_INVALID);
    }
    uint64_t period = format->period;
    pio_wire_result_t result = prepare(output, data, count, 2, 48, format->reset_min, 24U * period);
    if (result.status != PIO_WIRE_OK && result.status != PIO_WIRE_NO_SPACE) {
        return result;
    }
    for (size_t i = 0; i < count; i++) {
        if (data[i] > 0xffffffU) {
            return wire_problem(PIO_WIRE_RANGE, 0, i, UINT8_MAX);
        }
    }
    uint32_t tail = (data[count - 1U] & 1U) != 0U ? format->one_high : format->zero_high;
    if (result.tick >= UINT64_MAX - tail) {
        return wire_status(PIO_WIRE_RANGE);
    }
    result.tick += tail;
    pio_stimulus_t *event = output.events;
    if (result.status != PIO_WIRE_OK || event == NULL) {
        return result;
    }
    uint64_t t = output.start;
    *event++ = drive(t, format->pin, false);
    for (size_t i = 0; i < count; i++) {
        for (unsigned b = 24; b != 0U; b--) {
            bool one = (data[i] & (1U << (b - 1U))) != 0U;
            t += period;
            *event++ = drive(t, format->pin, true);
            *event++ = drive(t + (one ? format->one_high : format->zero_high), format->pin, false);
        }
    }
    *event = drive(result.tick, format->pin, false);
    return result;
}
