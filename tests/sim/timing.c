/* SPDX-License-Identifier: MIT */
#include "fixture.h"

static void test_register_accessors_read_back(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 5),
        pio_sim_encode_set(PIO_DST_Y, 9),
        pio_sim_encode_in(PIO_SRC_X, 4),
    };
    load_prog(prog, 3);
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(5U, pio_sim_sm_get_x(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(9U, pio_sim_sm_get_y(&pio, 0));
    TEST_ASSERT_EQUAL_HEX32(0x50000000U, pio_sim_sm_get_isr(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(4U, pio_sim_sm_get_isr_count(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(32U, pio_sim_sm_get_osr_count(&pio, 0)); /* untouched: exhausted */
    TEST_ASSERT_EQUAL_UINT32(0U, pio_sim_sm_get_osr(&pio, 0));
}

static uint8_t trace_pcs[8];
static uint16_t trace_insns[8];
static uint8_t trace_count;

static void trace_record(const pio_sim_t *p, uint8_t sm, uint8_t pc, uint16_t insn, void *ctx)
{
    (void)p;
    (void)sm;
    (void)ctx;
    if (trace_count < 8U) {
        trace_pcs[trace_count] = pc;
        trace_insns[trace_count] = insn;
    }
    trace_count++;
}

static void test_trace_hook_fires_on_commit_only(void)
{
    /* 3-instruction program: a pull that stalls (TX empty) must not trace
     * until it commits; a delay cycle must not trace either. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 3),
        (uint16_t)(pio_sim_encode_set(PIO_DST_Y, 1) | (1U << 8U)), /* [1] delay */
        pio_sim_encode_pull(false, true),
    };
    load_prog(prog, 3);
    trace_count = 0;
    pio_sim_set_trace(&pio, trace_record, NULL);

    pio_sim_run(&pio, 5);                     /* set x; set y [1]; delay; pull stalls twice */
    TEST_ASSERT_EQUAL_UINT8(2U, trace_count); /* stall + delay cycles: no trace */
    TEST_ASSERT_EQUAL_UINT8(0U, trace_pcs[0]);
    TEST_ASSERT_EQUAL_HEX16(prog[0], trace_insns[0]);
    TEST_ASSERT_EQUAL_UINT8(1U, trace_pcs[1]);
    TEST_ASSERT_EQUAL_HEX16(prog[1], trace_insns[1]);

    pio_sim_sm_put(&pio, 0, 42U);
    pio_sim_run(&pio, 1); /* pull commits now */
    TEST_ASSERT_EQUAL_UINT8(3U, trace_count);
    TEST_ASSERT_EQUAL_UINT8(2U, trace_pcs[2]);
    TEST_ASSERT_EQUAL_HEX16(prog[2], trace_insns[2]);

    /* Forced instructions trace too, with the parked PC. */
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_set(PIO_DST_X, 1));
    TEST_ASSERT_EQUAL_UINT8(4U, trace_count);

    pio_sim_set_trace(&pio, NULL, NULL);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT8(4U, trace_count); /* cleared: no more callbacks */
}

static void test_delay_holds_pc(void)
{
    /* SET x,1 [3] then SET y,1: the delay makes the SM idle 3 cycles. */
    uint16_t set_x_delay = (uint16_t)(pio_sim_encode_set(PIO_DST_X, 1) | (3U << 8U));
    const uint16_t prog[] = {set_x_delay, pio_sim_encode_set(PIO_DST_Y, 1)};
    load_prog(prog, 2);
    pio_sim_run(&pio, 1); /* exec set x (delay armed) */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].x);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    pio_sim_run(&pio, 3); /* 3 delay cycles consumed; set y not reached yet */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    pio_sim_run(&pio, 1); /* now set y executes (instruction occupied 1+3 cycles) */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

static void test_injected_wait_retries_then_delays_at_parked_pc(void)
{
    const uint16_t wait = pio_sim_encode_wait(1, PIO_WAIT_IRQ, 2) | pio_sim_encode_delay(2);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_mov(PIO_MOV_DST_EXEC, PIO_MOV_NONE, PIO_SRC_OSR) | pio_sim_encode_delay(7),
        pio_sim_encode_set(PIO_DST_Y, 5),
    };
    load_prog(prog, 3);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, wait));
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT8(2, pio_sim_sm_get_pc(&pio, 0));
    TEST_ASSERT_EQUAL_HEX16(wait, pio_sim_sm_get_instruction(&pio, 0));
    TEST_ASSERT_EQUAL_INT(PIO_STALL_IRQ, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_sm_is_exec_stalled(&pio, 0));

    pio_sim_irq_force(&pio, 2, true);
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 2));
    TEST_ASSERT_EQUAL_INT(PIO_STALL_NONE, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_EQUAL_HEX16(prog[2], pio_sim_sm_get_instruction(&pio, 0));
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(0, pio_sim_sm_get_y(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(5, pio_sim_sm_get_y(&pio, 0));
}

static void test_forced_retry_preserves_program_delay(void)
{
    const uint16_t prog[] = {pio_sim_encode_nop() | pio_sim_encode_delay(2),
                             pio_sim_encode_set(PIO_DST_X, 1)};
    load_prog(prog, 2);
    pio_sim_tick(&pio);
    pio_sim_sm_set_enabled(&pio, 0, false);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true) | pio_sim_encode_delay(5));
    TEST_ASSERT_TRUE(pio_sim_sm_is_exec_stalled(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 7));
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_sm_is_exec_stalled(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(7, pio_sim_sm_get_osr(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_pc(&pio, 0));
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(0, pio_sim_sm_get_x(&pio, 0));
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(1, pio_sim_sm_get_x(&pio, 0));
}

static void test_clkdiv_slows_execution(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_X, 1)};
    sm_config_set_clkdiv_int_frac(&cfg, 4, 0); /* one SM cycle every 4 ticks */
    load_prog(prog, 1);
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].x); /* not yet */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].x); /* 4th tick */
}

/* A fractional divider averages its rate exactly: 2.5 fires on ticks 3,5,8,10,…
 * (a 3,2,3,2 cadence), so the SM advances 2 instructions in 5 ticks and 4 in 10. */
static void test_clkdiv_fractional_cadence(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_nop(), pio_sim_encode_nop(), pio_sim_encode_nop(),
        pio_sim_encode_nop(), pio_sim_encode_nop(), pio_sim_encode_nop(),
    };
    sm_config_set_clkdiv_int_frac(&cfg, 2, 128); /* 2.5 */
    load_prog(prog, 6);
    pio_sim_run(&pio, 5);
    TEST_ASSERT_EQUAL_UINT8(2U, pio_sim_sm_get_pc(&pio, 0));
    pio_sim_run(&pio, 5);
    TEST_ASSERT_EQUAL_UINT8(4U, pio_sim_sm_get_pc(&pio, 0)); /* avg 2.5 over 10 ticks */
}

/* INT = 0 encodes 65536 and requires a zero fractional part. */
static void test_clkdiv_int0_is_65536(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_X, 1)};
    sm_config_set_clkdiv_int_frac(&cfg, 0, 0);
    load_prog(prog, 1);
    pio_sim_run(&pio, 65535);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].x);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].x);
}

/* The float clkdiv helper rounds to the nearest 1/256 rather than flooring,
 * matching the SDK default (PICO_PIO_CLKDIV_ROUND_NEAREST=1 on RP2040/RP2350):
 * 2.999 → int 3 / frac 0, 1.4999 → frac 128. */
static void test_clkdiv_float_rounds_to_nearest(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_clkdiv(&c, 2.999F);
    TEST_ASSERT_EQUAL_UINT16(3U, c.clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(0U, c.clkdiv_frac);
    sm_config_set_clkdiv(&c, 1.4999F);
    TEST_ASSERT_EQUAL_UINT16(1U, c.clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(128U, c.clkdiv_frac);
    sm_config_set_clkdiv(&c, 4.0F); /* an exact integer stays exact */
    TEST_ASSERT_EQUAL_UINT16(4U, c.clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(0U, c.clkdiv_frac);
}

/* pio_sim_sm_init wraps an out-of-range initial_pc into the 32-word instruction
 * window, exactly as pio_sim_sm_set_pc does, so the post-commit PC increment
 * stays consistent. */
static void test_sm_init_wraps_initial_pc(void)
{
    pio_sim_t local;
    pio_sim_init(&local);
    pio_sm_config c = pio_get_default_sm_config();
    pio_sim_sm_init(&local, 0, 40, &c); /* 40 % 32 == 8 */
    TEST_ASSERT_EQUAL_UINT8(8U, pio_sim_sm_get_pc(&local, 0));
}

static void test_wrap_returns_to_bottom(void)
{
    /* Two-instruction loop incrementing y via set; wrap top=1 -> bottom=0. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 1),
        pio_sim_encode_set(PIO_DST_Y, 2),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 2); /* pc: 0 -> 1 -> wrap to 0 */
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].pc);
}

static void test_tx_empty_and_irq_clear_accessors(void)
{
    /* TX FIFO empty/non-empty transitions. */
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 0x1234U));
    TEST_ASSERT_FALSE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));

    /* IRQ set via the raw flag, cleared through the public accessor. */
    pio_sim_irq_force(&pio, 5, true);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 5));
    pio_sim_irq_clear(&pio, 5);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&pio, 5));
}

/* pio_sim_sm_get_pc tracks the live PC and round-trips with pio_sim_sm_set_pc. */
static void test_sm_get_pc_reads_back(void)
{
    const uint16_t prog[] = {pio_sim_encode_nop(), pio_sim_encode_nop()};
    load_prog(prog, 2);
    TEST_ASSERT_EQUAL_UINT8(0U, pio_sim_sm_get_pc(&pio, 0)); /* starts at wrap_bottom */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT8(1U, pio_sim_sm_get_pc(&pio, 0)); /* advanced one instruction */
    pio_sim_sm_set_pc(&pio, 0, 7);
    TEST_ASSERT_EQUAL_UINT8(7U, pio_sim_sm_get_pc(&pio, 0)); /* set/get round-trip */
}

/* pio_sim_sm_is_enabled reflects the enable state, set either way. */
static void test_sm_is_enabled_reads_back(void)
{
    TEST_ASSERT_FALSE(pio_sim_sm_is_enabled(&pio, 0)); /* default after init */
    pio_sim_sm_set_enabled(&pio, 0, true);
    TEST_ASSERT_TRUE(pio_sim_sm_is_enabled(&pio, 0));
    pio_sim_enable_sm_mask_in_sync(&pio, 0x4U); /* enable SM2 via the mask form */
    TEST_ASSERT_TRUE(pio_sim_sm_is_enabled(&pio, 2));
    TEST_ASSERT_FALSE(pio_sim_sm_is_enabled(&pio, 1));
}

/* pio_sim_sm_get_instruction returns the word at the PC, or a pending injected one. */
static void test_sm_get_instr_reads_current(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_X, 5), pio_sim_encode_nop()};
    load_prog(prog, 2);
    TEST_ASSERT_EQUAL_HEX16(prog[0], pio_sim_sm_get_instruction(&pio, 0)); /* at pc 0 */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX16(prog[1], pio_sim_sm_get_instruction(&pio, 0)); /* advanced to pc 1 */
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true)); /* TX empty: latches pending */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_pull(false, true), pio_sim_sm_get_instruction(&pio, 0));
}

/* pio_sim_sm_is_stalled reflects a blocking instruction that cannot make progress. */
static void test_sm_is_stalled(void)
{
    const uint16_t prog[] = {pio_sim_encode_pull(false, true), pio_sim_encode_set(PIO_DST_Y, 1)};
    load_prog(prog, 2);
    pio_sim_run(&pio, 1); /* pull block on an empty TX FIFO → stalls */
    TEST_ASSERT_TRUE(pio_sim_sm_is_stalled(&pio, 0));
    pio_sim_sm_put(&pio, 0, 0x55U);
    pio_sim_run(&pio, 1); /* now the pull commits */
    TEST_ASSERT_FALSE(pio_sim_sm_is_stalled(&pio, 0));
}

static void test_sm_exec_ignores_delay(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_Y, 1)};
    load_prog(prog, 1);
    uint16_t set_x_delay = (uint16_t)(pio_sim_encode_set(PIO_DST_X, 1) | (3U << 8U));
    pio_sim_sm_exec(&pio, 0, set_x_delay);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].x); /* executed immediately */
    pio_sim_run(&pio, 1);                      /* no delay armed → set y runs now */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

#ifndef PIO_SIM_STRICT
/* pio_sim_sm_exec must mask the sm index like every other entry point: an
 * out-of-range sm wraps to a valid slot rather than indexing past pio->sm[]
 * (the ASan/UBSan CI build turns any OOB access here into a failure). */
static void test_sm_exec_masks_sm_index(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_Y, 1)};
    load_prog(prog, 1);
    /* sm 4 masks to sm 0; must affect sm0 and not read/write out of bounds. */
    pio_sim_sm_exec(&pio, 4, pio_sim_encode_set(PIO_DST_X, 9));
    TEST_ASSERT_EQUAL_UINT32(9U, pio.sm[0].x);
}

#endif

static void test_clkdiv_restart_realigns_sms(void)
{
    /* A self-loop keeps each SM busy; the clk accumulator phase is what's tested.
     * Dividers free-run, so SMs enabled together stay in lockstep until one divider
     * is restarted out of phase. */
    const uint16_t prog[] = {pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    pio_sim_load(&pio, 0, prog, 1);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, 0, 0);
    sm_config_set_clkdiv_int_frac(&c, 4, 0); /* one SM cycle every 4 ticks */
    for (uint8_t s = 0; s < 2U; s++) {
        pio_sim_sm_init(&pio, s, 0, &c);
    }
    pio_sim_enable_sm_mask_in_sync(&pio, 0x3U); /* enable both, dividers aligned */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(pio.sm[0].clk_accum, pio.sm[1].clk_accum); /* lockstep */

    /* Restart only SM0 → its divider phase resets while SM1's keeps running. */
    pio_sim_clkdiv_restart_sm_mask(&pio, 0x1U);
    TEST_ASSERT_TRUE(pio.sm[0].clk_accum != pio.sm[1].clk_accum);

    /* Re-align both: equal phase again, and they step together thereafter. */
    pio_sim_clkdiv_restart_sm_mask(&pio, 0x3U);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].clk_accum);
    TEST_ASSERT_EQUAL_UINT32(pio.sm[0].clk_accum, pio.sm[1].clk_accum);
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(768U, pio.sm[0].clk_accum); /* 3 × 256, no fire yet */
    TEST_ASSERT_EQUAL_UINT32(pio.sm[0].clk_accum, pio.sm[1].clk_accum);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].clk_accum); /* both fired on this tick */
    TEST_ASSERT_EQUAL_UINT32(pio.sm[0].clk_accum, pio.sm[1].clk_accum);
}

/* The single-SM clkdiv restart resets only that SM's phase (and masks the SM
 * index), unlike the mask variant exercised above. */
static void test_sm_clkdiv_restart_resets_one_sm(void)
{
    const uint16_t prog[] = {pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    pio_sim_load(&pio, 0, prog, 1);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, 0, 0);
    sm_config_set_clkdiv_int_frac(&c, 4, 0);
    for (uint8_t s = 0; s < 2U; s++) {
        pio_sim_sm_init(&pio, s, 0, &c);
    }
    pio_sim_enable_sm_mask_in_sync(&pio, 0x3U);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(pio.sm[0].clk_accum, pio.sm[1].clk_accum);

#ifdef PIO_SIM_STRICT
    pio_sim_sm_clkdiv_restart(&pio, 0);
#else
    pio_sim_sm_clkdiv_restart(&pio, 4); /* index 4 masks to SM0 */
#endif
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].clk_accum);
    TEST_ASSERT_TRUE(pio.sm[1].clk_accum != 0U); /* SM1 untouched */
}

/* The clock divider free-runs while the SM is disabled: the accumulator advances
 * but no instruction executes. */
static void test_clkdiv_freeruns_while_disabled(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_X, 1)};
    pio_sim_load(&pio, 0, prog, 1);
    sm_config_set_wrap(&cfg, 0, 0);
    sm_config_set_clkdiv_int_frac(&cfg, 4, 0);
    pio_sim_sm_init(&pio, 0, 0, &cfg); /* apply config; SM left disabled */
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(768U, pio.sm[0].clk_accum);     /* divider free-ran */
    TEST_ASSERT_EQUAL_UINT8(0U, pio_sim_sm_get_pc(&pio, 0)); /* but did not execute */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].x);
}

static void test_smaller_divider_does_not_replay_elapsed_periods(void)
{
    const uint16_t nop = pio_sim_encode_nop();
    pio_sim_load(&pio, 0, &nop, 1);
    sm_config_set_wrap(&cfg, 0, 0);
    sm_config_set_clkdiv_int_frac(&cfg, 10, 0);
    pio_sim_sm_init(&pio, 0, 0, &cfg);
    pio_sim_run(&pio, 8);

    sm_config_set_clkdiv_int_frac(&cfg, 2, 0);
    pio_sim_sm_set_config(&pio, 0, &cfg);
    pio_sim_sm_set_enabled(&pio, 0, true);
    for (unsigned tick = 1; tick <= 8; tick++) {
        pio_sim_tick(&pio);
        TEST_ASSERT_EQUAL_INT(tick % 2U ? PIO_STEP_IDLE : PIO_STEP_COMMIT, pio.sm[0].step);
    }
}

static void test_live_divider_change_keeps_fractional_phase(void)
{
    const uint16_t nop = pio_sim_encode_nop();
    sm_config_set_clkdiv_int_frac(&cfg, 0, 0); /* 65536 */
    load_prog(&nop, 1);
    pio_sim_run(&pio, 8);
    /* Eight clocks leave half a clock towards the next 2.5-clock period. */
    sm_config_set_clkdiv_int_frac(&cfg, 2, 128);
    pio_sim_sm_set_config(&pio, 0, &cfg);
    for (unsigned tick = 1; tick <= 5; tick++) {
        pio_sim_tick(&pio);
        bool due = tick == 2U || tick == 5U;
        TEST_ASSERT_EQUAL_INT(due ? PIO_STEP_COMMIT : PIO_STEP_IDLE, pio.sm[0].step);
    }
    /* Increasing the divisor preserves that half clock too. */
    sm_config_set_clkdiv_int_frac(&cfg, 3, 128);
    pio_sim_sm_set_config(&pio, 0, &cfg);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_INT(PIO_STEP_IDLE, pio.sm[0].step);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_INT(PIO_STEP_COMMIT, pio.sm[0].step);
}

static void test_unwritten_fetch_is_flagged(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_X, 1)};
    load_prog(prog, 1);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_unwritten_fetches(&pio));
    pio_sim_sm_set_pc(&pio, 0, 5);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT64(2, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_unwritten_fetches(&pio));
}

/* A caller-poked PC past the 32-word instruction memory must not index out of
 * bounds: pio_sim_sm_set_pc keeps it in range and stepping stays safe (the
 * sanitizer CI build turns any OOB access here into a failure). */
static void test_set_pc_out_of_range_is_bounded(void)
{
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_X, 1)};
    load_prog(prog, 1);
    pio_sim_sm_set_pc(&pio, 0, 200);
    TEST_ASSERT_TRUE(pio_sim_sm_get_pc(&pio, 0) < PIO_SIM_INSN_COUNT);
    (void)pio_sim_sm_get_instruction(&pio, 0); /* fetch must stay in bounds */
    pio_sim_run(&pio, 2);                      /* stepping must not read OOB */
}

/* sm_config_set_clkdiv must not invoke float→int UB for out-of-range divisors
 * (negative / NaN / >= 65536): they clamp into the valid range. */
static void test_clkdiv_float_out_of_range_clamped(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_clkdiv(&c, 0.0F); /* below 1 → clamped to 1 */
    TEST_ASSERT_EQUAL_UINT16(1U, c.clkdiv_int);
    sm_config_set_clkdiv(&c, -5.0F); /* negative → clamped to 1 */
    TEST_ASSERT_EQUAL_UINT16(1U, c.clkdiv_int);
    sm_config_set_clkdiv(&c, 1.0e9F); /* huge → clamped, no UB */
    TEST_ASSERT_EQUAL_UINT16(0U, c.clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(0U, c.clkdiv_frac);
    sm_config_set_clkdiv(&c, 65536.0F);
    TEST_ASSERT_EQUAL_UINT16(0U, c.clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(0U, c.clkdiv_frac);
    sm_config_set_clkdiv(&c, 65535.99609375F);
    TEST_ASSERT_EQUAL_UINT16(65535U, c.clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(255U, c.clkdiv_frac);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_set_pc_out_of_range_is_bounded);
    RUN_TEST(test_clkdiv_float_out_of_range_clamped);
    RUN_TEST(test_register_accessors_read_back);
    RUN_TEST(test_trace_hook_fires_on_commit_only);
    RUN_TEST(test_delay_holds_pc);
    RUN_TEST(test_injected_wait_retries_then_delays_at_parked_pc);
    RUN_TEST(test_forced_retry_preserves_program_delay);
    RUN_TEST(test_clkdiv_slows_execution);
    RUN_TEST(test_clkdiv_fractional_cadence);
    RUN_TEST(test_clkdiv_int0_is_65536);
    RUN_TEST(test_clkdiv_float_rounds_to_nearest);
    RUN_TEST(test_sm_init_wraps_initial_pc);
    RUN_TEST(test_wrap_returns_to_bottom);
    RUN_TEST(test_tx_empty_and_irq_clear_accessors);
    RUN_TEST(test_sm_get_pc_reads_back);
    RUN_TEST(test_sm_is_enabled_reads_back);
    RUN_TEST(test_sm_get_instr_reads_current);
    RUN_TEST(test_sm_is_stalled);
    RUN_TEST(test_sm_exec_ignores_delay);
#ifndef PIO_SIM_STRICT
    RUN_TEST(test_sm_exec_masks_sm_index);
#endif
    RUN_TEST(test_clkdiv_restart_realigns_sms);
    RUN_TEST(test_sm_clkdiv_restart_resets_one_sm);
    RUN_TEST(test_clkdiv_freeruns_while_disabled);
    RUN_TEST(test_smaller_divider_does_not_replay_elapsed_periods);
    RUN_TEST(test_live_divider_change_keeps_fractional_phase);
    RUN_TEST(test_unwritten_fetch_is_flagged);
    return UNITY_END();
}
