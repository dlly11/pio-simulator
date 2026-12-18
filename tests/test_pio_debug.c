/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

#include <stdio.h>
#include <string.h>

static pio_sim_t pio;

void setUp(void) { pio_sim_init(&pio); }
void tearDown(void) {}

typedef struct {
    pio_sim_snapshot_t samples[8];
    size_t n;
} recorder_t;

static void record(const pio_sim_snapshot_t *sample, void *ctx)
{
    recorder_t *r = ctx;
    TEST_ASSERT_LESS_THAN_UINT(8, r->n);
    r->samples[r->n++] = *sample;
}

static void test_cycle_trace_includes_delay_stall_and_idle(void)
{
    uint16_t words[] = {pio_sim_encode_pull(false, true), 0xe227,
                        pio_sim_encode_irq(false, false, 3)};
    pio_sim_load(&pio, 0, words, 3);
    pio_sim_sm_set_enabled(&pio, 0, true);
    recorder_t r = {0};
    pio_sim_set_cycle_trace(&pio, record, &r);
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 1234));
    pio_sim_run(&pio, 5);
    pio_sim_set_cycle_trace(&pio, NULL, NULL);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT(6, r.n);
    TEST_ASSERT_EQUAL_UINT64(1, r.samples[0].cycle);
    TEST_ASSERT_EQUAL_INT(PIO_STEP_STALL, r.samples[0].sm[0].step);
    TEST_ASSERT_EQUAL_INT(PIO_STALL_TX, r.samples[0].sm[0].stall);
    TEST_ASSERT_EQUAL_INT(PIO_STEP_IDLE, r.samples[0].sm[1].step);
    TEST_ASSERT_EQUAL_INT(PIO_STEP_COMMIT, r.samples[1].sm[0].step);
    TEST_ASSERT_EQUAL_UINT32(1234, r.samples[1].sm[0].osr);
    TEST_ASSERT_EQUAL_UINT8(0, r.samples[1].sm[0].tx);
    TEST_ASSERT_EQUAL_UINT8(1, r.samples[2].sm[0].last_pc);
    TEST_ASSERT_EQUAL_UINT8(2, r.samples[2].sm[0].pc);
    TEST_ASSERT_EQUAL_UINT32(7, r.samples[2].sm[0].x);
    TEST_ASSERT_EQUAL_INT(PIO_STEP_DELAY, r.samples[3].sm[0].step);
    TEST_ASSERT_EQUAL_UINT8(0, r.samples[4].sm[0].delay);
    TEST_ASSERT_EQUAL_UINT8(8, r.samples[5].irq);
}

static void test_schedule_validates_before_replacing(void)
{
    const pio_stimulus_t edges[] = {
        {0, 2, PIO_DRIVE_LOW}, {2, 2, PIO_DRIVE_LOW}, {2, 2, PIO_DRIVE_HIGH}, {4, 2, PIO_RELEASE}};
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(&pio, edges, 4));
    const pio_stimulus_t bad[] = {{2, 2, PIO_DRIVE_LOW}, {1, 2, PIO_DRIVE_HIGH}};
    TEST_ASSERT_FALSE(pio_sim_set_stimulus(&pio, bad, 2));
    TEST_ASSERT_FALSE(pio_sim_set_stimulus(&pio, NULL, 1));
    pio_sim_run(&pio, 2);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_FALSE(pio_sim_set_stimulus(&pio, edges, 4));
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
    pio_sim_run(&pio, 2);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(&pio, NULL, 0));
}

static void test_stall_and_breakpoint_order(void)
{
    uint16_t words[] = {pio_sim_encode_pull(false, true), pio_sim_encode_irq(false, false, 2)};
    pio_sim_load(&pio, 0, words, 2);
    pio_sim_sm_set_enabled(&pio, 0, true);
    const pio_breakpoint_t points[] = {
        {PIO_BREAK_PC, 0, 1}, {PIO_BREAK_STALL, 0, PIO_STALL_TX}, {PIO_BREAK_IRQ, 2, 1}};
    char text[128];
    TEST_ASSERT_FALSE(pio_sim_describe_stall(&pio, 0, text, sizeof(text)));
    pio_run_result_t r = pio_sim_run_until(&pio, points, 3, 1);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, r.status);
    TEST_ASSERT_EQUAL_UINT64(1, r.ticks);
    TEST_ASSERT_EQUAL_UINT(1, r.breakpoint);
    TEST_ASSERT_TRUE(pio_sim_describe_stall(&pio, 0, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("SM0 PC 0 (pull block) TX FIFO empty", text);
    TEST_ASSERT_FALSE(pio_sim_describe_stall(&pio, 0, text, 2));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 1));
    r = pio_sim_run_until(&pio, points, 1, 100);
    TEST_ASSERT_EQUAL_UINT64(1, r.ticks);
    TEST_ASSERT_EQUAL_UINT(0, r.breakpoint);
    r = pio_sim_run_until(&pio, points, 3, 0);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, r.status);
    TEST_ASSERT_EQUAL_UINT64(0, r.ticks);
    r = pio_sim_run_until(&pio, points + 2, 1, 1);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, r.status);
    TEST_ASSERT_EQUAL_UINT64(1, r.ticks);
    const pio_breakpoint_t bad = {PIO_BREAK_PC, 0, 32};
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_sim_run_until(&pio, &bad, 1, 2).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_sim_run_until(&pio, NULL, 0, 2).status);
}

static void test_chip_run_steps_dma_and_shared_inputs(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *first = pio_chip_pio(&chip, 0);
    pio_sim_t *second = pio_chip_pio(&chip, 1);
    const pio_stimulus_t event = {2, 7, PIO_DRIVE_HIGH};
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(second, &event, 1));
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    uint32_t src = 5;
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&chip.dma, 0, &c, pio_dma_addr_txf(0, 0),
                                                   pio_dma_addr_mem(&src), 1, true));
    const pio_breakpoint_t points[] = {{PIO_BREAK_PIN_CHANGE, 7, 0}, {PIO_BREAK_PIN, 7, 1}};
    pio_run_result_t r = pio_chip_run_until(&chip, 0, points, 2, 10);
    TEST_ASSERT_EQUAL_UINT64(3, r.ticks);
    TEST_ASSERT_EQUAL_UINT(0, r.breakpoint);
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(first, 0));
    TEST_ASSERT_EQUAL_UINT64(0, pio_chip_run_until(&chip, 0, points + 1, 1, 1).ticks);
    const pio_breakpoint_t fifo[] = {{PIO_BREAK_RX_READY, 0, 0}, {PIO_BREAK_TX_EMPTY, 0, 0}};
    r = pio_chip_run_until(&chip, 0, fifo, 2, 4);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_LIMIT, r.status);
    TEST_ASSERT_EQUAL_UINT64(4, r.ticks);
    TEST_ASSERT_EQUAL_UINT64(7, second->cycle);
    pio_sim_sm_exec(first, 0, pio_sim_encode_push(false, true));
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, pio_chip_run_until(&chip, 0, fifo, 2, 0).status);
}

static void check_vcd(uint64_t hz, const char *first, const char *second)
{
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    pio_vcd_t vcd;
    TEST_ASSERT_TRUE(pio_vcd_begin(&vcd, f, hz, 1, 1));
    pio_sim_snapshot_t initial;
    pio_sim_capture(&pio, &initial);
    TEST_ASSERT_TRUE(pio_vcd_write(&vcd, &initial));
    pio_sim_set_cycle_trace(&pio, pio_vcd_trace, &vcd);
    pio_sim_set_pin(&pio, 0, true);
    pio_sim_tick(&pio);
    pio_sim_release_pin(&pio, 0);
    pio_sim_tick(&pio);
    pio_sim_set_cycle_trace(&pio, NULL, NULL);
    TEST_ASSERT_TRUE(pio_vcd_end(&vcd));
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    char text[4096];
    size_t n = fread(text, 1, sizeof(text) - 1U, f);
    TEST_ASSERT_TRUE(n < sizeof(text));
    text[n] = '\0';
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
    TEST_ASSERT_NOT_NULL(strstr(text, "$timescale 1 ps $end"));
    TEST_ASSERT_NOT_NULL(strstr(text, "$scope module sm0 $end"));
    TEST_ASSERT_NULL(strstr(text, "$scope module sm1"));
    TEST_ASSERT_NOT_NULL(strstr(text, "#0\n$dumpvars"));
    TEST_ASSERT_NOT_NULL(strstr(text, first));
    TEST_ASSERT_NOT_NULL(strstr(text, second));
}

static void test_vcd_timestamps_and_values(void)
{
    check_vcd(125000000, "#8000\n1p0", "#16000\n0p0");
    pio_sim_init(&pio);
    check_vcd(150000000, "#6667\n1p0", "#13333\n0p0");
}

static void test_vcd_errors(void)
{
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    pio_vcd_t vcd;
    pio_sim_snapshot_t sample = {0};
    TEST_ASSERT_FALSE(pio_vcd_begin(&vcd, f, 0, 1, 1));
    TEST_ASSERT_TRUE(pio_vcd_begin(&vcd, f, 125000000, 1, 1));
    TEST_ASSERT_TRUE(pio_vcd_write(&vcd, &sample));
    TEST_ASSERT_FALSE(pio_vcd_write(&vcd, &sample));
    TEST_ASSERT_FALSE(pio_vcd_end(&vcd));
    TEST_ASSERT_TRUE(pio_vcd_begin(&vcd, f, 1, 1, 0));
    sample.cycle = UINT64_MAX;
    TEST_ASSERT_FALSE(pio_vcd_write(&vcd, &sample));
    TEST_ASSERT_FALSE(pio_vcd_end(&vcd));
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cycle_trace_includes_delay_stall_and_idle);
    RUN_TEST(test_schedule_validates_before_replacing);
    RUN_TEST(test_stall_and_breakpoint_order);
    RUN_TEST(test_chip_run_steps_dma_and_shared_inputs);
    RUN_TEST(test_vcd_timestamps_and_values);
    RUN_TEST(test_vcd_errors);
    return UNITY_END();
}
