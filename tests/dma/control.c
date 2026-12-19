/* SPDX-License-Identifier: MIT */
#include "fixture.h"

static void test_chain_to_next_channel(void)
{
    load_echo_prog();
    static uint32_t a[2] = {0x11U, 0x22U};
    static uint32_t b[2] = {0x33U, 0x44U};
    static uint32_t out[4] = {0};
    /* ch0 sends a[], chains to ch2 which sends b[]. ch2 is programmed but not
     * triggered; the chain starts it. */
    dma_channel_config c = pio_dma_channel_get_default_config(2);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 2, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(b), 2, false);
    c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    channel_config_set_chain_to(&c, 2);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(a), 2, true);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(out), pio_dma_addr_rxf(0, 0), 4, true);
    tick_all(150);
    const uint32_t expect[4] = {0x11U, 0x22U, 0x33U, 0x44U};
    for (uint8_t i = 0; i < 4U; i++) {
        TEST_ASSERT_EQUAL_HEX32(expect[i], out[i]);
    }
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 2));
}

#if !defined(PIO_SIM_STRICT) || !PIO_SIM_STRICT
static void test_invalid_chain_wraps_and_invalid_irq_keeps_completion(void)
{
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_chain_to(&c, 200);
    TEST_ASSERT_TRUE(c.chain_to < PIO_SIM_DMA_NUM_CHANNELS);

    load_echo_prog();
    static uint32_t src[2] = {0xAAU, 0xBBU};
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(src), 2, true);
    tick_all(100);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(1, pio_dma_get_intr(&dma));
    pio_dma_irqn_acknowledge_channel(&dma, PIO_SIM_DMA_NUM_IRQS, 0);
    TEST_ASSERT_EQUAL_UINT32(1, pio_dma_get_intr(&dma));
}
#endif

static uint8_t cb_hits;
static uint8_t cb_last_ch;

static void count_cb(pio_dma_t *d, uint8_t ch, void *ctx)
{
    (void)d;
    (void)ctx;
    cb_hits++;
    cb_last_ch = ch;
}

static void test_irq_on_complete_and_ack(void)
{
    static uint32_t src[2] = {1, 2};
    static uint32_t dst[2] = {0};
    cb_hits = 0;
    pio_dma_channel_set_callback(&dma, 3, count_cb, NULL);
    pio_dma_irqn_set_channel_enabled(&dma, 0, 3, true);
    dma_channel_config c = pio_dma_channel_get_default_config(3);
    channel_config_set_write_increment(&c, true);
    pio_dma_channel_configure(&dma, 3, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 2, true);
    tick_all(4);
    TEST_ASSERT_EQUAL_UINT8(1U, cb_hits);
    TEST_ASSERT_EQUAL_UINT8(3U, cb_last_ch);
    TEST_ASSERT_EQUAL_HEX32(1U << 3U, pio_dma_get_intr(&dma));
    TEST_ASSERT_EQUAL_HEX32(1U << 3U, pio_dma_get_ints(&dma, 0));
    TEST_ASSERT_EQUAL_HEX32(0U, pio_dma_get_ints(&dma, 1)); /* not enabled there */
    TEST_ASSERT_TRUE(pio_dma_irqn_get_channel_status(&dma, 0, 3));
    pio_dma_irqn_acknowledge_channel(&dma, 0, 3);
    TEST_ASSERT_EQUAL_HEX32(0U, pio_dma_get_intr(&dma));
    /* INTF forces a line regardless of INTR. */
    pio_dma_irqn_force_channel(&dma, 1, 5, true);
    TEST_ASSERT_EQUAL_HEX32(1U << 5U, pio_dma_get_intf(&dma, 1));
    TEST_ASSERT_EQUAL_HEX32(1U << 5U, pio_dma_get_ints(&dma, 1));
    pio_dma_irqn_force_channel(&dma, 1, 5, false);
    TEST_ASSERT_EQUAL_HEX32(0, pio_dma_get_intf(&dma, 1));
    TEST_ASSERT_EQUAL_HEX32(0U, pio_dma_get_ints(&dma, 1));
}

static void reconfigure_on_completion(pio_dma_t *d, uint8_t ch, void *ctx)
{
    uint32_t *words = ctx;
    TEST_ASSERT_EQUAL_UINT8(0, ch);
    TEST_ASSERT_EQUAL_UINT32(words[0], words[1]);
    TEST_ASSERT_EQUAL_UINT32(0, pio_dma_channel_get_trans_count(d, ch));
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(d, ch));
    TEST_ASSERT_TRUE(pio_dma_irqn_get_channel_status(d, 0, ch));
    pio_dma_irqn_acknowledge_channel(d, 0, ch);
    pio_dma_channel_set_callback(d, ch, NULL, NULL);

    /* The next transfer on this channel has no chain. */
    dma_channel_config c = pio_dma_channel_get_default_config(ch);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(d, ch, &c, pio_dma_addr_mem(&words[3]),
                                                   pio_dma_addr_mem(&words[0]), 1, false));
}

static void test_completion_callback_preserves_original_chain(void)
{
    uint32_t words[] = {42, 0, 0, 0};
    dma_channel_config c = pio_dma_channel_get_default_config(1);
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(&words[2]), pio_dma_addr_mem(&words[1]),
                              1, false);
    c = pio_dma_channel_get_default_config(0);
    channel_config_set_chain_to(&c, 1);
    pio_dma_irqn_set_channel_enabled(&dma, 0, 0, true);
    pio_dma_channel_set_callback(&dma, 0, reconfigure_on_completion, words);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&words[1]), pio_dma_addr_mem(&words[0]),
                              1, true);
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_UINT32(0, pio_dma_get_intr(&dma));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 1));
    TEST_ASSERT_EQUAL_UINT32(0, words[2]);
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_UINT32(42, words[2]);

    pio_dma_start_channel_mask(&dma, 1);
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_UINT32(42, words[3]);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 1));
}

/* Enabling an IRQ mask with bits above the implemented channel count keeps the
 * INTE image clean (only real channels), matching the other register paths. */
static void test_irqn_mask_ignores_out_of_range_bits(void)
{
    pio_dma_irqn_set_channel_mask_enabled(&dma, 0, 0xFFFFFFFFU, true);
    uint32_t valid = (PIO_SIM_DMA_NUM_CHANNELS >= 32U)
                         ? 0xFFFFFFFFU
                         : (((uint32_t)1U << PIO_SIM_DMA_NUM_CHANNELS) - 1U);
    TEST_ASSERT_EQUAL_HEX32(valid, pio_dma_get_inte(&dma, 0));
    pio_dma_irqn_set_channel_mask_enabled(&dma, 0, 0xFFFFFFFFU, false);
    TEST_ASSERT_EQUAL_HEX32(0U, pio_dma_get_inte(&dma, 0));
}

static void test_irq_quiet_defers_to_null_trigger(void)
{
    static uint32_t src[1] = {7};
    static uint32_t dst[1] = {0};
    cb_hits = 0;
    pio_dma_channel_set_callback(&dma, 0, count_cb, NULL);
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_irq_quiet(&c, true);
    channel_config_set_write_increment(&c, true);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 1, true);
    tick_all(3);
    TEST_ASSERT_EQUAL_HEX32(7U, dst[0]);
    TEST_ASSERT_EQUAL_UINT8(0U, cb_hits); /* quiet: completion raised nothing */
    TEST_ASSERT_EQUAL_HEX32(0U, pio_dma_get_intr(&dma));
    /* A null trigger (reload = 0) fires the deferred IRQ. */
    dma.ch[0].trans_count_reload = 0;
    pio_dma_start_channel_mask(&dma, 1U << 0U);
    TEST_ASSERT_EQUAL_UINT8(1U, cb_hits);
    TEST_ASSERT_EQUAL_HEX32(1U << 0U, pio_dma_get_intr(&dma));
}

static void test_abort_midstream_and_retrigger(void)
{
    load_echo_prog();
    static uint32_t in[4] = {1, 2, 3, 4};
    static uint32_t out[4] = {0};
    configure_echo_pair(in, out, 4);
    tick_all(2); /* partway through: both channels still busy */
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
    pio_dma_channel_abort_mask(&dma, (1U << 0U) | (1U << 1U));
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 1));
    TEST_ASSERT_EQUAL_HEX32(0U, pio_dma_get_intr(&dma)); /* abort raises no IRQ */
    /* Retrigger works after an abort (the silicon erratum's observable):
     * reprogram addresses and run to completion. */
    pio_sim_sm_clear_fifos(&pio, 0);
    pio_sim_sm_restart(&pio, 0);
    pio_sim_sm_set_pc(&pio, 0, 0); /* SM_RESTART leaves the interrupted PC intact. */
    configure_echo_pair(in, out, 4);
    tick_all(150);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 1));
    TEST_ASSERT_EQUAL_HEX32(4U, out[3]);
}

/* The single-channel abort wrapper stops just its channel (SDK
 * dma_channel_abort), leaving others untouched. */
static void test_single_channel_abort(void)
{
    load_echo_prog();
    static uint32_t in[4] = {1, 2, 3, 4};
    static uint32_t out[4] = {0};
    configure_echo_pair(in, out, 4);
    tick_all(2);
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 1));
    pio_dma_channel_abort(&dma, 0);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 1)); /* channel 1 untouched */
}

/* A disabled channel makes no progress even while busy; re-enabling resumes it.
 * Guards the chan->en term of the readiness gate (dma_channel_ready). */
static void test_channel_disable_pauses_then_resumes(void)
{
    static uint32_t src[4] = {1, 2, 3, 4};
    static uint32_t dst[4] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, true);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 4, true);
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));

    pio_dma_channel_set_enabled(&dma, 0, false);
    for (int i = 0; i < 8; i++) {
        (void)pio_dma_tick(&dma);
    }
    /* get_trans_count is the count still *remaining*: a paused channel moves
     * nothing, so all four remain and it stays armed (busy). */
    TEST_ASSERT_EQUAL_UINT32(4U, pio_dma_channel_get_trans_count(&dma, 0));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));

    pio_dma_channel_set_enabled(&dma, 0, true);
    for (int i = 0; i < 20; i++) {
        (void)pio_dma_tick(&dma);
    }
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(0U, pio_dma_channel_get_trans_count(&dma, 0)); /* all moved */
    TEST_ASSERT_EQUAL_UINT32(4U, dst[3]);
}

static void test_pacing_timer_quarter_rate(void)
{
    /* Timer 0 at X/Y = 1/4: one transfer every 4 ticks. */
    static uint32_t src[4] = {1, 2, 3, 4};
    static uint32_t dst[4] = {0};
    pio_dma_timer_set_fraction(&dma, 0, 1, 4);
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_TREQ_TIMER(0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 4, true);
    for (int i = 0; i < 8; i++) {
        (void)pio_dma_tick(&dma);
    }
    TEST_ASSERT_EQUAL_UINT32(2U, pio_dma_channel_get_trans_count(&dma, 0)); /* 2 of 4 done */
    for (int i = 0; i < 8; i++) {
        (void)pio_dma_tick(&dma);
    }
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_HEX32(4U, dst[3]);
}

static void test_one_transfer_per_tick_and_priority(void)
{
    /* Two unpaced mem-to-mem channels: only one element moves per tick, and
     * the high-priority channel finishes first. */
    static uint32_t src[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    static uint32_t dst_a[4] = {0};
    static uint32_t dst_b[4] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_write_increment(&c, true);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst_a), pio_dma_addr_mem(src), 4, true);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_write_increment(&c, true);
    channel_config_set_high_priority(&c, true);
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(dst_b), pio_dma_addr_mem(&src[4]), 4,
                              true);
    (void)pio_dma_tick(&dma); /* one element total */
    TEST_ASSERT_EQUAL_UINT32(4U + 3U, pio_dma_channel_get_trans_count(&dma, 0) +
                                          pio_dma_channel_get_trans_count(&dma, 1));
    for (int i = 0; i < 3; i++) {
        (void)pio_dma_tick(&dma);
    }
    /* One high-priority and one normal channel get one slot each per round. */
    TEST_ASSERT_EQUAL_UINT32(2U, pio_dma_channel_get_trans_count(&dma, 1));
    TEST_ASSERT_EQUAL_UINT32(2U, pio_dma_channel_get_trans_count(&dma, 0));
    for (int i = 0; i < 4; i++) {
        (void)pio_dma_tick(&dma);
    }
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_HEX32(8U, dst_b[3]);
    TEST_ASSERT_EQUAL_HEX32(4U, dst_a[3]);
}

static void test_channel_count_matches_platform(void)
{
#if PIO_SIM_PIO_VERSION >= 1
    TEST_ASSERT_EQUAL_UINT32(16U, (uint32_t)PIO_SIM_DMA_NUM_CHANNELS);
    TEST_ASSERT_EQUAL_UINT32(4U, (uint32_t)PIO_SIM_DMA_NUM_IRQS);
#else
    TEST_ASSERT_EQUAL_UINT32(12U, (uint32_t)PIO_SIM_DMA_NUM_CHANNELS);
    TEST_ASSERT_EQUAL_UINT32(2U, (uint32_t)PIO_SIM_DMA_NUM_IRQS);
#endif
}

/* CTRL_TRIG.HIGH_PRIORITY: both high channels run before a single normal
 * slot. The normal slots rotate, including across rounds without a wait. */
static void test_mixed_priority_rounds(void)
{
    static uint32_t src = 11;
    uint32_t dst[4] = {0};
    for (uint8_t ch = 0; ch < 4; ch++) {
        dma_channel_config c = pio_dma_channel_get_default_config(ch);
        channel_config_set_read_increment(&c, false);
        channel_config_set_high_priority(&c, (ch & 1U) != 0U);
        pio_dma_channel_configure(&dma, ch, &c, pio_dma_addr_mem(&dst[ch]), pio_dma_addr_mem(&src),
                                  8, true);
    }
    const uint8_t order[] = {1, 3, 0, 1, 3, 2, 1, 3, 0, 1, 3, 2};
    uint32_t left[] = {8, 8, 8, 8};
    for (unsigned t = 0; t < sizeof(order); t++) {
        TEST_ASSERT_TRUE(pio_dma_tick(&dma));
        left[order[t]]--;
        for (uint8_t ch = 0; ch < 4; ch++) {
            TEST_ASSERT_EQUAL_UINT32(left[ch], pio_dma_channel_get_trans_count(&dma, ch));
        }
    }
}

static void test_high_priority_round_restarts_without_an_idle_tick(void)
{
    const uint8_t last = PIO_SIM_DMA_NUM_CHANNELS - 1U;
    uint32_t src[] = {1, 2, 3};
    uint32_t dst = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(last);
    channel_config_set_high_priority(&c, true);
    pio_dma_channel_configure(&dma, last, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(src), 3,
                              true);
    for (uint32_t i = 0; i < 3U; i++) {
        TEST_ASSERT_TRUE(pio_dma_tick(&dma));
        TEST_ASSERT_EQUAL_UINT32(src[i], dst);
    }
    TEST_ASSERT_FALSE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_HEX32(UINT32_C(1) << last, pio_dma_get_intr(&dma));
}

static void test_trigger_while_busy_or_disabled_is_ignored(void)
{
    uint32_t src[] = {1, 2};
    uint32_t dst = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(src), 2, false);
    pio_dma_channel_set_enabled(&dma, 0, false);
    pio_dma_start_channel_mask(&dma, 1);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    pio_dma_channel_set_enabled(&dma, 0, true);
    pio_dma_start_channel_mask(&dma, 1);
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    pio_dma_start_channel_mask(&dma, 1);
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(2, dst);
}

#if PIO_SIM_HAS_DMA_MODES
/* RP2350 12.6.2.2.1: mode 1 reloads the count, without rewinding cursors. */
static void test_self_trigger_keeps_position_and_chains(void)
{
    uint32_t src[] = {11, 12, 13, 14};
    uint32_t dst[4] = {0};
    uint32_t chain_word = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(1);
    channel_config_set_read_increment(&c, false);
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(&chain_word), pio_dma_addr_mem(src), 1,
                              false);
    c = pio_dma_channel_get_default_config(0);
    channel_config_set_write_increment(&c, true);
    channel_config_set_chain_to(&c, 1);
    uint32_t count = dma_encode_transfer_count_with_self_trigger(2);
    TEST_ASSERT_EQUAL_HEX32(0x10000002U, count);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), count,
                              true);
    tick_all(2);
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 1));
    TEST_ASSERT_EQUAL_UINT32(2, pio_dma_channel_get_trans_count(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(1, pio_dma_get_intr(&dma));
    pio_dma_irqn_acknowledge_channel(&dma, 0, 0);
    tick_all(3);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(src, dst, 4);
    TEST_ASSERT_EQUAL_UINT32(11, chain_word);
    TEST_ASSERT_EQUAL_UINT32(3, pio_dma_get_intr(&dma));
    pio_dma_channel_abort(&dma, 0);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
}

static void test_endless_ring_stops_only_on_abort(void)
{
    _Alignas(8) uint32_t src[] = {17, 23};
    uint32_t dst = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_ring(&c, false, 3);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(src),
                              dma_encode_endless_transfer_count(), true);
    for (unsigned i = 0; i < 65; i++) {
        TEST_ASSERT_TRUE(pio_dma_tick(&dma));
        TEST_ASSERT_EQUAL_UINT32(src[i % 2U], dst);
    }
    TEST_ASSERT_EQUAL_HEX32(0x0FFFFFFFU, pio_dma_channel_get_trans_count(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(0, pio_dma_get_intr(&dma));
    pio_dma_channel_abort(&dma, 0);
    TEST_ASSERT_FALSE(pio_dma_tick(&dma));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(src),
                              0xF0000000U, true);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
}

static void test_reverse_and_double_increment(void)
{
    _Alignas(4) uint8_t src[] = {1, 2, 3, 4};
    uint8_t dst[8] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_address_update_type(&c, DMA_ADDRESS_UPDATE_DECREMENT);
    channel_config_set_write_address_update_type(&c, DMA_ADDRESS_UPDATE_INCREMENT_BY_TWO);
    channel_config_set_ring(&c, false, 2);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 4, true);
    tick_all(4);
    const uint8_t expected[] = {1, 0, 4, 0, 3, 0, 2, 0};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, dst, 8);
    channel_config_set_read_address_update_type(&c, DMA_ADDRESS_UPDATE_INCREMENT_BY_TWO);
    channel_config_set_write_address_update_type(&c, DMA_ADDRESS_UPDATE_DECREMENT);
    channel_config_set_ring(&c, false, 0);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&src[3]), pio_dma_addr_mem(dst), 4,
                              true);
    tick_all(4);
    const uint8_t reversed[] = {2, 3, 4, 1};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(reversed, src, 4);
}

#else
static void test_rp2040_has_32_bit_count(void)
{
    TEST_ASSERT_EQUAL_HEX32(UINT32_MAX, dma_encode_transfer_count(UINT32_MAX));
}
#endif

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_mixed_priority_rounds);
    RUN_TEST(test_high_priority_round_restarts_without_an_idle_tick);
    RUN_TEST(test_trigger_while_busy_or_disabled_is_ignored);
#if PIO_SIM_HAS_DMA_MODES
    RUN_TEST(test_self_trigger_keeps_position_and_chains);
    RUN_TEST(test_endless_ring_stops_only_on_abort);
    RUN_TEST(test_reverse_and_double_increment);
#endif
#if !PIO_SIM_HAS_DMA_MODES
    RUN_TEST(test_rp2040_has_32_bit_count);
#endif
    RUN_TEST(test_chain_to_next_channel);
#if !defined(PIO_SIM_STRICT) || !PIO_SIM_STRICT
    RUN_TEST(test_invalid_chain_wraps_and_invalid_irq_keeps_completion);
#endif
    RUN_TEST(test_irq_on_complete_and_ack);
    RUN_TEST(test_completion_callback_preserves_original_chain);
    RUN_TEST(test_irqn_mask_ignores_out_of_range_bits);
    RUN_TEST(test_irq_quiet_defers_to_null_trigger);
    RUN_TEST(test_abort_midstream_and_retrigger);
    RUN_TEST(test_single_channel_abort);
    RUN_TEST(test_channel_disable_pauses_then_resumes);
    RUN_TEST(test_pacing_timer_quarter_rate);
    RUN_TEST(test_one_transfer_per_tick_and_priority);
    RUN_TEST(test_channel_count_matches_platform);
    return UNITY_END();
}
