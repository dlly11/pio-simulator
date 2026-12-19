/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

void setUp(void) { (void)0; }
void tearDown(void) { (void)0; }

static void test_import_time(void)
{
    const char *csv = "\"Time [s]\",\"Channel 3\", D1\r\n"
                      "-0.000000008,1,0\r\n0,1,1\r\n8e-9,0,1\r\n1.2e-8,1,1\r\n";
    pio_wire_sample_t samples[4] = {{99, 0}};
    pio_logic_csv_t result = pio_logic_import_csv(csv, 125000000, NULL, 0);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, result.status);
    TEST_ASSERT_EQUAL_UINT(4, result.count);
    TEST_ASSERT_EQUAL_UINT64(10, result.pins);
    TEST_ASSERT_EQUAL_UINT64(3, result.last_tick);
    result = pio_logic_import_csv(csv, 125000000, samples, 3);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_NO_SPACE, result.status);
    TEST_ASSERT_EQUAL_UINT64(99, samples[0].tick);
    result = pio_logic_import_csv(csv, 125000000, samples, 4);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, result.status);
    TEST_ASSERT_EQUAL_UINT64(0, samples[0].tick);
    TEST_ASSERT_EQUAL_UINT64(2, samples[2].tick);
    TEST_ASSERT_EQUAL_UINT64(2, samples[2].pins);
    TEST_ASSERT_EQUAL_UINT64(10, samples[3].pins);
    result = pio_logic_import_csv("Time [ns],GPIO 0\n10,1\n11,1\n20,0", 100000000, samples, 4);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, result.status);
    TEST_ASSERT_EQUAL_UINT(2, result.count);
    TEST_ASSERT_EQUAL_UINT64(1, samples[1].tick);
    result = pio_logic_import_csv("Time [us],D0\n1,0\n1.001,1", 100000000, samples, 4);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_RANGE, result.status);
    TEST_ASSERT_EQUAL_UINT(3, result.row);
    TEST_ASSERT_EQUAL_UINT64(1, samples[0].pins);
}

static void test_padded_timestamps(void)
{
    /* Some CSV exporters print the same number of decimal places even
     * when the first sample is a long way from the trigger. */
    const char *csv = "Time [s],D0\n"
                      "18446744.073709543615000000,0\n"
                      "1.8446744073709551615000000e7,1\n";
    pio_wire_sample_t samples[2];
    pio_logic_csv_t result = pio_logic_import_csv(csv, 125000000, samples, 2);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, result.status);
    TEST_ASSERT_EQUAL_UINT(2, result.count);
    TEST_ASSERT_EQUAL_UINT64(1, result.last_tick);
    TEST_ASSERT_EQUAL_UINT64(1, samples[1].pins);
}

static void test_invalid_csv(void)
{
    const char *bad[] = {
        "",
        "cycle,gpio0\n",
        "cycle,gpio48\n0,0\n",
        "cycle,gpio0,D0\n0,0,1\n",
        "cycle,gpio0\n1,z\n",
        "cycle,D2\n0,0,1\n",
        "cycle,D2\n-1,1\n",
        "cycle,D1\n0,0\n0,0\n",
        "cycle,D1\n5,1\n4,0",
        "cycle,D1\n18446744073709551616,1",
        "cycle,D1\n1,\n",
        "Time [s],D1\n0.1e999,1",
        "Time [s],D1\n0.0000000000001,1",
        "Time [s],D1\n18446744.073709551616000,1",
        "Time [s],D1\n18446744.0737095516150001,1",
        "Time [ms],D2\n0,0\r1,0",
        "Time [s],D1\n-2,0\n-3,1",
        "Time [s],D1\n1,1\n-1,0",
        "time,D1\n0,0",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        pio_logic_csv_t r = pio_logic_import_csv(bad[i], 125000000, NULL, 0);
        TEST_ASSERT_EQUAL_INT_MESSAGE(PIO_WIRE_INVALID, r.status, bad[i]);
        TEST_ASSERT_EQUAL_UINT(0, r.count);
        TEST_ASSERT_TRUE(r.row > 0U);
    }
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_INVALID,
                          pio_logic_import_csv("Time [s],D0\n0,1", 0, NULL, 0).status);
}

static void test_input_replay(void)
{
    const char *text = "cycle,gpio0,gpio1,gpio2\n100,1,0,1\n101,0,1,0\n105,1,1,0\n106,1,1,1\n";
    pio_wire_sample_t samples[4];
    pio_logic_csv_t r = pio_logic_import_csv(text, 0, samples, 4);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK, r.status);
    TEST_ASSERT_EQUAL_UINT64(6, r.last_tick);
    pio_wire_trace_t trace = {samples, r.count};
    pio_stimulus_t events[3] = {{99, 0, PIO_RELEASE}};
    pio_wire_result_t measured = pio_logic_replay(trace, 3, (pio_wire_buffer_t){0});
    TEST_ASSERT_EQUAL_UINT(3, measured.count);
    TEST_ASSERT_EQUAL_UINT64(4, measured.tick);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_NO_SPACE,
                          pio_logic_replay(trace, 3, (pio_wire_buffer_t){events, 2, 0}).status);
    TEST_ASSERT_EQUAL_UINT64(99, events[0].cycle);
    TEST_ASSERT_EQUAL_INT(
        PIO_WIRE_RANGE,
        pio_logic_replay(trace, 3, (pio_wire_buffer_t){events, 3, UINT64_MAX}).status);
    TEST_ASSERT_EQUAL_INT(PIO_WIRE_OK,
                          pio_logic_replay(trace, 3, (pio_wire_buffer_t){events, 3, 0}).status);
    TEST_ASSERT_EQUAL_UINT64(0, events[0].cycle);
    TEST_ASSERT_EQUAL_UINT64(0, events[1].cycle);
    TEST_ASSERT_EQUAL_UINT8(0, events[0].pin);
    TEST_ASSERT_EQUAL_UINT8(1, events[1].pin);
    pio_sim_t block;
    pio_sim_init(&block);
    pio_sim_set_pin(&block, 0, true);
    pio_sim_set_pin(&block, 1, false);
    pio_sim_sync_settle(&block);
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(&block, events, 3));
    pio_wire_capture_t capture;
    pio_wire_sample_t actual[4];
    TEST_ASSERT_TRUE(pio_wire_capture_begin(&capture, &block, actual, 4, 3));
    pio_sim_set_cycle_trace(&block, pio_wire_capture_sample, &capture);
    pio_sim_run(&block, 6);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_MATCH,
                          pio_logic_compare(trace, pio_wire_capture_trace(&capture), 3, 0).status);
}

static void test_comparison(void)
{
    const pio_wire_sample_t wanted[] = {{0, 0}, {10, 2}, {11, 3}, {15, 1}, {20, 1}};
    pio_wire_sample_t actual[] = {{0, 0}, {9, 1}, {11, 3}, {14, 1}, {20, 1}};
    pio_wire_trace_t ref = {wanted, 5};
    pio_wire_trace_t sim = {actual, 5};
    pio_logic_result_t result = pio_logic_compare(ref, sim, 3, 2);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_MATCH, result.status);
    result = pio_logic_compare(ref, sim, 3, 1);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_TIMING, result.status);
    TEST_ASSERT_EQUAL_UINT64(11, result.expected_tick);
    TEST_ASSERT_EQUAL_UINT64(9, result.actual_tick);
    TEST_ASSERT_EQUAL_UINT8(0, result.pin);
    actual[0].pins = 1;
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_INITIAL, pio_logic_compare(ref, sim, 1, 1).status);
    actual[0].pins = 0;
    actual[4].pins = 0;
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_EXTRA, pio_logic_compare(ref, sim, 3, 10).status);
    sim.count = 4;
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_TRUNCATED, pio_logic_compare(ref, sim, 3, 2).status);
    actual[3].tick = 20;
    actual[3].pins = 3;
    result = pio_logic_compare(ref, sim, 3, 20);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_MISSING, result.status);
    TEST_ASSERT_EQUAL_UINT64(15, result.expected_tick);
    TEST_ASSERT_EQUAL_UINT8(1, result.pin);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_INVALID, pio_logic_compare(ref, sim, 0, 0).status);
    pio_logic_comparator_t c;
    TEST_ASSERT_TRUE(pio_logic_compare_begin(&c, ref, 3, 0));
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_MATCH, pio_logic_compare_sample(&c, actual[0]).status);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_INVALID, pio_logic_compare_sample(&c, actual[0]).status);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_INVALID, pio_logic_compare_end(&c).status);
}

static void test_sparse_first_failure(void)
{
    const pio_wire_sample_t wanted[] = {{0, 0}, {2, 4}, {5, 5}, {12, 5}};
    const pio_wire_sample_t actual[] = {{0, 0}, {12, 1}};
    pio_wire_trace_t ref = {wanted, 4};
    pio_wire_trace_t sim = {actual, 2};
    pio_logic_result_t mismatch = pio_logic_compare(ref, sim, 5, 1);
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_MISSING, mismatch.status);
    TEST_ASSERT_EQUAL_UINT8(2, mismatch.pin);
    TEST_ASSERT_EQUAL_UINT64(2, mismatch.expected_tick);
    TEST_ASSERT_EQUAL_UINT64(4, mismatch.actual_tick);
    pio_logic_comparator_t compare;
    TEST_ASSERT_TRUE(pio_logic_compare_begin(&compare, ref, 5, 1));
    for (unsigned i = 0; i < 5; i++) {
        (void)pio_logic_compare_sample(&compare, (pio_wire_sample_t){i, 0});
    }
    TEST_ASSERT_EQUAL_UINT8(mismatch.pin, compare.result.pin);
    TEST_ASSERT_EQUAL_UINT64(mismatch.actual_tick, compare.result.actual_tick);
    /* The first change after the captured interval cannot create an extra edge. */
    const pio_wire_sample_t shifted[] = {{0, 0}, {2, 4}, {5, 5}, {13, 0}};
    sim = (pio_wire_trace_t){shifted, 4};
    TEST_ASSERT_EQUAL_INT(PIO_LOGIC_MATCH, pio_logic_compare(ref, sim, 5, 0).status);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_import_time);
    RUN_TEST(test_padded_timestamps);
    RUN_TEST(test_invalid_csv);
    RUN_TEST(test_input_replay);
    RUN_TEST(test_comparison);
    RUN_TEST(test_sparse_first_failure);
    return UNITY_END();
}
