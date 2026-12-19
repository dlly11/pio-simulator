/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

static pio_sim_t pio;
static pio_stimulus_t events[128];
static pio_wire_sample_t samples[1024];
static pio_wire_sample_t edges[256];
static pio_wire_trace_t full;
static pio_wire_buffer_t output;

void setUp(void)
{
    pio_sim_init(&pio);
    output = (pio_wire_buffer_t){events, sizeof events / sizeof events[0], 0};
}
void tearDown(void) { (void)0; }

static pio_wire_trace_t replay(pio_wire_result_t result)
{
    pio_wire_capture_t capture;
    if (!pio_wire_capture_begin(&capture, &pio, edges, 256, UINT64_MAX) ||
        result.status != PIO_WIRE_OK || result.tick >= 1023U ||
        !pio_sim_set_stimulus(&pio, events, result.count)) {
        return (pio_wire_trace_t){0};
    }
    pio_sim_set_cycle_trace(&pio, pio_wire_capture_sample, &capture);
    samples[0] = edges[0];
    for (size_t t = 1; t <= result.tick + 1U; t++) {
        pio_sim_tick(&pio);
        pio_sim_snapshot_t snap;
        pio_sim_capture(&pio, &snap);
        samples[t] = (pio_wire_sample_t){snap.cycle, snap.pins};
    }
    pio_sim_set_cycle_trace(&pio, NULL, NULL);
    full = (pio_wire_trace_t){samples, (size_t)result.tick + 2U};
    return pio_wire_capture_trace(&capture);
}

static void test_uart_roundtrip_and_errors(void)
{
    const uint8_t data[] = {0xa5, 0x4b};
    pio_uart_format_t f = {0, 8, 0};
    pio_wire_result_t r = pio_uart_encode(&f, data, 1, (pio_wire_buffer_t){0});
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, r.status);
    TEST_ASSERT_EQUAL_UINT(12, r.count);
    TEST_ASSERT_EQUAL_UINT64(88, r.tick);
    r = pio_uart_encode(&f, data, 2, output);
    TEST_ASSERT_EQUAL_UINT64(8, events[1].cycle);
    TEST_ASSERT_EQUAL_INT(PIO_DRIVE_LOW, events[1].drive);
    TEST_ASSERT_EQUAL_INT(PIO_DRIVE_HIGH, events[2].drive);
    TEST_ASSERT_EQUAL_UINT64(80, events[10].cycle);
    TEST_ASSERT_EQUAL_UINT64(88, events[11].cycle);
    pio_sim_set_pin(&pio, 0, true);
    pio_wire_trace_t sparse = replay(r);
    uint8_t out[2] = {0};
    r = pio_uart_decode(&f, sparse, NULL, 0);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, r.status);
    TEST_ASSERT_EQUAL_UINT(2, r.count);
    TEST_ASSERT_EQUAL_UINT64(169, r.tick);
    r = pio_uart_decode(&f, sparse, out, 1);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_NO_SPACE, r.status);
    TEST_ASSERT_EQUAL_UINT(2, r.count);
    TEST_ASSERT_EQUAL_UINT8(0, out[0]);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_uart_decode(&f, full, out, 2).status);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(data, out, 2);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_uart_decode(&f, sparse, out, 2).status);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(data, out, 2);
    edges[2].tick++;
    r = pio_uart_decode(&f, sparse, out, 2);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_TIMING, r.status);
    TEST_ASSERT_EQUAL_UINT64(18, r.tick);
    TEST_ASSERT_EQUAL_UINT64(9, r.measured);
    f.tolerance = 1;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_uart_decode(&f, sparse, out, 2).status);
    full.count = 162;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INCOMPLETE, pio_uart_decode(&f, full, out, 2).status);
    full.count = 170;
    for (size_t i = 161; i < 169; i++) {
        samples[i].pins = 0;
    }
    out[0] = 0;
    r = pio_uart_decode(&f, full, out, 2);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_FRAMING, r.status);
    TEST_ASSERT_EQUAL_UINT(1, r.item);
    TEST_ASSERT_EQUAL_UINT8(9, r.bit);
    TEST_ASSERT_EQUAL_UINT8(0, out[0]);
    TEST_ASSERT_EQUAL_UINT(0, r.count);
}

static void test_spi_modes(void)
{
    const uint8_t data[] = {0xb3, 0x5a};
    uint8_t received[2];
    for (uint8_t mode = 0; mode < 4U; mode++) {
        for (unsigned order = 0; order < 2U; order++) {
            pio_spi_format_t f = {1, 0, 2, mode, order != 0U, 3, 0};
            pio_sim_init(&pio);
            pio_sim_set_pin(&pio, 1, mode >= 2U);
            pio_sim_set_pin(&pio, 2, true);
            pio_wire_result_t r = pio_spi_encode(&f, data, 2, output);
            TEST_ASSERT_EQUAL_UINT(53, r.count);
            TEST_ASSERT_EQUAL_UINT64(102, r.tick);
            pio_wire_trace_t sparse = replay(r);
            TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_spi_decode(&f, sparse, received, 2).status);
            TEST_ASSERT_EQUAL_HEX8_ARRAY(data, received, 2);
            TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_spi_decode(&f, full, received, 2).status);
            TEST_ASSERT_EQUAL_HEX8_ARRAY(data, received, 2);
            /* First leading edge is at elapsed 7. Sample trailing at 10 for CPHA=1. */
            size_t first = (mode & 1U) != 0U ? 10U : 7U;
            uint8_t expected = order != 0U ? data[0] : (uint8_t)(data[0] >> 7U);
            TEST_ASSERT_EQUAL_UINT64(expected & 1U, samples[first].pins & 1U);
            for (unsigned bit = 0; bit < 8; bit++) {
                unsigned shift = order != 0U ? bit : 7U - bit;
                TEST_ASSERT_EQUAL_UINT64((data[0] >> shift) & 1U,
                                         samples[first + ((size_t)bit * 6U)].pins & 1U);
            }
            sparse.count--;
            TEST_ASSERT_EQUAL_INT(PIO_WIRE_INCOMPLETE, pio_spi_decode(&f, sparse, NULL, 0).status);
            samples[first].pins ^= 1U;
            TEST_ASSERT_EQUAL_INT(PIO_WIRE_FRAMING, pio_spi_decode(&f, full, NULL, 0).status);
        }
    }
    pio_sim_init(&pio);
    pio_spi_format_t f = {1, 0, UINT8_MAX, 0, false, 3, 0};
    pio_wire_trace_t sparse = replay(pio_spi_encode(&f, data, 1, output));
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_spi_decode(&f, sparse, received, 2).status);
    TEST_ASSERT_EQUAL_HEX8(data[0], received[0]);
    edges[3].tick++;
    pio_wire_result_t r = pio_spi_decode(&f, sparse, NULL, 0);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_TIMING, r.status);
    TEST_ASSERT_EQUAL_UINT64(4, r.measured);
    f.tolerance = 1;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_spi_decode(&f, sparse, NULL, 0).status);
}

static void test_spi_preamble_and_final_half_period(void)
{
    const uint8_t sent = 0x96;
    uint8_t received = 0;
    for (uint8_t mode = 0; mode < 4; mode++) {
        pio_spi_format_t f = {1, 0, 2, mode, false, 3, 0};
        pio_sim_init(&pio);
        pio_wire_trace_t t = replay(pio_spi_encode(&f, &sent, 1, output));
        TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_spi_decode(&f, t, &received, 1).status);
        TEST_ASSERT_EQUAL_HEX8(sent, received);
        /* Displace only the final trailing edge of this byte. */
        edges[t.count - 2U].tick++;
        pio_wire_result_t r = pio_spi_decode(&f, t, &received, 1);
        TEST_ASSERT_EQUAL_INT(PIO_WIRE_TIMING, r.status);
        TEST_ASSERT_EQUAL_UINT(0, r.item);
        TEST_ASSERT_EQUAL_UINT8(7, r.bit);
        f.select_pin = UINT8_MAX;
        pio_sim_init(&pio);
        t = replay(pio_spi_encode(&f, &sent, 1, output));
        TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_spi_decode(&f, t, &received, 1).status);
        TEST_ASSERT_EQUAL_HEX8(sent, received);
    }
}

static void test_i2c_transaction(void)
{
    const pio_i2c_byte_t data[] = {{0xa0, true}, {0x52, false}};
    pio_i2c_format_t f = {1, 0, 6, 5, 0};
    pio_sim_set_pull_level(&pio, 3, true);
    pio_wire_result_t r = pio_i2c_encode(&f, data, 2, output);
    TEST_ASSERT_EQUAL_UINT(61, r.count);
    TEST_ASSERT_EQUAL_UINT64(219, r.tick);
    for (size_t i = 0; i < r.count; i++) {
        TEST_ASSERT_NOT_EQUAL(PIO_DRIVE_HIGH, events[i].drive);
    }
    pio_wire_trace_t sparse = replay(r);
    pio_i2c_byte_t decoded[2];
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_i2c_decode(&f, sparse, decoded, 2).status);
    TEST_ASSERT_EQUAL_HEX8(0xa0, decoded[0].value);
    TEST_ASSERT_TRUE(decoded[0].ack);
    TEST_ASSERT_EQUAL_HEX8(0x52, decoded[1].value);
    TEST_ASSERT_FALSE(decoded[1].ack);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_i2c_decode(&f, full, decoded, 2).status);
    sparse.count--;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INCOMPLETE, pio_i2c_decode(&f, sparse, decoded, 2).status);
    sparse.count++;
    edges[3].tick++;
    r = pio_i2c_decode(&f, sparse, decoded, 2);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_TIMING, r.status);
    TEST_ASSERT_EQUAL_UINT64(7, r.measured);
    TEST_ASSERT_EQUAL_UINT64(6, r.minimum);
    TEST_ASSERT_EQUAL_UINT64(6, r.maximum);
    samples[18].pins = 2;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_FRAMING, pio_i2c_decode(&f, full, NULL, 0).status);
    pio_sim_init(&pio);
    sparse = replay(pio_i2c_encode(&f, data, 2, output));
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INCOMPLETE, pio_i2c_decode(&f, sparse, decoded, 2).status);
}

static void test_ws2812_pixels(void)
{
    const uint32_t data[] = {0x00ff00, 0xb3279d};
    pio_ws2812_format_t f = {0, 3, 7, 10, 50, 1};
    pio_wire_result_t r = pio_ws2812_encode(&f, data, 2, output);
    TEST_ASSERT_EQUAL_UINT(98, r.count);
    TEST_ASSERT_EQUAL_UINT64(537, r.tick);
    TEST_ASSERT_EQUAL_UINT64(10, events[1].cycle);
    TEST_ASSERT_EQUAL_UINT64(13, events[2].cycle);
    TEST_ASSERT_EQUAL_UINT64(97, events[18].cycle);
    pio_wire_trace_t sparse = replay(r);
    uint32_t received[2] = {0};
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_ws2812_decode(&f, sparse, received, 2).status);
    TEST_ASSERT_EQUAL_HEX32_ARRAY(data, received, 2);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_ws2812_decode(&f, full, received, 2).status);
    TEST_ASSERT_EQUAL_HEX32_ARRAY(data, received, 2);
    full.count--;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INCOMPLETE, pio_ws2812_decode(&f, full, received, 2).status);
    edges[2].tick++;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_ws2812_decode(&f, sparse, NULL, 0).status);
    edges[2].tick++;
    r = pio_ws2812_decode(&f, sparse, NULL, 0);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_TIMING, r.status);
    TEST_ASSERT_EQUAL_UINT64(5, r.measured);
    TEST_ASSERT_EQUAL_UINT8(0, r.bit);
    TEST_ASSERT_EQUAL_UINT(0, r.item);
    edges[2].tick -= 2U;
    edges[3].tick += 2U;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_TIMING, pio_ws2812_decode(&f, sparse, NULL, 0).status);
    const uint32_t bad = 0x1000000;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_RANGE, pio_ws2812_encode(&f, &bad, 1, output).status);
    f.one_high = 5;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INVALID, pio_ws2812_encode(&f, data, 2, output).status);
}

static void test_boundaries(void)
{
    uint8_t byte = 0;
    pio_uart_format_t f = {0, 8, 0};
    events[0].cycle = 42;
    output.capacity = 11;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_NO_SPACE, pio_uart_encode(&f, &byte, 1, output).status);
    TEST_ASSERT_EQUAL_UINT64(42, events[0].cycle);
    output.capacity = 12;
    output.start = UINT64_MAX - 88U;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_RANGE, pio_uart_encode(&f, &byte, 1, output).status);
    output.start--;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, pio_uart_encode(&f, &byte, 1, output).status);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX - 1U, events[11].cycle);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_RANGE, pio_uart_encode(&f, &byte, SIZE_MAX, output).status);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INVALID, pio_uart_encode(&f, &byte, 0, output).status);
    const pio_wire_sample_t end[] = {{UINT64_MAX - 2U, 1}, {UINT64_MAX, 0}};
    pio_wire_trace_t trace = {end, 2};
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INCOMPLETE, pio_uart_decode(&f, trace, &byte, 1).status);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INVALID, pio_uart_decode(&f, trace, NULL, 1).status);
    f.tolerance = 4;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INVALID, pio_uart_encode(&f, &byte, 1, output).status);
    const pio_spi_format_t spi = {0, 1, 0, 0, false, 2, 1};
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INVALID, pio_spi_encode(&spi, &byte, 1, output).status);
    const pio_i2c_format_t bus = {0, 1, 2, 2, 0};
    const pio_wire_sample_t bad[] = {{1, 1}, {1, 3}};
    trace.samples = bad;
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INVALID, pio_i2c_decode(&bus, trace, NULL, 0).status);
    pio_wire_capture_t capture;
    TEST_ASSERT_TRUE(pio_wire_capture_begin(&capture, &pio, samples, 1, 1));
    pio_sim_set_cycle_trace(&pio, pio_wire_capture_sample, &capture);
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(capture.failed);
    TEST_ASSERT_EQUAL_UINT(0, pio_wire_capture_trace(&capture).count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_uart_roundtrip_and_errors);
    RUN_TEST(test_spi_modes);
    RUN_TEST(test_spi_preamble_and_final_half_period);
    RUN_TEST(test_i2c_transaction);
    RUN_TEST(test_ws2812_pixels);
    RUN_TEST(test_boundaries);
    return UNITY_END();
}
