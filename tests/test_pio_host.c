/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

#include <string.h>

static pio_sim_t pio;
static pio_block_tick_t tick;
static pio_host_schedule_t schedule;

void setUp(void) { pio_sim_init(&pio); }
void tearDown(void) { (void)0; }

static void test_actions(void)
{
    pio_program_t prog;
    TEST_ASSERT_TRUE(
        pio_asm_assemble(".program demo\nwait 1 irq 1\npull\nmov isr, osr\npush\n", NULL, &prog));
    TEST_ASSERT_EQUAL_INT(28, pio_sim_add_program_and_init_sm(&pio, 0, &prog));
    uint32_t received = 0;
    const pio_host_action_t list[] = {
        {0, PIO_HOST_ENABLE, 0, 1, NULL}, {1, PIO_HOST_IRQ, 1, 1, NULL},
        {1, PIO_HOST_TX, 0, 42, NULL},    {3, PIO_HOST_ENABLE, 0, 0, NULL},
        {4, PIO_HOST_ENABLE, 0, 1, NULL}, {6, PIO_HOST_EXPECT_RX, 0, 42, &received},
        {6, PIO_HOST_IRQ, 2, 1, NULL},    {6, PIO_HOST_IRQ, 2, 0, NULL},
    };
    TEST_ASSERT_TRUE(pio_host_schedule_init(&schedule, &pio, list, sizeof list / sizeof list[0]));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_tick(&schedule, &tick));
    TEST_ASSERT_EQUAL_INT(PIO_STALL_IRQ, tick.action[0].stall);
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_tick(&schedule, &tick));
    TEST_ASSERT_EQUAL_INT(PIO_STEP_COMMIT, tick.action[0].step);
    TEST_ASSERT_EQUAL_UINT8(1, tick.end.sm[0].tx);
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_tick(&schedule, NULL));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_tick(&schedule, &tick));
    TEST_ASSERT_FALSE(tick.action[0].enabled);
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_tick(&schedule, NULL));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_tick(&schedule, NULL));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_apply(&schedule));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_OK, pio_host_apply(&schedule));
    TEST_ASSERT_EQUAL_UINT(8, schedule.next);
    TEST_ASSERT_EQUAL_UINT32(42, received);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 2));
    TEST_ASSERT_EQUAL_UINT64(6, pio.cycle);
    TEST_ASSERT_FALSE(pio_host_schedule_init(&schedule, &pio, list, 1));
}

static void test_schedule_failure(void)
{
    const pio_host_action_t bad[] = {{1, PIO_HOST_IRQ, 2, 1, NULL}, {0, PIO_HOST_IRQ, 2, 0, NULL}};
    pio_host_action_t a = {0, PIO_HOST_RX, 0, 0, NULL};
    TEST_ASSERT_TRUE(pio_host_schedule_init(&schedule, &pio, &a, 1));
    TEST_ASSERT_FALSE(pio_host_schedule_init(&schedule, &pio, bad, 2));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_RX_EMPTY, pio_host_tick(&schedule, NULL));
    TEST_ASSERT_EQUAL_UINT64(0, pio.cycle);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_push(false, true));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_RX_EMPTY, pio_host_tick(&schedule, NULL));
    a.op = PIO_HOST_EXPECT_RX;
    a.value = 1;
    TEST_ASSERT_TRUE(pio_host_schedule_init(&schedule, &pio, &a, 1));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_RX_MISMATCH, pio_host_tick(&schedule, NULL));
    TEST_ASSERT_EQUAL_UINT32(0, schedule.last_read);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    a.op = PIO_HOST_TX;
    for (uint8_t i = 0; i < PIO_SIM_FIFO_DEPTH; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, i));
    }
    TEST_ASSERT_TRUE(pio_host_schedule_init(&schedule, &pio, &a, 1));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_TX_FULL, pio_host_tick(&schedule, NULL));
    TEST_ASSERT_TRUE(pio_host_schedule_init(&schedule, &pio, &a, 1));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_INT(PIO_HOST_MISSED, pio_host_apply(&schedule));
    a.cycle = 1;
    a.index = PIO_SIM_NUM_SM;
    TEST_ASSERT_FALSE(pio_host_schedule_init(&schedule, &pio, &a, 1));
    a.op = PIO_HOST_IRQ;
    a.value = 2;
    TEST_ASSERT_FALSE(pio_host_schedule_init(&schedule, &pio, &a, 1));
    TEST_ASSERT_FALSE(pio_host_schedule_init(&schedule, &pio, NULL, 1));
    TEST_ASSERT_FALSE(pio_host_schedule_init(NULL, &pio, NULL, 0));
    TEST_ASSERT_EQUAL_INT(PIO_HOST_INVALID, pio_host_tick(NULL, NULL));
}

static void test_triggered_history(void)
{
    pio_vcd_history_t history;
    pio_sim_snapshot_t buffer[3];
    TEST_ASSERT_FALSE(pio_vcd_history_init(&history, NULL, 1));
    TEST_ASSERT_TRUE(pio_vcd_history_init(&history, buffer, 3));
    pio_sim_snapshot_t snap = {0};
    for (unsigned i = 0; i < 6; i++) {
        snap.cycle = i;
        TEST_ASSERT_TRUE(pio_vcd_history_push(&history, &snap));
    }
    TEST_ASSERT_FALSE(pio_vcd_history_push(&history, &snap));
    pio_vcd_t w;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_TRUE(pio_vcd_begin(&w, stream, 1000000000, 1, 0));
    TEST_ASSERT_FALSE(pio_vcd_history_trigger(&history, &w, &snap));
    snap.cycle++;
    snap.pins = 1;
    TEST_ASSERT_TRUE(pio_vcd_history_trigger(&history, &w, &snap));
    TEST_ASSERT_FALSE(pio_vcd_history_trigger(&history, &w, &snap));
    snap.cycle++;
    TEST_ASSERT_TRUE(pio_vcd_history_push(&history, &snap));
    TEST_ASSERT_TRUE(pio_vcd_end(&w));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0, SEEK_SET));
    char text[2048] = {0};
    TEST_ASSERT_GREATER_THAN_UINT(0, fread(text, 1, sizeof text - 1U, stream));
    TEST_ASSERT_NULL(strstr(text, "#2000\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "#3000\n$dumpvars"));
    TEST_ASSERT_NOT_NULL(strstr(text, "#4000\n#5000\n#6000\n1p0\n#7000\n"));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void setup_driver(pio_sim_t *block, uint8_t sm, uint8_t value)
{
    pio_sm_config cfg = pio_get_default_sm_config();
    sm_config_set_set_pins(&cfg, 3, 1);
    sm_config_set_wrap(&cfg, sm, sm);
    pio_sim_sm_init(block, sm, sm, &cfg);
    uint16_t word = pio_sim_encode_set(0, value);
    pio_sim_load(block, sm, &word, 1);
    pio_sim_sm_set_enabled(block, sm, true);
    pio_sim_sm_set_consecutive_pindirs(block, sm, 3, 1, true);
}

static void test_conflicting_writes(void)
{
    setup_driver(&pio, 0, 0);
    setup_driver(&pio, 2, 1);
    setup_driver(&pio, 3, 1);
    TEST_ASSERT_TRUE(pio_sim_tick_capture(&pio, &tick));
    pio_gpio_conflict_t conflict;
    TEST_ASSERT_FALSE(pio_gpio_conflict(&tick, PIO_SIM_NUM_PINS, &conflict));
    TEST_ASSERT_FALSE(pio_gpio_conflict(&tick, 0, &conflict));
    TEST_ASSERT_TRUE(pio_gpio_conflict(&tick, 3, &conflict));
    TEST_ASSERT_EQUAL_UINT64(1, conflict.cycle);
    TEST_ASSERT_EQUAL_UINT8(3, conflict.pin);
    TEST_ASSERT_EQUAL_UINT8(12, conflict.high);
    TEST_ASSERT_EQUAL_UINT8(1, conflict.low);
    TEST_ASSERT_FALSE(conflict.external);
    TEST_ASSERT_TRUE(conflict.chip_high);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 3));
    pio_sim_gpio_set_outover(&pio, 3, PIO_GPIO_OVERRIDE_LOW);
    TEST_ASSERT_TRUE(pio_sim_tick_capture(&pio, &tick));
    TEST_ASSERT_EQUAL_UINT64(0, tick.conflicts.pins);
    pio_sim_set_pin(&pio, 3, true);
    TEST_ASSERT_TRUE(pio_sim_tick_capture(&pio, &tick));
    TEST_ASSERT_TRUE(pio_gpio_conflict(&tick, 3, &conflict));
    TEST_ASSERT_TRUE(conflict.external);
    TEST_ASSERT_FALSE(conflict.chip_high);
    pio_sim_gpio_set_oeover(&pio, 3, PIO_GPIO_OVERRIDE_LOW);
    TEST_ASSERT_TRUE(pio_sim_tick_capture(&pio, &tick));
    TEST_ASSERT_EQUAL_UINT64(0, tick.conflicts.pins);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 3));
}

static void test_group_conflicts_and_mux(void)
{
    pio_sim_t other;
    pio_sim_group_t group;
    pio_sim_init(&other);
    pio_sim_t *blocks[] = {&pio, &other};
    pio_sim_group_init_shared(&group, blocks, 2);
    setup_driver(&pio, 0, 0);
    setup_driver(&other, 1, 1);
    pio_block_tick_t records[2];
    TEST_ASSERT_FALSE(pio_sim_group_tick_capture(&group, records, 1));
    TEST_ASSERT_TRUE(pio_sim_group_tick_capture(&group, records, 2));
    pio_gpio_conflict_t conflict;
    TEST_ASSERT_TRUE(pio_gpio_conflict(&records[0], 3, &conflict));
    TEST_ASSERT_EQUAL_UINT8(1, conflict.low);
    TEST_ASSERT_TRUE(pio_gpio_conflict(&records[1], 3, &conflict));
    TEST_ASSERT_EQUAL_UINT8(2, conflict.high);
    pio_sim_gpio_set_function(&pio, 3, PIO_GPIO_FUNC_PIO1);
    TEST_ASSERT_TRUE(pio_sim_group_tick_capture(&group, records, 2));
    TEST_ASSERT_EQUAL_UINT64(0, records[1].conflicts.pins);
    pio_sim_set_pin(&pio, 3, false);
    TEST_ASSERT_TRUE(pio_sim_group_tick_capture(&group, records, 2));
    TEST_ASSERT_TRUE(pio_gpio_conflict(&records[1], 3, &conflict));
    TEST_ASSERT_TRUE(conflict.external);
    TEST_ASSERT_EQUAL_UINT8(2, conflict.high);
    pio_sim_release_pin(&pio, 3);
    TEST_ASSERT_TRUE(pio_sim_group_tick_capture(&group, records, 2));
    TEST_ASSERT_EQUAL_UINT64(0, records[0].conflicts.pins);
    pio_sim_group_deinit(&group);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_actions);
    RUN_TEST(test_schedule_failure);
    RUN_TEST(test_triggered_history);
    RUN_TEST(test_conflicting_writes);
    RUN_TEST(test_group_conflicts_and_mux);
    return UNITY_END();
}
