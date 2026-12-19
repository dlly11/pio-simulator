/* SPDX-License-Identifier: MIT */
#include "fuzz_input.h"
#include "pio_logic.h"

#include <stdlib.h>
#include <string.h>

enum { SLOTS = 128 };

/* Compress simultaneous writes into one sample. Released I2C lines have pull-ups. */
static pio_wire_trace_t trace(pio_wire_result_t encoded, const pio_stimulus_t *events,
                              pio_wire_sample_t *samples)
{
    if (encoded.status != PIO_WIRE_OK || encoded.count > SLOTS) {
        abort();
    }
    uint64_t pins = 0;
    size_t count = 0;
    for (size_t i = 0; i < encoded.count; i++) {
        uint64_t bit = UINT64_C(1) << events[i].pin;
        pins = events[i].drive == PIO_DRIVE_LOW ? pins & ~bit : pins | bit;
        if (i + 1U == encoded.count || events[i].cycle != events[i + 1U].cycle) {
            samples[count++] = (pio_wire_sample_t){events[i].cycle, pins};
        }
    }
    return (pio_wire_trace_t){samples, count};
}

static void round_trip(fdp_t *input)
{
    pio_stimulus_t events[SLOTS];
    pio_wire_sample_t samples[SLOTS];
    pio_wire_buffer_t buffer = {events, SLOTS, 0};
    const uint8_t bytes[] = {rd8(input), rd8(input)};
    uint8_t result[2];
    uint32_t ticks = 2U + rd8(input);
    pio_uart_format_t uart = {0, ticks, 0};
    pio_wire_trace_t t = trace(pio_uart_encode(&uart, bytes, 2, buffer), events, samples);
    pio_wire_result_t r = pio_uart_decode(&uart, t, result, 2);
    if (r.status != PIO_WIRE_OK || r.count != 2 || memcmp(result, bytes, 2) != 0) {
        abort();
    }
    uint8_t mode = rd8(input);
    pio_spi_format_t spi = {
        1, 0, (mode & 4U) != 0U ? 2 : UINT8_MAX, (uint8_t)(mode & 3U), (mode & 8U) != 0U, ticks, 0};
    t = trace(pio_spi_encode(&spi, bytes, 2, buffer), events, samples);
    r = pio_spi_decode(&spi, t, result, 2);
    if (r.status != PIO_WIRE_OK || r.count != 2 || memcmp(result, bytes, 2) != 0) {
        abort();
    }
    pio_i2c_format_t bus = {1, 0, ticks, 1U + rd8(input), 0};
    pio_i2c_byte_t sent[] = {{bytes[0], (mode & 16U) != 0U}, {bytes[1], (mode & 32U) != 0U}};
    pio_i2c_byte_t received[2];
    t = trace(pio_i2c_encode(&bus, sent, 2, buffer), events, samples);
    r = pio_i2c_decode(&bus, t, received, 2);
    if (r.status != PIO_WIRE_OK || r.count != 2) {
        abort();
    }
    for (size_t i = 0; i < 2; i++) {
        if (sent[i].value != received[i].value || sent[i].ack != received[i].ack) {
            abort();
        }
    }
    pio_ws2812_format_t ws = {0, ticks, ticks + 1U, ticks + 2U, 1U + rd8(input), 0};
    uint32_t pixels[] = {rd32(input) & 0xffffffU, rd32(input) & 0xffffffU};
    uint32_t recovered[2];
    t = trace(pio_ws2812_encode(&ws, pixels, 2, buffer), events, samples);
    r = pio_ws2812_decode(&ws, t, recovered, 2);
    if (r.status != PIO_WIRE_OK || r.count != 2 || memcmp(recovered, pixels, sizeof pixels) != 0) {
        abort();
    }

    size_t n = 0;
    uint64_t time = 0;
    while (n < SLOTS && input->i < input->n) {
        samples[n++] = (pio_wire_sample_t){time, rd8(input)};
        time += rd8(input);
    }
    t = (pio_wire_trace_t){samples, n};
    (void)pio_uart_decode(&uart, t, result, 2);
    (void)pio_spi_decode(&spi, t, result, 2);
    (void)pio_i2c_decode(&bus, t, received, 2);
    (void)pio_ws2812_decode(&ws, t, recovered, 2);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fdp_t input = {data, size, 0};
    round_trip(&input);
    char text[4096];
    if (size < sizeof text) {
        (void)memcpy(text, data, size);
        text[size] = '\0';
        pio_wire_sample_t samples[SLOTS];
        pio_logic_csv_t csv = pio_logic_import_csv(text, 150000000, samples, SLOTS);
        if (csv.status == PIO_WIRE_OK) {
            pio_wire_trace_t t = {samples, csv.count};
            pio_stimulus_t events[SLOTS];
            (void)pio_logic_replay(t, csv.pins, (pio_wire_buffer_t){events, SLOTS, 0});
            if (pio_logic_compare(t, t, csv.pins, 0).status != PIO_LOGIC_MATCH) {
                abort();
            }
        }
    }
    return 0;
}
