/* SPDX-License-Identifier: MIT */
/** @file
 * Generate external pin events and decode timestamped digital samples.
 */
#ifndef PIO_PROTOCOL_H
#define PIO_PROTOCOL_H

#include "pio_debug.h"

#ifdef __cplusplus
extern "C" {
#endif

/** A digital sample. The levels hold until the next observation. */
typedef struct {
    uint64_t tick; /**< Elapsed system clocks. */
    uint64_t pins; /**< Absolute pin levels. */
} pio_wire_sample_t;

/** Full or change-only trace with the first and final observations retained. */
typedef struct {
    const pio_wire_sample_t *samples; /**< Strictly increasing timestamps. */
    size_t count;                     /**< Number of samples. */
} pio_wire_trace_t;

/** Fixed storage for first, changed and final levels on selected pins. */
typedef struct {
    pio_wire_sample_t *samples; /**< Caller-owned array. */
    size_t capacity;            /**< Array length. */
    size_t count;               /**< Retained samples. */
    uint64_t mask;              /**< Absolute pins. */
    bool failed;                /**< Timestamp order error or storage exhausted. */
} pio_wire_capture_t;

/** Save initial levels. Attach pio_wire_capture_sample with pio_sim_set_cycle_trace. */
bool pio_wire_capture_begin(pio_wire_capture_t *capture, const pio_sim_t *block,
                            pio_wire_sample_t *samples, size_t capacity, uint64_t mask);
/** Cycle callback, also usable directly with a block tick's final snapshot. */
void pio_wire_capture_sample(const pio_sim_snapshot_t *sample, void *ctx);
/** Borrow the retained samples. A failed capture returns an empty trace. */
pio_wire_trace_t pio_wire_capture_trace(const pio_wire_capture_t *capture);

/** Generator destination. Set events to NULL and capacity to zero to measure. */
typedef struct {
    pio_stimulus_t *events; /**< Caller-owned event array. */
    size_t capacity;        /**< Number of event slots. */
    uint64_t start;         /**< First absolute stimulus cycle. */
} pio_wire_buffer_t;

/** Protocol operation result. */
typedef enum {
    PIO_WIRE_OK,         /**< Complete output or successful count query. */
    PIO_WIRE_INVALID,    /**< Bad argument, format or sample order. */
    PIO_WIRE_RANGE,      /**< Unrepresentable timestamp, count or data value. */
    PIO_WIRE_NO_SPACE,   /**< Output too small, required count returned. */
    PIO_WIRE_INCOMPLETE, /**< Capture ends before a complete frame. */
    PIO_WIRE_FRAMING,    /**< Invalid wire sequence. */
    PIO_WIRE_TIMING      /**< Measured interval outside the permitted range. */
} pio_wire_status_t;

/** Success or first error. Output arrays are untouched on failure.
 * Pass disjoint input and output arrays. Decode to NULL with capacity
 * zero to measure the number of elements before allocating storage. */
typedef struct {
    pio_wire_status_t status; /**< Result code. */
    size_t count;             /**< Required events or elements for OK and NO_SPACE. */
    size_t item;              /**< Zero-based item, or SIZE_MAX when inapplicable. */
    uint64_t tick;            /**< Last event, last observation or offending tick. */
    uint64_t measured;        /**< Measured interval on timing errors. */
    uint64_t minimum;         /**< Inclusive minimum. */
    uint64_t maximum;         /**< Inclusive maximum. */
    uint8_t bit;              /**< Zero-based wire position or UINT8_MAX. */
} pio_wire_result_t;

/** UART 8N1, idle high and least significant bit first. */
typedef struct {
    uint8_t pin;        /**< Absolute GPIO. */
    uint32_t bit_ticks; /**< System clocks per bit, at least two. */
    uint32_t tolerance; /**< Allowed edge displacement, less than half a bit. */
} pio_uart_format_t;

/** Eight-bit SPI words on one data line. */
typedef struct {
    uint8_t clock_pin;   /**< SCK GPIO. */
    uint8_t data_pin;    /**< MOSI or MISO GPIO. */
    uint8_t select_pin;  /**< Active-low select, or UINT8_MAX if absent. */
    uint8_t mode;        /**< 2 * CPOL + CPHA. */
    bool lsb_first;      /**< Send least significant bit first. */
    uint32_t half_ticks; /**< Clocks between SCK transitions. */
    uint32_t tolerance;  /**< Allowed half-period error. */
} pio_spi_format_t;

/** One open-drain I2C transaction. Enable pull-ups for both pins. */
typedef struct {
    uint8_t clock_pin;   /**< SCL GPIO. */
    uint8_t data_pin;    /**< SDA GPIO. */
    uint32_t low_ticks;  /**< Nominal low clocks. */
    uint32_t high_ticks; /**< Nominal high clocks. */
    uint32_t tolerance;  /**< Allowed error in either phase. */
} pio_i2c_format_t;

/** One byte, including the ninth clock. The first byte includes the address and direction. */
typedef struct {
    uint8_t value; /**< Data sent most significant bit first. */
    bool ack;      /**< True for ACK (low) and false for NACK. */
} pio_i2c_byte_t;

/** 24-bit pixels, most significant bit first, in caller-supplied wire order. */
typedef struct {
    uint8_t pin;        /**< Absolute data GPIO. */
    uint32_t zero_high; /**< High clocks for zero. */
    uint32_t one_high;  /**< High clocks for one. */
    uint32_t period;    /**< Clocks between rising edges. */
    uint32_t reset_min; /**< Minimum final low duration. */
    uint32_t tolerance; /**< Allowed high-time and period error. */
} pio_ws2812_format_t;

/** Check the UART pin, bit period and sampling tolerance. */
bool pio_uart_format_is_valid(const pio_uart_format_t *format);
/** Check SPI pins, mode, half-period and tolerance. */
bool pio_spi_format_is_valid(const pio_spi_format_t *format);
/** Check I2C pins, phase lengths and tolerance. */
bool pio_i2c_format_is_valid(const pio_i2c_format_t *format);
/** Check the pin, pulse ranges, period and minimum reset time. */
bool pio_ws2812_format_is_valid(const pio_ws2812_format_t *format);

/** Generate UART 8N1 events including setup and final idle. */
pio_wire_result_t pio_uart_encode(const pio_uart_format_t *format, const uint8_t *data,
                                  size_t count, pio_wire_buffer_t output);
/** Decode UART 8N1 and report the first framing or timing error. */
pio_wire_result_t pio_uart_decode(const pio_uart_format_t *format, pio_wire_trace_t input,
                                  uint8_t *data, size_t capacity);

/** Generate SPI events including setup and final idle. */
pio_wire_result_t pio_spi_encode(const pio_spi_format_t *format, const uint8_t *data, size_t count,
                                 pio_wire_buffer_t output);
/** Decode SPI and report the first framing or timing error. */
pio_wire_result_t pio_spi_decode(const pio_spi_format_t *format, pio_wire_trace_t input,
                                 uint8_t *data, size_t capacity);

/** Generate I2C events including setup and final idle. */
pio_wire_result_t pio_i2c_encode(const pio_i2c_format_t *format, const pio_i2c_byte_t *data,
                                 size_t count, pio_wire_buffer_t output);
/** Decode I2C and report the first framing or timing error. */
pio_wire_result_t pio_i2c_decode(const pio_i2c_format_t *format, pio_wire_trace_t input,
                                 pio_i2c_byte_t *data, size_t capacity);

/** Generate WS2812 events including setup and final idle. */
pio_wire_result_t pio_ws2812_encode(const pio_ws2812_format_t *format, const uint32_t *data,
                                    size_t count, pio_wire_buffer_t output);
/** Decode WS2812 and report the first framing or timing error. */
pio_wire_result_t pio_ws2812_decode(const pio_ws2812_format_t *format, pio_wire_trace_t input,
                                    uint32_t *data, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif /* PIO_PROTOCOL_H */
