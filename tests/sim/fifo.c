/* SPDX-License-Identifier: MIT */
#include "fixture.h"

static void test_out_shift_left_takes_top_bits(void)
{
    sm_config_set_out_shift(&cfg, false, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        /* top 4 bits of OSR */
        pio_sim_encode_out(PIO_DST_X, 4),
    };
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, 0xC000000A);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(0xCU, pio.sm[0].x); /* top nibble */
}

static void test_out_autopull_refills(void)
{
    sm_config_set_out_shift(&cfg, true, true, 8);
    const uint16_t prog[] = {pio_sim_encode_out(PIO_DST_X, 8)};
    load_prog(prog, 1);
    pio_sim_sm_put(&pio, 0, 0x11);
    pio_sim_sm_put(&pio, 0, 0x22);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_INT(PIO_STALL_REFILL, pio_sim_sm_get_stall_reason(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(0x11U, pio.sm[0].x);
    TEST_ASSERT_EQUAL_UINT32(0x22U, pio_sim_sm_get_osr(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(0x22U, pio.sm[0].x);
}

/* An OUT can refill the OSR as it shifts out the previous word. */
static void test_out_autopull_background_refill(void)
{

    sm_config_set_out_shift(&cfg, true, true, 32);
    const uint16_t prog[] = {
        pio_sim_encode_out(PIO_DST_NULL, 32), /* discard; exhausts the OSR */
        pio_sim_encode_mov(PIO_DST_X, PIO_MOV_NONE, PIO_SRC_OSR),
    };
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, 0xAAAAAAAAU);
    pio_sim_sm_put(&pio, 0, 0xBBBBBBBBU);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].osr_count);
    TEST_ASSERT_EQUAL_HEX32(0xBBBBBBBBU, pio_sim_sm_get_osr(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_HEX32(0xBBBBBBBBU, pio.sm[0].x);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].osr_count); /* refilled, nothing consumed */
    TEST_ASSERT_FALSE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL) != 0U);
}

static void test_out_autopull_streams_word_per_cycle(void)
{
    /* After the initial refill, one OUT commits per cycle. */
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_wrap(&cfg, 0, 0); /* single-instruction loop */
    const uint16_t prog[] = {pio_sim_encode_out(PIO_DST_NULL, 32),
                             pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    load_prog(prog, 2);
    for (uint8_t i = 0; i < 4U; i++) {
        pio_sim_sm_put(&pio, 0, i);
    }
    pio_sim_run(&pio, 5);
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(32U, pio.sm[0].osr_count); /* last word fully shifted */
    TEST_ASSERT_FALSE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL) != 0U);
}

static void test_out_autopull_empty_then_fed_stalls_one_extra_cycle(void)
{
    /* An OUT that finds OSR exhausted and TX empty stalls with TXSTALL; after
     * a word is pushed it cannot complete the same cycle the refill happens.
     * The OUT commits on the following SM cycle (§3.5.4.1). */
    sm_config_set_out_shift(&cfg, true, true, 32);
    const uint16_t prog[] = {pio_sim_encode_out(PIO_DST_X, 32),
                             pio_sim_encode_jmp(PIO_COND_ALWAYS, 1)};
    load_prog(prog, 2);
    pio_sim_run(&pio, 2); /* OSR empty at reset + TX empty: OUT stalls */
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_INT(PIO_STALL_TX, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_TRUE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL) != 0U);
    pio_sim_sm_put(&pio, 0, 0x12345678U);
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_INT(PIO_STALL_REFILL, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0U, pio_sim_sm_get_pc(&pio, 0));
    TEST_ASSERT_EQUAL_HEX32(0x12345678U, pio_sim_sm_get_osr(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_HEX32(0x12345678U, pio.sm[0].x);
    TEST_ASSERT_EQUAL_INT(PIO_STALL_NONE, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1U, pio_sim_sm_get_pc(&pio, 0)); /* moved on */
}

static void test_run_until_tx_drained_waits_for_osr(void)
{
    /* Stream two words out a pin with autopull: run_until_tx_empty returns
     * while the last word is still shifting from the OSR; _drained returns
     * only once the SM stalls on truly exhausted data. */
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_out_pins(&cfg, 0, 1);
    sm_config_set_wrap(&cfg, 0, 0);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    const uint16_t prog[] = {pio_sim_encode_out(PIO_DST_PINS, 1),
                             pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, 0xFFFFFFFFU);
    pio_sim_sm_put(&pio, 0, 0xFFFFFFFFU);

    uint64_t t_empty = pio_sim_run_until_tx_empty(&pio, 0, 1000);
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    TEST_ASSERT_TRUE(t_empty < 40U); /* FIFO empty well before 64 bits are out */

    uint64_t t_drained = pio_sim_run_until_tx_drained(&pio, 0, 1000);
    TEST_ASSERT_TRUE(t_drained < 1000U);            /* did stall, not time out */
    TEST_ASSERT_TRUE((t_empty + t_drained) >= 64U); /* all 64 bits shifted */
    TEST_ASSERT_EQUAL_UINT8(32U, pio_sim_sm_get_osr_count(&pio, 0));
}

static void test_autopull_background_refill_without_out(void)
{
    /* The refill is not tied to OUT: after a push, an SM parked on non-OUT
     * instructions still tops up its OSR, so JMP !OSRE sees a full OSR and a
     * PULL acts as a no-op barrier instead of popping a second word. */
    sm_config_set_out_shift(&cfg, true, true, 32);
    const uint16_t prog[] = {
        pio_sim_encode_jmp(PIO_COND_NOTOSRE, 2), /* taken once the OSR holds data */
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 0),  /* else keep polling */
        pio_sim_encode_pull(false, true),        /* barrier: OSR already full */
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 3),  /* park */
    };
    load_prog(prog, 4);
    pio_sim_run(&pio, 2); /* OSR exhausted at reset + TX empty: still polling */
    TEST_ASSERT_EQUAL_UINT8(0U, pio_sim_sm_get_pc(&pio, 0));
    pio_sim_sm_put(&pio, 0, 0xCAFEF00DU);
    pio_sim_sm_put(&pio, 0, 0xDEADBEEFU);
    /* The first polling JMP coincides with refill. The next sees the word. */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0xCAFEF00DU, pio.sm[0].osr);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].osr_count);
    TEST_ASSERT_EQUAL_UINT8(1U, pio_sim_sm_get_pc(&pio, 0));
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT8(2U, pio_sim_sm_get_pc(&pio, 0));
    pio_sim_run(&pio, 1); /* pull: no-op barrier, must not pop 0xDEADBEEF */
    TEST_ASSERT_EQUAL_HEX32(0xCAFEF00DU, pio.sm[0].osr);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].tx.count);
    TEST_ASSERT_EQUAL_UINT8(3U, pio_sim_sm_get_pc(&pio, 0));
}

/* With autopull enabled, PULL is a no-op (a barrier) while the OSR is full.
 * It must not pop and discard another TX word (RP2040 §3.5.4.2). */
static void test_pull_noop_when_autopull_osr_full(void)
{
    sm_config_set_out_shift(&cfg, true, true, 32);
    const uint16_t prog[] = {
        pio_sim_encode_out(PIO_DST_X, 32), /* autopulls word A into OSR, X <- A */
        pio_sim_encode_pull(false, true),  /* OSR already refilled with B: no-op */
        pio_sim_encode_mov(PIO_DST_Y, PIO_MOV_NONE, PIO_SRC_OSR),
    };
    load_prog(prog, 3);
    pio_sim_sm_put(&pio, 0, 0xAAAAAAAAU);
    pio_sim_sm_put(&pio, 0, 0xBBBBBBBBU);
    pio_sim_sm_put(&pio, 0, 0xCCCCCCCCU);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAU, pio.sm[0].x);
    TEST_ASSERT_EQUAL_HEX32(0xBBBBBBBBU, pio.sm[0].y); /* PULL did not clobber OSR */
    TEST_ASSERT_EQUAL_UINT8(1U, pio_sim_sm_get_tx_fifo_level(&pio, 0)); /* C still queued */
}

/* Counterpart: with autopull enabled but the OSR only *partially* consumed,
 * PULL executes normally, discarding the residue and loading a fresh word;
 * the datasheet's no-op rule applies only to a full OSR (§3.4.7: "any PULL
 * instruction is a no-op when the OSR is full"). Programs rely on this to
 * realign on a transfer boundary after a sequence that did not consume a
 * whole word (e.g. a JTAG prologue's `pull` after an odd-length scan). */
static void test_pull_discards_residue_when_osr_partially_consumed(void)
{
    sm_config_set_out_shift(&cfg, true, true, 32);
    const uint16_t prog[] = {
        pio_sim_encode_out(PIO_DST_X, 8), /* consume 8 bits: OSR keeps a residue */
        pio_sim_encode_pull(false, true), /* OSR not full: discard residue, load B */
        pio_sim_encode_mov(PIO_DST_Y, PIO_MOV_NONE, PIO_SRC_OSR),
    };
    load_prog(prog, 3);
    pio_sim_sm_put(&pio, 0, 0xDEADBEA5U);
    pio_sim_sm_put(&pio, 0, 0xBBBBBBBBU);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_EQUAL_HEX32(0xA5U, pio.sm[0].x);            /* low 8 bits of word A  */
    TEST_ASSERT_EQUAL_HEX32(0xBBBBBBBBU, pio.sm[0].y);      /* PULL reloaded, no residue */
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0)); /* B was consumed by PULL */
}

static void test_in_pins_shift_left(void)
{
    sm_config_set_in_pins(&cfg, 0);
    sm_config_set_in_shift(&cfg, false, false, 32);
    pio_sim_set_pin(&pio, 0, true);
    pio_sim_set_pin(&pio, 1, true);
    const uint16_t prog[] = {pio_sim_encode_in(PIO_SRC_PINS, 4)};
    load_prog(prog, 1);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT32(0x3U, pio.sm[0].isr);
    TEST_ASSERT_EQUAL_UINT8(4U, pio.sm[0].isr_count);
}

static void test_in_autopush_to_rx(void)
{
    sm_config_set_in_pins(&cfg, 0);
    sm_config_set_in_shift(&cfg, false, true, 8);
    pio_sim_set_pin(&pio, 0, true); /* sample 0x...1 each time */
    const uint16_t prog[] = {pio_sim_encode_in(PIO_SRC_PINS, 8)};
    load_prog(prog, 1);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_FALSE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    uint32_t w = 0;
    TEST_ASSERT_TRUE(pio_sim_sm_get(&pio, 0, &w));
    TEST_ASSERT_EQUAL_UINT32(0x01U, w);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count); /* reset after push */
}

static void test_pull_blocks_until_tx(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_set(PIO_DST_X, 5),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 4); /* stalls on pull (empty FIFO) */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].x);
    pio_sim_sm_put(&pio, 0, 0xDEAD);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(0xDEADU, pio.sm[0].osr);
    TEST_ASSERT_EQUAL_UINT32(5U, pio.sm[0].x);
}

static void test_pull_noblock_on_empty_copies_x(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 12),
        /* noblock */
        pio_sim_encode_pull(false, false),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(12U, pio.sm[0].osr); /* OSR <- X on empty noblock */
}

static void test_push_blocks_when_rx_full(void)
{
    sm_config_set_in_shift(&cfg, false, false, 32);
    /* Fill RX (depth 4) then a 5th push stalls. */
    const uint16_t prog[] = {
        pio_sim_encode_in(PIO_SRC_X, 1),
        pio_sim_encode_push(false, true),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 100);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_full(&pio, 0));
    TEST_ASSERT_EQUAL_INT(PIO_STALL_RX, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(4U, pio.sm[0].rx.count);
}

/* Autopush crossing the threshold on a TX-joined SM (RX capacity 0) must stall
 * with RXSTALL, never drain. This is the zero-capacity is_rx_fifo_full boundary on the
 * autopush path. The IN stalls before shifting, so the ISR is untouched. */
static void test_autopush_into_tx_joined_sm_stalls(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX); /* RX cap = 0 */
    sm_config_set_in_shift(&cfg, false, true, 8);    /* autopush at 8 bits */
    const uint16_t prog[] = {pio_sim_encode_in(PIO_SRC_X, 8)};
    load_prog(prog, 1);
    pio.sm[0].x = 0xFFU;
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE((pio.sm[0].fdebug & PIO_FDEBUG_RXSTALL) != 0U);
    TEST_ASSERT_EQUAL_INT(PIO_STALL_RX, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].rx.count);  /* nothing drained */
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count); /* stalled before shifting */
}

static void test_fifo_join_rx_depth_8(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX);
    sm_config_set_in_shift(&cfg, false, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_in(PIO_SRC_X, 1),
        pio_sim_encode_push(false, true),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 200);
    TEST_ASSERT_EQUAL_UINT8(8U, pio.sm[0].rx.count);       /* 8-deep when joined */
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_full(&pio, 0)); /* TX cap 0 → always full */
}

/* pio_sim_sm_set_config preserves queued FIFO words when the FIFO-join config
 * is unchanged (matching the SDK / silicon: the FIFOs clear only as a side
 * effect of an FJOIN change), but a join change clears both. */
static void test_set_config_preserves_fifo_unless_join_changes(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    pio_sim_sm_init(&pio, 0, 0, &c);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 0xABCDU));
    TEST_ASSERT_FALSE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));

    /* Re-applying the same (unchanged-join) config must NOT drop the word. */
    pio_sim_sm_set_config(&pio, 0, &c);
    TEST_ASSERT_FALSE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));

    /* Changing the join clears both FIFOs (the SHIFTCTRL FJOIN side effect). */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sim_sm_set_config(&pio, 0, &c);
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
}

/* pio_sim_sm_init clears the FIFOs unconditionally even when the join is
 * unchanged (mirrors pio_sm_init's explicit pio_sm_clear_fifos call). */
static void test_sm_init_clears_fifos_even_without_join_change(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    pio_sim_sm_init(&pio, 0, 0, &c);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 0x11U));
    pio_sim_sm_init(&pio, 0, 0, &c); /* same join, but init always clears */
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
}

static void test_in_autopush_full_does_not_reshift(void)
{
    sm_config_set_in_pins(&cfg, 0);
    sm_config_set_in_shift(&cfg, false, true, 8);
    pio_sim_set_pin(&pio, 0, true); /* each sample = 0x01 */
    const uint16_t prog[] = {pio_sim_encode_in(PIO_SRC_PINS, 8)};
    load_prog(prog, 1);
    pio_sim_sync_settle(&pio);

    /* Four pushes fill the 4-deep RX FIFO; the next IN must stall. */
    pio_sim_run(&pio, 4);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_full(&pio, 0));

    /* Many stalled cycles: the ISR must stay empty, not accumulate reshifts. */
    pio_sim_run(&pio, 20);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].isr);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count);

    /* Freeing a slot lets exactly one fresh sample through, uncorrupted. */
    uint32_t w = 0;
    TEST_ASSERT_TRUE(pio_sim_sm_get(&pio, 0, &w));
    TEST_ASSERT_EQUAL_UINT32(0x01U, w);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_full(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count);
}

static void test_fdebug_flags(void)
{
    /* PULL (blocking) on an empty TX FIFO stalls -> TXSTALL. */
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 0),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL) != 0U);
    pio_sim_sm_clear_fdebug(&pio, 0, PIO_FDEBUG_TXSTALL);
    TEST_ASSERT_EQUAL_UINT8(0U, (uint8_t)(pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL));

    /* Host overflow -> TXOVER; levels track occupancy. */
    for (uint32_t i = 0; i < 4U; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, i));
    }
    TEST_ASSERT_EQUAL_UINT8(4U, pio_sim_sm_get_tx_fifo_level(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_sm_put(&pio, 0, 99U));
    TEST_ASSERT_TRUE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXOVER) != 0U);

    /* Host underflow -> RXUNDER. */
    uint32_t w;
    TEST_ASSERT_FALSE(pio_sim_sm_get(&pio, 0, &w));
    TEST_ASSERT_TRUE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_RXUNDER) != 0U);
    TEST_ASSERT_EQUAL_UINT8(0U, pio_sim_sm_get_rx_fifo_level(&pio, 0));
}

/* SM_RESTART preserves FDEBUG. The SDK init routine explicitly clears it. */
static void test_only_init_clears_fdebug(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true), /* blocking PULL on empty TX -> TXSTALL */
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 0),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL) != 0U);

    pio_sim_sm_restart(&pio, 0); /* restart preserves it... */
    TEST_ASSERT_TRUE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL) != 0U);
    pio_sim_sm_init(&pio, 0, 0, &cfg);
    TEST_ASSERT_EQUAL_UINT8(0U, (uint8_t)(pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_TXSTALL));
}

static void test_fifo_join_survives_restart(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX);
    pio_sim_sm_set_config(&pio, 0, &cfg);
    TEST_ASSERT_EQUAL_UINT8(PIO_SIM_FIFO_MAX, pio.sm[0].rx.cap);
    pio_sim_sm_restart(&pio, 0); /* must not revert the 8-deep join to 4+4 */
    TEST_ASSERT_EQUAL_UINT8(PIO_SIM_FIFO_MAX, pio.sm[0].rx.cap);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].tx.cap);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].rx.count); /* empty before restart */
}

static void test_clear_fifos(void)
{
    pio_sim_sm_put(&pio, 0, 1U);
    pio_sim_sm_put(&pio, 0, 2U);
    TEST_ASSERT_FALSE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    pio_sim_sm_clear_fifos(&pio, 0);
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
}

static void test_in_pins_shift_right(void)
{
    sm_config_set_in_pins(&cfg, 0);
    sm_config_set_in_shift(&cfg, true, false, 32); /* shift right */
    pio_sim_set_pin(&pio, 0, true);
    pio_sim_set_pin(&pio, 1, true); /* 4-bit sample = 0b0011 = 3 */
    const uint16_t prog[] = {pio_sim_encode_in(PIO_SRC_PINS, 4)};
    load_prog(prog, 1);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 1);
    /* right shift: isr = (isr >> 4) | (data << 28) = 3 << 28. */
    TEST_ASSERT_EQUAL_HEX32(0x30000000U, pio.sm[0].isr);
    TEST_ASSERT_EQUAL_UINT8(4U, pio.sm[0].isr_count);
}

static void test_push_iffull_noop_below_threshold(void)
{
    /* push threshold 32; in x,1 leaves isr_count=1 < 32, so `push iffull` is a
     * no-op, so nothing reaches the RX FIFO and the ISR is retained. */
    sm_config_set_in_shift(&cfg, false, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 1),
        pio_sim_encode_in(PIO_SRC_X, 1),
        pio_sim_encode_push(true, true), /* iffull, block */
    };
    load_prog(prog, 3);
    pio_sim_run(&pio, 3);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1U, pio.sm[0].isr_count);
}

static void test_pull_ifempty_noop_when_osr_not_empty(void)
{
    /* pull threshold 32; after out null,1 the OSR shift count is 1 < 32, so
     * `pull ifempty` is a no-op and does not consume the second queued word. */
    sm_config_set_out_shift(&cfg, true, false, 32); /* shift right */
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),        /* OSR <- A */
        pio_sim_encode_out(PIO_OUT_DST_NULL, 1), /* osr_count = 1 */
        pio_sim_encode_pull(true, true),         /* ifempty: no-op */
    };
    load_prog(prog, 3);
    pio_sim_sm_put(&pio, 0, 0xAAAAAAAAU); /* A, pulled */
    pio_sim_sm_put(&pio, 0, 0x12345678U); /* B, must stay queued */
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT8(1U, pio.sm[0].tx.count); /* B still in TX FIFO */
}

static void test_push_noblock_on_full_rx_drops_and_clears_isr(void)
{
    /* All-noblock pushes: the first four fill the depth-4 RX FIFO, and the fifth
     * push drops the word, clears the ISR, and sets RXSTALL. The 3-instruction
     * loop never stalls, so the fifth push lands exactly at cycle 15 (5 * 3);
     * stopping there makes the post-drop ISR state deterministic. */
    sm_config_set_in_shift(&cfg, false, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 1),
        pio_sim_encode_in(PIO_SRC_X, 8),   /* isr = 1, isr_count = 8 */
        pio_sim_encode_push(false, false), /* noblock push */
    };
    load_prog(prog, 3);
    pio_sim_run(&pio, 15);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_full(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(4U, pio.sm[0].rx.count);
    TEST_ASSERT_TRUE((pio_sim_sm_get_fdebug(&pio, 0) & PIO_FDEBUG_RXSTALL) != 0U);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count); /* ISR cleared on the drop */
}

/* An autopush threshold of 0 encodes 32: autopush fires only after exactly 32
 * bits, not immediately. */
static void test_autopush_threshold_zero_means_32(void)
{
    sm_config_set_in_shift(&cfg, false, true, 0); /* autopush, threshold 0 == 32 */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 1),
        pio_sim_encode_in(PIO_SRC_X, 16),
        pio_sim_encode_in(PIO_SRC_X, 16),
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 1),
    };
    load_prog(prog, 4);
    pio_sim_run(&pio, 2);                                   /* set x, in 16 → count 16 */
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0)); /* no autopush below 32 */
    pio_sim_run(&pio, 1);                                   /* in 16 → count 32 → autopush */
    TEST_ASSERT_FALSE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
}

/* Complement to the no-op-below-threshold tests: the conditional push/pull DO
 * fire once the shift count reaches the threshold exactly. */
static void test_push_iffull_fires_at_threshold(void)
{
    sm_config_set_in_shift(&cfg, false, false, 8);
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 1),
        pio_sim_encode_in(PIO_SRC_X, 8), /* isr_count = 8 == threshold */
        pio_sim_encode_push(true, true), /* iffull: fires */
    };
    load_prog(prog, 3);
    pio_sim_run(&pio, 3);
    TEST_ASSERT_FALSE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count);
}

static void test_pull_ifempty_fires_at_threshold(void)
{
    sm_config_set_out_shift(&cfg, true, false, 8);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),        /* OSR <- A */
        pio_sim_encode_out(PIO_OUT_DST_NULL, 8), /* osr_count = 8 == threshold */
        pio_sim_encode_pull(true, true),         /* ifempty: fires, consumes B */
    };
    load_prog(prog, 3);
    pio_sim_sm_put(&pio, 0, 0xAAAAAAAAU); /* A */
    pio_sim_sm_put(&pio, 0, 0x12345678U); /* B */
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].tx.count); /* B consumed */
}

/* A joined SM's unavailable FIFO reads BOTH full and empty in FSTAT
 * (RP2040 §3.5.4 / RP2350 §11.5.4). */
static void test_joined_fifo_reads_full_and_empty(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX); /* TX unavailable */
    const uint16_t prog[] = {pio_sim_encode_nop()};
    load_prog(prog, 1);
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_full(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));

    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX); /* RX unavailable */
    pio_sim_sm_set_config(&pio, 0, &cfg);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_full(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_out_shift_left_takes_top_bits);
    RUN_TEST(test_out_autopull_refills);
    RUN_TEST(test_out_autopull_background_refill);
    RUN_TEST(test_out_autopull_streams_word_per_cycle);
    RUN_TEST(test_out_autopull_empty_then_fed_stalls_one_extra_cycle);
    RUN_TEST(test_autopull_background_refill_without_out);
    RUN_TEST(test_run_until_tx_drained_waits_for_osr);
    RUN_TEST(test_pull_noop_when_autopull_osr_full);
    RUN_TEST(test_pull_discards_residue_when_osr_partially_consumed);
    RUN_TEST(test_in_pins_shift_left);
    RUN_TEST(test_in_autopush_to_rx);
    RUN_TEST(test_pull_blocks_until_tx);
    RUN_TEST(test_pull_noblock_on_empty_copies_x);
    RUN_TEST(test_push_blocks_when_rx_full);
    RUN_TEST(test_in_pins_shift_right);
    RUN_TEST(test_push_iffull_noop_below_threshold);
    RUN_TEST(test_pull_ifempty_noop_when_osr_not_empty);
    RUN_TEST(test_push_noblock_on_full_rx_drops_and_clears_isr);
    RUN_TEST(test_autopush_into_tx_joined_sm_stalls);
    RUN_TEST(test_fifo_join_rx_depth_8);
    RUN_TEST(test_set_config_preserves_fifo_unless_join_changes);
    RUN_TEST(test_sm_init_clears_fifos_even_without_join_change);
    RUN_TEST(test_in_autopush_full_does_not_reshift);
    RUN_TEST(test_fdebug_flags);
    RUN_TEST(test_only_init_clears_fdebug);
    RUN_TEST(test_fifo_join_survives_restart);
    RUN_TEST(test_clear_fifos);
    RUN_TEST(test_autopush_threshold_zero_means_32);
    RUN_TEST(test_push_iffull_fires_at_threshold);
    RUN_TEST(test_pull_ifempty_fires_at_threshold);
    RUN_TEST(test_joined_fifo_reads_full_and_empty);
    return UNITY_END();
}
