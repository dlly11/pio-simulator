/* SPDX-License-Identifier: MIT */
#include "pio_wire_internal.h"

pio_wire_result_t wire_check_trace(pio_wire_trace_t input)
{
    if (input.samples == NULL || input.count == 0U) {
        return wire_status(PIO_WIRE_INVALID);
    }
    if (input.count > SIZE_MAX / sizeof *input.samples) {
        return wire_status(PIO_WIRE_RANGE);
    }
    for (size_t i = 1; i < input.count; i++) {
        if (input.samples[i].tick <= input.samples[i - 1U].tick) {
            return wire_problem(PIO_WIRE_INVALID, input.samples[i].tick, SIZE_MAX, UINT8_MAX);
        }
    }
    return wire_success(input.count, input.samples[input.count - 1U].tick);
}

/* A complete validation pass precedes any stores. Sparse captures need no
 * expansion, even if idle gaps span billions of clocks. */
typedef pio_wire_result_t (*scanner_t)(const void *, pio_wire_trace_t, void *);

static pio_wire_result_t decode(scanner_t scan, const void *format, pio_wire_trace_t input,
                                void *data, size_t capacity)
{
    if (data == NULL && capacity != 0U) {
        return wire_status(PIO_WIRE_INVALID);
    }
    pio_wire_result_t result = wire_check_trace(input);
    if (result.status != PIO_WIRE_OK) {
        return result;
    }
    result = scan(format, input, NULL);
    if (result.status != PIO_WIRE_OK || data == NULL) {
        return result;
    }
    if (capacity < result.count) {
        result.status = PIO_WIRE_NO_SPACE;
        return result;
    }
    return scan(format, input, data);
}

static pio_wire_result_t uart_frame(const pio_uart_format_t *f, pio_wire_trace_t input, size_t item,
                                    size_t *cursor, uint8_t *value)
{
    const pio_wire_sample_t *s = input.samples;
    uint64_t start = s[*cursor].tick;
    uint64_t last = s[input.count - 1U].tick;
    uint64_t period = f->bit_ticks;
    uint64_t last_boundary = 0;
    *value = 0;
    for (uint8_t bit = 0; bit < 10U; bit++) {
        uint64_t centre = (bit * period) + (period / 2U);
        if (last - start < centre) {
            return wire_problem(PIO_WIRE_INCOMPLETE, last, item, bit);
        }
        while (*cursor + 1U < input.count && s[*cursor + 1U].tick - start <= centre) {
            size_t i = ++*cursor;
            if (!wire_level(s[i - 1U].pins ^ s[i].pins, f->pin)) {
                continue;
            }
            uint64_t offset = s[i].tick - start;
            uint64_t boundary = ((offset + period / 2U) / period) * period;
            if (boundary == last_boundary) {
                return wire_problem(PIO_WIRE_FRAMING, s[i].tick, item, bit);
            }
            if (!wire_within(offset, boundary, f->tolerance)) {
                return wire_timing(s[i].tick, item, bit, offset, boundary, f->tolerance);
            }
            last_boundary = boundary;
        }
        bool level = wire_level(s[*cursor].pins, f->pin);
        if ((bit == 0U && level) || (bit == 9U && !level)) {
            return wire_problem(PIO_WIRE_FRAMING, start + centre, item, bit);
        }
        if (level && bit >= 1U && bit <= 8U) {
            *value |= (uint8_t)(1U << (bit - 1U));
        }
    }
    return wire_success(1, start);
}

static pio_wire_result_t scan_uart(const void *format, pio_wire_trace_t input, void *out)
{
    const pio_uart_format_t *f = format;
    uint8_t *data = out;
    const pio_wire_sample_t *s = input.samples;
    size_t count = 0;
    uint64_t start = 0;
    for (size_t i = 1; i < input.count; i++) {
        if (!wire_level(s[i - 1U].pins, f->pin) || wire_level(s[i].pins, f->pin)) {
            continue;
        }
        uint64_t duration = s[i].tick - start;
        uint64_t frame = 10U * (uint64_t)f->bit_ticks;
        if (count != 0U && duration < frame - f->tolerance) {
            return wire_timing(s[i].tick, count, 0, duration, frame, f->tolerance);
        }
        start = s[i].tick;
        uint8_t value;
        pio_wire_result_t result = uart_frame(f, input, count, &i, &value);
        if (result.status != PIO_WIRE_OK) {
            return result;
        }
        if (data != NULL) {
            data[count] = value;
        }
        count++;
    }
    uint64_t last = s[input.count - 1U].tick;
    return count == 0U ? wire_problem(PIO_WIRE_INCOMPLETE, last, 0, 0) : wire_success(count, last);
}

static pio_wire_result_t scan_spi(const void *format, pio_wire_trace_t input, void *out)
{
    const pio_spi_format_t *f = format;
    uint8_t *data = out;
    const pio_wire_sample_t *s = input.samples;
    bool idle = (f->mode & 2U) != 0U;
    bool trailing = (f->mode & 1U) != 0U;
    bool select = f->select_pin != UINT8_MAX;
    bool active = !select || !wire_level(s[0].pins, f->select_pin);
    bool initial = true;
    bool have_edge = false;
    uint64_t edge = 0;
    size_t count = 0;
    uint8_t word = 0;
    uint8_t bit = 0;
    for (size_t i = 1; i < input.count; i++) {
        uint64_t changed = s[i].pins ^ s[i - 1U].pins;
        bool clock_changed = wire_level(changed, f->clock_pin);
        bool at_idle = wire_level(s[i].pins, f->clock_pin) == idle;
        if (select && wire_level(changed, f->select_pin)) {
            /* A capture taken from reset can begin before the generator
             * drives the initial inactive select and idle clock. */
            if (initial && active && at_idle) {
                active = false;
                initial = false;
                continue;
            }
            if (clock_changed || !at_idle || (active && (bit != 0U || !have_edge))) {
                return wire_problem(PIO_WIRE_FRAMING, s[i].tick, count, bit);
            }
            active = !active;
            have_edge = false;
            initial = false;
        }
        if (!active || !clock_changed) {
            continue;
        }
        if (initial && at_idle) {
            initial = false;
            continue;
        }
        initial = false;
        uint64_t delta = s[i].tick - edge;
        if (have_edge && !wire_within(delta, f->half_ticks, f->tolerance)) {
            return wire_timing(s[i].tick, count, bit, delta, f->half_ticks, f->tolerance);
        }
        edge = s[i].tick;
        have_edge = true;
        if (at_idle == trailing) {
            if (wire_level(changed, f->data_pin)) {
                return wire_problem(PIO_WIRE_FRAMING, edge, count, bit);
            }
            if (wire_level(s[i].pins, f->data_pin)) {
                word |= (uint8_t)(1U << wire_spi_shift(f, bit));
            }
        }
        /* Attribute both halves, including a late trailing edge, to this bit. */
        if (!at_idle) {
            continue;
        }
        bit++;
        if (bit == 8U) {
            if (data != NULL) {
                data[count] = word;
            }
            count++;
            word = 0;
            bit = 0;
        }
    }
    pio_wire_sample_t last = s[input.count - 1U];
    if (bit != 0U || count == 0U || (select && active) ||
        (!select && wire_level(last.pins, f->clock_pin) != idle)) {
        return wire_problem(PIO_WIRE_INCOMPLETE, last.tick, count, bit);
    }
    return wire_success(count, last.tick);
}

/* Defer accepting the bit until SCL falls. The rise before STOP also
 * samples a low SDA but is not the start of another byte. */
static pio_wire_result_t scan_i2c(const void *format, pio_wire_trace_t input, void *out)
{
    const pio_i2c_format_t *f = format;
    pio_i2c_byte_t *data = out;
    const pio_wire_sample_t *s = input.samples;
    bool started = false;
    bool stopped = false;
    bool pending = false;
    bool level = false;
    uint64_t fall = 0;
    uint64_t rise = 0;
    size_t count = 0;
    uint8_t bit = 0;
    uint8_t word = 0;
    for (size_t i = 1; i < input.count; i++) {
        uint64_t changed = s[i].pins ^ s[i - 1U].pins;
        bool clock_changed = wire_level(changed, f->clock_pin);
        bool data_changed = wire_level(changed, f->data_pin);
        bool scl = wire_level(s[i].pins, f->clock_pin);
        bool sda = wire_level(s[i].pins, f->data_pin);
        uint64_t tick = s[i].tick;
        if (!clock_changed && scl && data_changed) {
            if (!sda) {
                if (started || stopped) {
                    return wire_problem(PIO_WIRE_FRAMING, tick, count, bit);
                }
                started = true;
            } else if (started) {
                if (!pending || bit != 0U || count == 0U) {
                    return wire_problem(PIO_WIRE_INCOMPLETE, tick, count, bit);
                }
                stopped = true;
                started = false;
            }
            continue;
        }
        if (!started || !clock_changed) {
            continue;
        }
        if (scl) {
            if (data_changed) {
                return wire_problem(PIO_WIRE_FRAMING, tick, count, bit);
            }
            rise = tick;
            level = sda;
            pending = true;
            continue;
        }
        if (pending) {
            if (!wire_within(rise - fall, f->low_ticks, f->tolerance)) {
                return wire_timing(rise, count, bit, rise - fall, f->low_ticks, f->tolerance);
            }
            if (!wire_within(tick - rise, f->high_ticks, f->tolerance)) {
                return wire_timing(tick, count, bit, tick - rise, f->high_ticks, f->tolerance);
            }
            if (bit == 8U) {
                if (data != NULL) {
                    data[count] = (pio_i2c_byte_t){word, !level};
                }
                count++;
                bit = 0;
                word = 0;
            } else {
                word = (uint8_t)(((unsigned)word << 1U) | (level ? 1U : 0U));
                bit++;
            }
        }
        pending = false;
        fall = tick;
    }
    uint64_t last = s[input.count - 1U].tick;
    return stopped ? wire_success(count, last)
                   : wire_problem(PIO_WIRE_INCOMPLETE, last, count, bit);
}

static pio_wire_result_t scan_ws2812(const void *format, pio_wire_trace_t input, void *out)
{
    const pio_ws2812_format_t *f = format;
    uint32_t *data = out;
    const pio_wire_sample_t *s = input.samples;
    if (wire_level(s[0].pins, f->pin)) {
        return wire_problem(PIO_WIRE_FRAMING, s[0].tick, 0, 0);
    }
    uint64_t rise = 0;
    uint64_t fall = 0;
    size_t count = 0;
    uint32_t pixel = 0;
    uint8_t bit = 0;
    for (size_t i = 1; i < input.count; i++) {
        if (!wire_level(s[i].pins ^ s[i - 1U].pins, f->pin)) {
            continue;
        }
        uint64_t tick = s[i].tick;
        if (wire_level(s[i].pins, f->pin)) {
            if (rise != 0U && !wire_within(tick - rise, f->period, f->tolerance)) {
                return wire_timing(tick, count, bit, tick - rise, f->period, f->tolerance);
            }
            rise = tick;
            continue;
        }
        fall = tick;
        uint64_t high = tick - rise;
        bool one = wire_within(high, f->one_high, f->tolerance);
        if (!one && !wire_within(high, f->zero_high, f->tolerance)) {
            uint64_t middle = ((uint64_t)f->one_high + f->zero_high) / 2U;
            return wire_timing(tick, count, bit, high, high <= middle ? f->zero_high : f->one_high,
                               f->tolerance);
        }
        pixel = (pixel << 1U) | (one ? 1U : 0U);
        bit++;
        if (bit == 24U) {
            if (data != NULL) {
                data[count] = pixel;
            }
            count++;
            bit = 0;
            pixel = 0;
        }
    }
    pio_wire_sample_t last = s[input.count - 1U];
    if (count == 0U || bit != 0U || wire_level(last.pins, f->pin) ||
        last.tick - fall < f->reset_min) {
        return wire_problem(PIO_WIRE_INCOMPLETE, last.tick, count, bit);
    }
    return wire_success(count, last.tick);
}

pio_wire_result_t pio_uart_decode(const pio_uart_format_t *format, pio_wire_trace_t input,
                                  uint8_t *data, size_t capacity)
{
    return pio_uart_format_is_valid(format) ? decode(scan_uart, format, input, data, capacity)
                                            : wire_status(PIO_WIRE_INVALID);
}

pio_wire_result_t pio_spi_decode(const pio_spi_format_t *format, pio_wire_trace_t input,
                                 uint8_t *data, size_t capacity)
{
    return pio_spi_format_is_valid(format) ? decode(scan_spi, format, input, data, capacity)
                                           : wire_status(PIO_WIRE_INVALID);
}

pio_wire_result_t pio_i2c_decode(const pio_i2c_format_t *format, pio_wire_trace_t input,
                                 pio_i2c_byte_t *data, size_t capacity)
{
    return pio_i2c_format_is_valid(format) ? decode(scan_i2c, format, input, data, capacity)
                                           : wire_status(PIO_WIRE_INVALID);
}

pio_wire_result_t pio_ws2812_decode(const pio_ws2812_format_t *format, pio_wire_trace_t input,
                                    uint32_t *data, size_t capacity)
{
    return pio_ws2812_format_is_valid(format) ? decode(scan_ws2812, format, input, data, capacity)
                                              : wire_status(PIO_WIRE_INVALID);
}
