/* SPDX-License-Identifier: MIT */
#include "fixture.h"

static void test_wait_irq_clears_flag(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_wait(1, PIO_WAIT_IRQ, 3),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_irq_force(&pio, 3, true);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 3)); /* WAIT 1 IRQ clears it */
}

static void test_irq_set_and_clear(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_irq(false, false, 2), /* set irq 2 */
        pio_sim_encode_irq(true, false, 2),  /* clear irq 2 */
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 3);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 2));
    pio_sim_run(&pio, 1);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 2));
}

/* Host IRQ_FORCE: the SET counterpart to pio_sim_irq_clear, masked to irq & 7. */
static void test_irq_force_sets_and_clears(void)
{
    pio_sim_irq_force(&pio, 5, true);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 5));
    pio_sim_irq_force(&pio, 5, false);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 5));
#ifndef PIO_SIM_STRICT
    pio_sim_irq_force(&pio, 8, true); /* masks to flag 0 */
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 0));
#endif
}

static void test_irq_wait_parks_until_cleared(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_irq(false, true, 0), /* irq 0 ; wait */
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);

    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 0)); /* flag raised */
    TEST_ASSERT_EQUAL_INT(PIO_STALL_IRQ, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].pc); /* parked on the irq insn */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);

    pio_sim_run(&pio, 10); /* still parked while the flag stays set */
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].pc);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);

    pio_sim_irq_clear(&pio, 0); /* external acknowledge */
    pio_sim_run(&pio, 2);       /* irq commits, then set y runs */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

/* An `irq ... wait` injected via pio_sim_sm_exec must raise its flag exactly once.
 * Once it has parked, a later external clear lets it commit. It must not re-raise
 * the flag on its retry cycle (which would defeat the acknowledge). */
static void test_sm_exec_irq_wait_does_not_rearm(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_Y, 1)};
    load_prog(prog, 1);

    pio_sim_sm_exec(&pio, 0, pio_sim_encode_irq(false, true, 0)); /* irq 0 ; wait */
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 0));                   /* raised once, now parked */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);

    pio_sim_irq_clear(&pio, 0); /* external acknowledge */
    pio_sim_run(&pio, 1);       /* retry must NOT re-raise; the wait commits */
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 0));
    pio_sim_run(&pio, 1); /* program resumes: set y, 1 */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

/* An `irq n wait` injected while the SM is already stalled (e.g. parked on a
 * blocking PULL) must still raise its flag on first presentation. The stale
 * program stall must not suppress it, or the wait deadlocks forever. */
static void test_sm_exec_irq_wait_from_stalled_sm(void)
{
    const uint16_t prog[] = {pio_sim_encode_pull(false, true), pio_sim_encode_set(PIO_DST_Y, 1)};
    load_prog(prog, 2);
    pio_sim_run(&pio, 1); /* PULL stalls on the empty TX FIFO */
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));

    pio_sim_sm_exec(&pio, 0, pio_sim_encode_irq(false, true, 1)); /* irq 1 ; wait */
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 1)); /* raised despite the prior stall */

    pio_sim_irq_clear(&pio, 1); /* acknowledge: the injected wait can commit */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_FALSE(pio.sm[0].exec_pending);

    pio_sim_sm_put(&pio, 0, 0x123U); /* program resumes on its own PULL */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

static void test_irq_rel_maps_per_sm(void)
{
    /* `irq 0 rel` (set form): SM0 → flag 0, SM1 → flag 1. */
    const uint16_t prog[] = {pio_sim_encode_irq_rel(false, false, 0)};
    pio_sim_load(&pio, 0, prog, 1);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, 0, 0);
    for (uint8_t s = 0; s < 2U; s++) {
        pio_sim_sm_init(&pio, s, 0, &c);
        pio_sim_sm_set_enabled(&pio, s, true);
    }
    pio_sim_run(&pio, 4);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 1));
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 2)); /* no SM2/SM3 running */
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 3));
}

static void test_irq_rel_preserves_high_bit(void)
{
    /* `irq 4 rel` on SM3: (4 & 4) | ((0 + 3) & 3) = 4 | 3 = 7. */
    const uint16_t prog[] = {pio_sim_encode_irq_rel(false, false, 4)};
    pio_sim_load(&pio, 0, prog, 1);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, 0, 0);
    pio_sim_sm_init(&pio, 3, 0, &c);
    pio_sim_sm_set_enabled(&pio, 3, true);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 7));
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 4));
}

static void test_wait_irq_rel(void)
{
    /* SM1 does `wait 1 irq 0 rel` → waits on flag 1; raising it lets it run. */
    const uint16_t prog[] = {
        pio_sim_encode_wait_irq_rel(1, 0),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    pio_sim_load(&pio, 0, prog, 2);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, 0, 1);
    pio_sim_sm_init(&pio, 1, 0, &c);
    pio_sim_sm_set_enabled(&pio, 1, true);
    pio_sim_run(&pio, 4); /* stalls: flag 1 low */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[1].y);
    pio_sim_irq_force(&pio, 1, true);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[1].y);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 1)); /* WAIT 1 IRQ clears it */
}

static void test_irq_prev_next_encoding_decode(void)
{
    const uint16_t prog[] = {
        (uint16_t)(pio_sim_encode_irq(false, false, 0) | PIO_IRQ_NEXT),
        (uint16_t)(pio_sim_encode_irq(false, false, 0) | PIO_IRQ_PREV),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 4);
#if PIO_SIM_HAS_IRQ_PREVNEXT
    /* RP2350: `irq next`/`prev` target a neighbouring PIO block. With none linked
     * (the default) they raise no local flag. */
    for (uint8_t f = 0; f < 8U; f++) {
        TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, f));
    }
#else
    /* RP2040 has no prev/next hardware: the index is bits[2:0] and rel is bit 4
     * (pico-sdk _pio_encode_irq), so the reserved bit 3 is ignored by silicon.
     * A raw word using the RP2350 prev/next encodings therefore acts on the
     * LOCAL flag: PIO_IRQ_PREV (0x08, bit 4 clear) is absolute index 0, and
     * PIO_IRQ_NEXT (0x18, bit 4 set) is rel index 0 -> flag 0 for SM0. Both set
     * local IRQ 0; nothing else. */
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 0));
    for (uint8_t f = 1; f < 8U; f++) {
        TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, f));
    }
#endif
}

static void test_system_irq_lines(void)
{
    /* A fresh SM has a non-full TX FIFO, so TXNFULL is a live INTR source. */
    TEST_ASSERT_TRUE((pio_sim_get_intr(&pio) & PIO_INTR_SM_TXNFULL(0)) != 0U);
    TEST_ASSERT_FALSE(pio_sim_get_irqn_asserted(&pio, 0)); /* nothing enabled yet */
    pio_sim_set_irqn_source_mask_enabled(&pio, 0, PIO_INTR_SM_TXNFULL(0), true);
    TEST_ASSERT_TRUE(pio_sim_get_irqn_asserted(&pio, 0));

    /* An SM IRQ flag drives line 1 once enabled. */
    pio_sim_set_irqn_source_mask_enabled(&pio, 1, PIO_INTR_SM_IRQ(2), true);
    TEST_ASSERT_FALSE(pio_sim_get_irqn_asserted(&pio, 1));
    const uint16_t prog[] = {pio_sim_encode_irq(false, false, 2)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_get_irqn_asserted(&pio, 1));

    /* INTF forces a line regardless of sources/enables. */
    pio_sim_set_irqn_source_mask_enabled(&pio, 0, PIO_INTR_SM_TXNFULL(0), false);
    TEST_ASSERT_FALSE(pio_sim_get_irqn_asserted(&pio, 0));
    pio_sim_set_intf(&pio, 0, PIO_INTR_SM_IRQ(0), true);
    TEST_ASSERT_TRUE(pio_sim_get_irqn_asserted(&pio, 0));
}

/* IRQ-flag routing into INTR: RP2350 routes all eight SM IRQ flags (INTR bits
 * 8..15); RP2040 routes only the low four. */
static void test_intr_irq_flag_routing(void)
{
    pio.irq = 0xFFU; /* all eight flags raised */
    uint32_t intr = pio_sim_get_intr(&pio);
#if PIO_SIM_HAS_INTR_IRQ8
    for (uint8_t i = 0; i < 8U; i++) {
        TEST_ASSERT_TRUE((intr & PIO_INTR_SM_IRQ(i)) != 0U);
    }
#else
    for (uint8_t i = 0; i < 4U; i++) {
        TEST_ASSERT_TRUE((intr & PIO_INTR_SM_IRQ(i)) != 0U);
    }
    for (uint8_t i = 4U; i < 8U; i++) {
        TEST_ASSERT_TRUE((intr & PIO_INTR_SM_IRQ(i)) == 0U);
    }
#endif
}

/* The INTE/INTF masks read back exactly as set, per line and independently. */
static void test_irq_enable_force_read_back(void)
{
    TEST_ASSERT_EQUAL_HEX32(0U, pio_sim_get_inte(&pio, 0)); /* default after init */
    TEST_ASSERT_EQUAL_HEX32(0U, pio_sim_get_intf(&pio, 1));

    pio_sim_set_irqn_source_mask_enabled(&pio, 0, 0x00F0U, true);
    pio_sim_set_intf(&pio, 1, 0x0A00U, true);
    TEST_ASSERT_EQUAL_HEX32(0x00F0U, pio_sim_get_inte(&pio, 0));
    TEST_ASSERT_EQUAL_HEX32(0x0A00U, pio_sim_get_intf(&pio, 1));
    /* The other line of each mask stays untouched. */
    TEST_ASSERT_EQUAL_HEX32(0U, pio_sim_get_inte(&pio, 1));
    TEST_ASSERT_EQUAL_HEX32(0U, pio_sim_get_intf(&pio, 0));
}

/* INTE/INTF writes are masked to valid INTR source bits (RXNEMPTY[3:0],
 * TXNFULL[7:4], IRQ[11:8] on v0 / IRQ[15:8] on v1), mirroring pio_dma's
 * clean-register-image discipline. An out-of-range bit is dropped on write, so
 * it neither reads back nor (for INTF, which ORs straight into INTS) leaks into
 * the asserted state. */
static void test_irq_enable_force_masks_invalid_bits(void)
{
    const uint32_t invalid = (uint32_t)1U << 20U; /* above every INTR source, both parts */
    pio_sim_set_irqn_source_mask_enabled(&pio, 0, invalid | PIO_INTR_SM_TXNFULL(0), true);
    TEST_ASSERT_EQUAL_HEX32(PIO_INTR_SM_TXNFULL(0),
                            pio_sim_get_inte(&pio, 0)); /* invalid dropped */

    pio_sim_set_intf(&pio, 1, invalid, true);
    TEST_ASSERT_EQUAL_HEX32(0U, pio_sim_get_intf(&pio, 1)); /* not stored */
    TEST_ASSERT_FALSE(pio_sim_get_irqn_asserted(&pio, 1));  /* and does not force the line */

    /* The version boundary [15:12] is the whole reason for two masks: IRQ4 (bit
     * 12) routes on RP2350 but is out of range on RP2040. Pin the exact width. */
    pio_sim_set_intf(&pio, 0, PIO_INTR_SM_IRQ(4), true);
#if PIO_SIM_HAS_INTR_IRQ8
    TEST_ASSERT_EQUAL_HEX32(PIO_INTR_SM_IRQ(4), pio_sim_get_intf(&pio, 0)); /* valid on v1 */
#else
    TEST_ASSERT_EQUAL_HEX32(0U, pio_sim_get_intf(&pio, 0)); /* dropped on v0 */
#endif
}

static void test_single_irq_sources_are_indices(void)
{
    pio_sim_set_irqn_source_enabled(&pio, 0, pis_sm0_rx_fifo_not_empty, true);
    TEST_ASSERT_EQUAL_HEX32(PIO_INTR_SM_RXNEMPTY(0), pio_sim_get_inte(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_get_irqn_asserted(&pio, 0));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_push(false, true));
    TEST_ASSERT_TRUE(pio_sim_get_irqn_asserted(&pio, 0));
    pio_sim_set_irqn_source_enabled(&pio, 1, pis_sm3_tx_fifo_not_full, true);
    TEST_ASSERT_EQUAL_HEX32(PIO_INTR_SM_TXNFULL(3), pio_sim_get_ints(&pio, 1));
    pio_sim_set_irqn_source_enabled(&pio, 0, pis_interrupt3, true);
    pio_sim_set_irqn_source_enabled(&pio, 0, pis_sm0_rx_fifo_not_empty, false);
    TEST_ASSERT_EQUAL_HEX32(PIO_INTR_SM_IRQ(3), pio_sim_get_inte(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_get_irqn_asserted(&pio, 0));
    pio_sim_irq_force(&pio, 3, true);
    TEST_ASSERT_TRUE(pio_sim_get_irqn_asserted(&pio, 0));
}

/* `wait 0 irq N` stalls while flag N is SET and proceeds once it is clear, and,
 * unlike `wait 1 irq`, must not clear the flag. */
static void test_wait_irq_polarity0_waits_for_clear(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_wait(0, PIO_WAIT_IRQ, 4),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_irq_force(&pio, 4, true); /* flag set: the pol-0 wait stalls */
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 4)); /* a pol-0 wait never clears */
    pio_sim_irq_clear(&pio, 4);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);   /* now proceeds */
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 4)); /* still clear (wait didn't touch it) */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_wait_irq_clears_flag);
    RUN_TEST(test_irq_set_and_clear);
    RUN_TEST(test_irq_wait_parks_until_cleared);
    RUN_TEST(test_sm_exec_irq_wait_does_not_rearm);
    RUN_TEST(test_sm_exec_irq_wait_from_stalled_sm);
    RUN_TEST(test_irq_rel_maps_per_sm);
    RUN_TEST(test_irq_rel_preserves_high_bit);
    RUN_TEST(test_wait_irq_rel);
    RUN_TEST(test_irq_prev_next_encoding_decode);
    RUN_TEST(test_system_irq_lines);
    RUN_TEST(test_intr_irq_flag_routing);
    RUN_TEST(test_irq_enable_force_read_back);
    RUN_TEST(test_irq_enable_force_masks_invalid_bits);
    RUN_TEST(test_single_irq_sources_are_indices);
    RUN_TEST(test_irq_force_sets_and_clears);
    RUN_TEST(test_wait_irq_polarity0_waits_for_clear);
    return UNITY_END();
}
