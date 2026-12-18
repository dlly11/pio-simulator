/* SPDX-License-Identifier: MIT */
/* Public API checks against the SDK and the RP2040 and RP2350 PIO chapters. */
#include "pio.h"
#include "unity.h"

static pio_sim_t pio;
static pio_sm_config config;

void setUp(void)
{
    pio_sim_init(&pio);
    config = pio_get_default_sm_config();
}

void tearDown(void) {}

static void start(uint8_t sm, uint8_t pc)
{
    pio_sim_sm_init(&pio, sm, pc, &config);
    pio_sim_sm_set_enabled(&pio, sm, true);
}

/* Pico SDK hardware/pio.h, pio_get_default_sm_config(). */
static void test_sdk_shift_defaults(void)
{
    const uint16_t program[] = {pio_sim_encode_pull(false, true),
                                pio_sim_encode_out(PIO_OUT_DST_X, 1),
                                pio_sim_encode_in(PIO_SRC_X, 1)};
    pio_sim_load(&pio, 0, program, 3);
    start(0, 0);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 1));
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(1, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_HEX32(0x80000000U, pio_sim_sm_get_isr(&pio, 0));
}

/* CTRL.SM_RESTART and Pico SDK pio_sm_init(). */
static void test_restart_preserves_registers_and_fifos(void)
{
    pio_sim_sm_init(&pio, 0, 7, &config);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_set(PIO_DST_X, 13));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_set(PIO_DST_Y, 9));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_mov(PIO_MOV_DST_OSR, PIO_MOV_NONE, PIO_SRC_X));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_in(PIO_SRC_X, 32));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_push(false, true));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_in(PIO_SRC_X, 32));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 23));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_wait(1, PIO_WAIT_GPIO, 0));
    pio_sim_sm_restart(&pio, 0);
    TEST_ASSERT_EQUAL_UINT8(7, pio_sim_sm_get_pc(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(13, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(9, pio_sim_sm_get_y(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(13, pio_sim_sm_get_osr(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(32, pio_sim_sm_get_osr_count(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(0, pio_sim_sm_get_isr(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0, pio_sim_sm_get_isr_count(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_sm_is_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_rx_fifo_level(&pio, 0));

    pio_sim_sm_init(&pio, 0, 3, &config);
    TEST_ASSERT_EQUAL_UINT8(3, pio_sim_sm_get_pc(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(13, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(9, pio_sim_sm_get_y(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(13, pio_sim_sm_get_osr(&pio, 0));
}

static void test_init_clears_only_selected_debug_flags(void)
{
    uint32_t word;
    TEST_ASSERT_FALSE(pio_sim_sm_get(&pio, 0, &word));
    TEST_ASSERT_FALSE(pio_sim_sm_get(&pio, 1, &word));
    pio_sim_sm_restart(&pio, 0);
    TEST_ASSERT_EQUAL_UINT8(PIO_FDEBUG_RXUNDER, pio_sim_sm_get_fdebug(&pio, 0));
    pio_sim_sm_init(&pio, 0, 0, &config);
    TEST_ASSERT_EQUAL_UINT8(0, pio_sim_sm_get_fdebug(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(PIO_FDEBUG_RXUNDER, pio_sim_sm_get_fdebug(&pio, 1));
}

/* FDEBUG.TXSTALL excludes PULL NOBLOCK. */
static void test_nonblocking_pull_does_not_signal_drain(void)
{
    uint16_t pull = pio_sim_encode_pull(false, false);
    sm_config_set_wrap(&config, 0, 0);
    pio_sim_load(&pio, 0, &pull, 1);
    start(0, 0);
    TEST_ASSERT_EQUAL_UINT64(5, pio_sim_run_until_tx_drained(&pio, 0, 5));
    TEST_ASSERT_FALSE(pio_sim_sm_is_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0, pio_sim_sm_get_fdebug(&pio, 0));
}

/* RP2040 3.5.4.2 / RP2350 11.5.4.2. */
static void test_autopull_startup_and_streaming(void)
{
    uint16_t out = pio_sim_encode_out(PIO_OUT_DST_X, 32);
    pio_sim_load(&pio, 0, &out, 1);
    sm_config_set_wrap(&config, 0, 0);
    sm_config_set_out_shift(&config, true, true, 32);
    start(0, 0);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 11));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 22));
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(0, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(11, pio_sim_sm_get_osr(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(11, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(22, pio_sim_sm_get_osr(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(22, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0, pio_sim_sm_get_fdebug(&pio, 0));
}

/* SMx_INSTR writes replace a stalled forced instruction and ignore CLKDIV/SM_ENABLE. */
static void test_forced_instruction_replacement(void)
{
    const uint16_t nop = pio_sim_encode_nop();
    pio_sim_load(&pio, 0, &nop, 1);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true));
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
    pio_sim_sm_exec(&pio, 0, nop);
    TEST_ASSERT_FALSE(pio_sim_sm_is_stalled(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 17));
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&pio, 0));
}

static void test_forced_instruction_retries_while_disabled(void)
{
    sm_config_set_clkdiv_int_frac(&config, 10, 0);
    pio_sim_sm_init(&pio, 0, 5, &config);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 23));
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_sm_is_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(23, pio_sim_sm_get_osr(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(5, pio_sim_sm_get_pc(&pio, 0));
}

/* RP2040 3.5.7 / RP2350 11.5.7. OUT EXEC and a stalled host word share a latch. */
static void test_nested_exec_with_immediate_host_word(void)
{
    const uint16_t chain = pio_sim_encode_out(PIO_OUT_DST_EXEC, 16);
    const uint16_t inner = pio_sim_encode_set(PIO_DST_X, 17);
    const uint16_t program[] = {pio_sim_encode_pull(false, true), chain,
                                pio_sim_encode_set(PIO_DST_Y, 23)};
    pio_sim_load(&pio, 0, program, 3);
    start(0, 0);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, ((uint32_t)inner << 16U) | chain));
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX16(chain, pio_sim_sm_get_instruction(&pio, 0));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_nop());
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_HEX16(inner, pio_sim_sm_get_instruction(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(2, pio_sim_sm_get_pc(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(17, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(2, pio_sim_sm_get_pc(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(23, pio_sim_sm_get_y(&pio, 0));
}

static void test_stalled_host_word_overwrites_exec_latch(void)
{
    const uint16_t pull = pio_sim_encode_pull(false, true);
    const uint16_t program[] = {pull,
                                pio_sim_encode_mov(PIO_MOV_DST_EXEC, PIO_MOV_NONE, PIO_SRC_OSR),
                                pio_sim_encode_set(PIO_DST_Y, 23)};
    pio_sim_load(&pio, 0, program, 3);
    start(0, 0);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, pio_sim_encode_set(PIO_DST_X, 17)));
    pio_sim_run(&pio, 2);
    pio_sim_sm_exec(&pio, 0, pull);
    TEST_ASSERT_TRUE(pio_sim_sm_is_exec_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_HEX16(pull, pio_sim_sm_get_instruction(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 123));
    pio_sim_run(&pio, 2);
    TEST_ASSERT_FALSE(pio_sim_sm_is_exec_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(123, pio_sim_sm_get_osr(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(0, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(23, pio_sim_sm_get_y(&pio, 0));
}

static void test_replacing_a_stalled_instruction_starts_a_new_irq_wait(void)
{
    const uint16_t pull = pio_sim_encode_pull(false, true);
    const uint16_t wait = pio_sim_encode_irq(false, true, 3);
    pio_sim_load(&pio, 0, &pull, 1);
    start(0, 0);
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
    pio_sim_load(&pio, 0, &wait, 1);
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 3));
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
    pio_sim_irq_clear(&pio, 3);
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 3));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&pio, 0));
}

/* RP2040 3.2.6 / RP2350 11.2.7. */
static void test_irq_set_wins_in_both_orders(void)
{
    const uint16_t program[] = {pio_sim_encode_irq(false, false, 0),
                                pio_sim_encode_irq(true, false, 0)};
    pio_sim_load(&pio, 0, program, 2);
    for (uint8_t i = 0; i < 2; i++) {
        pio_sim_irq_clear(&pio, 0);
        start(0, i);
        start(1, (uint8_t)(1U - i));
        pio_sim_tick(&pio);
        TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 0));
    }
}

static void test_irq_waiters_sample_same_flag(void)
{
    const uint16_t wait = pio_sim_encode_wait(1, PIO_WAIT_IRQ, 3);
    pio_sim_load(&pio, 0, &wait, 1);
    start(0, 0);
    start(1, 0);
    pio_sim_irq_force(&pio, 3, true);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&pio, 1));
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 3));
}

/* RP2040 3.5.6.1 / RP2350 11.5.6.1. */
static void test_direction_priority_lasts_one_cycle(void)
{
    const uint16_t program[] = {pio_sim_encode_set(PIO_DST_PINDIRS, 1),
                                pio_sim_encode_set(PIO_DST_PINDIRS, 1),
                                pio_sim_encode_set(PIO_DST_PINDIRS, 0), pio_sim_encode_nop()};
    sm_config_set_set_pins(&config, 0, 1);
    pio_sim_load(&pio, 0, program, 4);
    start(0, 0);
    start(1, 2);
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 0));
}

static void test_gpio_loopback_latency(void)
{
    const uint16_t program[] = {pio_sim_encode_set(PIO_DST_PINS, 1),
                                pio_sim_encode_wait(1, PIO_WAIT_GPIO, 0)};
    sm_config_set_set_pins(&config, 0, 1);
    for (uint8_t bypass = 0; bypass < 2; bypass++) {
        pio_sim_init(&pio);
        pio_sim_set_input_sync_bypass(&pio, bypass);
        pio_sim_load(&pio, 0, program, 2);
        pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
        start(0, 0);
        pio_sim_run(&pio, bypass ? 2U : 4U);
        TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
        pio_sim_tick(&pio);
        TEST_ASSERT_EQUAL_UINT8(2, pio_sim_sm_get_pc(&pio, 0));
    }
}

static void test_sync_bypass_is_local_to_the_block(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_group_t g;
    pio_sim_t *blocks[] = {&pio, &other};
    pio_sim_group_init_shared(&g, blocks, 2);
    const uint16_t wait = pio_sim_encode_wait(1, PIO_WAIT_GPIO, 0);
    pio_sim_load(&pio, 0, &wait, 1);
    pio_sim_load(&other, 0, &wait, 1);
    start(0, 0);
    pio_sim_sm_set_enabled(&other, 0, true);
    pio_sim_set_input_sync_bypass(&pio, 1);
    pio_sim_set_pin(&other, 0, true);
    pio_sim_group_run(&g, 2);
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0, pio_sim_sm_get_pc(&other, 0));
    pio_sim_group_run(&g, 2);
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&other, 0));
}

static void test_regrouping_preserves_block_latches(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_group_t group;
    pio_sim_t *blocks[] = {&pio, &other};
    for (uint8_t i = 0; i < 2; i++) {
        sm_config_set_set_pins(&config, i, 1);
        pio_sim_sm_init(blocks[i], 0, 0, &config);
        pio_sim_sm_set_consecutive_pindirs(blocks[i], 0, i, 1, true);
        pio_sim_sm_exec(blocks[i], 0, pio_sim_encode_set(PIO_DST_PINS, 1));
    }
    pio_sim_group_init_shared(&group, blocks, 2);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&other, 0));
    pio_sim_sm_exec(&other, 0, pio_sim_encode_set(PIO_DST_PINS, 0));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 1));

    pio_sim_group_init(&group, blocks, 2);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&other, 0));
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&other, 1));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&other, 1));
    pio_sim_set_pin(&other, 3, true);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 3));
}

#if PIO_SIM_HAS_IRQ_PREVNEXT
static void test_neighbor_irq_sampling_is_order_independent(void)
{
    const uint16_t send = pio_sim_encode_irq(false, false, PIO_IRQ_NEXT | 2U);
    const uint16_t wait = pio_sim_encode_wait(1, PIO_WAIT_IRQ, 2);
    for (uint8_t i = 0; i < 2; i++) {
        pio_sim_t other;
        pio_sim_init(&other);
        pio_sim_init(&pio);
        pio_sim_group_t group;
        pio_sim_t *blocks[] = {i == 0U ? &pio : &other, i == 0U ? &other : &pio};
        pio_sim_group_init(&group, blocks, 2);
        pio_sim_load(&pio, 0, &send, 1);
        pio_sim_load(&other, 0, &wait, 1);
        pio_sim_sm_set_enabled(&pio, 0, true);
        pio_sim_sm_set_enabled(&other, 0, true);
        pio_sim_group_tick(&group);
        TEST_ASSERT_TRUE(pio_sim_irq_get(&other, 2));
        TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&other, 0));
        pio_sim_sm_set_enabled(&pio, 0, false);
        pio_sim_group_tick(&group);
        TEST_ASSERT_FALSE(pio_sim_irq_get(&other, 2));
        TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&other, 0));
    }
}
#endif

/* RP2040 2.1.4 / RP2350 12.6. */
static void test_dma_narrow_write_replication(void)
{
    uint8_t data[] = {0xA5, 0x5A};
    pio_dma_t dma;
    pio_sim_t *blocks[] = {&pio};
    pio_dma_init(&dma, blocks, 1);
    dma_channel_config dc = pio_dma_channel_get_default_config(0);
    for (uint8_t size = 0; size < 2; size++) {
        channel_config_set_transfer_data_size(&dc, (pio_dma_size_t)size);
        pio_dma_channel_configure(&dma, 0, &dc, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(data), 1,
                                  true);
        TEST_ASSERT_TRUE(pio_dma_tick(&dma));
        pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true));
        TEST_ASSERT_EQUAL_HEX32(size == 0 ? 0xA5A5A5A5U : 0x5AA55AA5U, pio_sim_sm_get_osr(&pio, 0));
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sdk_shift_defaults);
    RUN_TEST(test_restart_preserves_registers_and_fifos);
    RUN_TEST(test_init_clears_only_selected_debug_flags);
    RUN_TEST(test_nonblocking_pull_does_not_signal_drain);
    RUN_TEST(test_autopull_startup_and_streaming);
    RUN_TEST(test_forced_instruction_replacement);
    RUN_TEST(test_forced_instruction_retries_while_disabled);
    RUN_TEST(test_nested_exec_with_immediate_host_word);
    RUN_TEST(test_stalled_host_word_overwrites_exec_latch);
    RUN_TEST(test_replacing_a_stalled_instruction_starts_a_new_irq_wait);
    RUN_TEST(test_irq_set_wins_in_both_orders);
    RUN_TEST(test_irq_waiters_sample_same_flag);
    RUN_TEST(test_direction_priority_lasts_one_cycle);
    RUN_TEST(test_gpio_loopback_latency);
    RUN_TEST(test_sync_bypass_is_local_to_the_block);
    RUN_TEST(test_regrouping_preserves_block_latches);
#if PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_neighbor_irq_sampling_is_order_independent);
#endif
    RUN_TEST(test_dma_narrow_write_replication);
    return UNITY_END();
}
