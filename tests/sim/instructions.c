/* SPDX-License-Identifier: MIT */
#include "fixture.h"

static void test_set_x_and_y(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 21),
        pio_sim_encode_set(PIO_DST_Y, 7),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(21U, pio.sm[0].x);
    TEST_ASSERT_EQUAL_UINT32(7U, pio.sm[0].y);
}

static void test_out_exec_injects_instruction(void)
{
    /* OUT EXEC takes the OSR value as an instruction and runs it next cycle. */
    sm_config_set_out_shift(&cfg, true, false, 32);
    uint16_t injected = pio_sim_encode_set(PIO_DST_Y, 9);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_DST_OSR, 16), /* dest OSR == EXEC path (7) */
    };
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, injected);
    pio_sim_run(&pio, 3); /* pull, out-exec arms, injected runs */
    TEST_ASSERT_EQUAL_UINT32(9U, pio.sm[0].y);
}

static void test_out_exec_injected_instruction_honors_delay(void)
{
    /* Unlike a forced pio_sim_sm_exec instruction, an instruction injected via
     * OUT EXEC executes its delay field (RP2040 datasheet §3.4.5.2). */
    sm_config_set_out_shift(&cfg, true, false, 32);
    uint16_t injected = (uint16_t)(pio_sim_encode_set(PIO_DST_X, 7) | (2U << 8U)); /* [2] */
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_DST_OSR, 16), /* dest OSR == EXEC path (7) */
        pio_sim_encode_set(PIO_DST_Y, 5),
    };
    load_prog(prog, 3);
    pio_sim_sm_put(&pio, 0, injected);
    pio_sim_run(&pio, 3); /* pull, out-exec arms, injected `set x,7 [2]` runs */
    TEST_ASSERT_EQUAL_UINT32(7U, pio.sm[0].x);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y); /* delay holds the SM… */
    pio_sim_run(&pio, 2);                      /* …for two more cycles */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    pio_sim_run(&pio, 1); /* delay elapsed: set y executes */
    TEST_ASSERT_EQUAL_UINT32(5U, pio.sm[0].y);
}

/* The OUT EXEC word's OWN delay field is ignored; only the injected instruction
 * inserts delay, so the two delays do not stack (RP2040 datasheet §3.4.5.2). */
static void test_out_exec_own_delay_is_ignored(void)
{
    sm_config_set_out_shift(&cfg, true, false, 32);
    uint16_t injected =
        (uint16_t)(pio_sim_encode_set(PIO_DST_X, 7) | (2U << 8U)); /* injected [2] */
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        (uint16_t)(pio_sim_encode_out(PIO_DST_OSR, 16) | (3U << 8U)), /* OUT EXEC, own [3] */
        pio_sim_encode_set(PIO_DST_Y, 5),
    };
    load_prog(prog, 3);
    pio_sim_sm_put(&pio, 0, injected);
    /* If the OUT word's own [3] stacked with the injected [2], the injected
     * `set x,7` would not run until cycle 6; x==7 after 3 cycles proves the OUT
     * word's delay was ignored and only the injected [2] applies. */
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(7U, pio.sm[0].x);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    pio_sim_run(&pio, 2); /* injected [2] delay holds */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    pio_sim_run(&pio, 1); /* set y,5 executes */
    TEST_ASSERT_EQUAL_UINT32(5U, pio.sm[0].y);
}

static void test_mov_x_to_y_with_invert(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 0),
        pio_sim_encode_mov(PIO_DST_Y, PIO_MOV_INVERT, PIO_SRC_X),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFU, pio.sm[0].y);
}

static void test_mov_reverse(void)
{
    sm_config_set_out_shift(&cfg, true, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_mov(PIO_DST_X, PIO_MOV_REVERSE, PIO_SRC_OSR),
    };
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, 0x00000001U);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0x80000000U, pio.sm[0].x);
}

static void test_jmp_not_x_taken_when_zero(void)
{
    /* addr 0: jmp !x -> 2 ; addr 1: set y,1 (skipped) ; addr 2: set y,2 */
    const uint16_t prog[] = {
        pio_sim_encode_jmp(PIO_COND_NOTX, 2),
        pio_sim_encode_set(PIO_DST_Y, 1),
        pio_sim_encode_set(PIO_DST_Y, 2),
    };
    load_prog(prog, 3);
    pio_sim_run(&pio, 2); /* x==0 so jump taken, then set y,2 */
    TEST_ASSERT_EQUAL_UINT32(2U, pio.sm[0].y);
}

static void test_jmp_x_dec_loop_counts(void)
{
    /* set x,3 ; loop: jmp x-- loop ; set y,1.  Loop body is just the jmp. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 3),
        pio_sim_encode_jmp(PIO_COND_XDEC, 1),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 3);
    /* x=3: jmp taken (x->2), taken (x->1), taken (x->0), not taken (x-- to
     * 0xFFFFFFFF) → fall through. 1 + 4 jmp cycles + 1 = 6. */
    pio_sim_run(&pio, 6);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, pio.sm[0].x); /* wrapped on final dec */
}

static void test_jmp_pin(void)
{
    sm_config_set_jmp_pin(&cfg, 5);
    const uint16_t prog[] = {
        pio_sim_encode_jmp(PIO_COND_PIN, 2),
        pio_sim_encode_set(PIO_DST_Y, 1),
        pio_sim_encode_set(PIO_DST_Y, 2),
    };
    load_prog(prog, 3);
    pio_sim_set_pin(&pio, 5, true);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(2U, pio.sm[0].y);
}

static void test_mov_status_tx_level(void)
{
    sm_config_set_mov_status(&cfg, PIO_STATUS_TX_LEVEL, 2);
    const uint16_t prog[] = {pio_sim_encode_mov(PIO_DST_X, PIO_MOV_NONE, PIO_SRC_STATUS)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, pio.sm[0].x); /* TX level 0 < 2 */
    pio_sim_sm_put(&pio, 0, 0);
    pio_sim_sm_put(&pio, 0, 0);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0x0U, pio.sm[0].x); /* TX level 2, not < 2 */
}

static void test_mov_status_rx_level(void)
{
    sm_config_set_mov_status(&cfg, PIO_STATUS_RX_LEVEL, 1);
    sm_config_set_in_shift(&cfg, false, true, 1); /* autopush at 1 bit */
    const uint16_t prog[] = {pio_sim_encode_mov(PIO_DST_X, PIO_MOV_NONE, PIO_SRC_STATUS)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, pio.sm[0].x); /* RX empty: 0 < 1 */
    /* Autopush a word into RX, then STATUS must read all-zeros (level 1). */
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_in(PIO_SRC_NULL, 1));
    TEST_ASSERT_FALSE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0x0U, pio.sm[0].x);
}

#if PIO_SIM_HAS_IRQ_STATUS
static void test_mov_status_irq_flag(void)
{
    sm_config_set_mov_status(&cfg, PIO_STATUS_IRQ_SET, 3);
    const uint16_t prog[] = {pio_sim_encode_mov(PIO_DST_X, PIO_MOV_NONE, PIO_SRC_STATUS)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0x0U, pio.sm[0].x); /* irq 3 clear */
    pio_sim_irq_force(&pio, 3, true);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, pio.sm[0].x);
}
#endif

static void test_mov_status_override(void)
{
    const uint16_t prog[] = {pio_sim_encode_mov(PIO_DST_X, PIO_MOV_NONE, PIO_SRC_STATUS)};
    load_prog(prog, 1);
    pio_sim_sm_set_status_value(&pio, 0, 0xA5A5A5A5U); /* runtime override, after init */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5U, pio.sm[0].x);

    /* The getter reports the active override and its value. */
    uint32_t rb = 0;
    TEST_ASSERT_TRUE(pio_sim_sm_get_status_value(&pio, 0, &rb));
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5U, rb);

    /* Clearing the override restores the normal FIFO-derived status. With
     * mov_status default (TX_LEVEL < 0), status reads all-zero. */
    pio_sim_sm_clear_status_value(&pio, 0);
    TEST_ASSERT_FALSE(pio_sim_sm_get_status_value(&pio, 0, NULL)); /* NULL tolerated */
    pio_sim_sm_set_pc(&pio, 0, 0);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0U, pio.sm[0].x);
}

static void test_jmp_not_y_taken_when_zero(void)
{
    /* addr 0: jmp !y -> 2 ; addr 1: set x,1 (skipped) ; addr 2: set x,2 */
    const uint16_t prog[] = {
        pio_sim_encode_jmp(PIO_COND_NOTY, 2),
        pio_sim_encode_set(PIO_DST_X, 1),
        pio_sim_encode_set(PIO_DST_X, 2),
    };
    load_prog(prog, 3);
    pio_sim_run(&pio, 2); /* y==0 so jump taken, then set x,2 */
    TEST_ASSERT_EQUAL_UINT32(2U, pio.sm[0].x);
}

static void test_jmp_y_dec_loop_counts(void)
{
    /* set y,3 ; loop: jmp y-- loop ; set x,1.  Mirror of the X-- decrement. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_Y, 3),
        pio_sim_encode_jmp(PIO_COND_YDEC, 1),
        pio_sim_encode_set(PIO_DST_X, 1),
    };
    load_prog(prog, 3);
    /* y=3: taken (y->2), taken (y->1), taken (y->0), not taken (y-- wraps) →
     * fall through. 1 + 4 jmp cycles + 1 = 6. */
    pio_sim_run(&pio, 6);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].x);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, pio.sm[0].y); /* wrapped on final dec */
}

static void test_jmp_x_ne_y_taken_when_unequal(void)
{
    /* x=5, y=7 (unequal) → jmp x!=y taken. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 5),     pio_sim_encode_set(PIO_DST_Y, 7),
        pio_sim_encode_jmp(PIO_COND_XNEY, 4), pio_sim_encode_set(PIO_DST_X, 1), /* skipped */
        pio_sim_encode_set(PIO_DST_X, 2),                                       /* jump target */
    };
    load_prog(prog, 5);
    pio_sim_run(&pio, 4); /* set x, set y, jmp taken, set x,2 */
    TEST_ASSERT_EQUAL_UINT32(2U, pio.sm[0].x);
}

static void test_jmp_x_ne_y_not_taken_when_equal(void)
{
    /* x=6, y=6 (equal) → jmp x!=y falls through to set x,3. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 6),
        pio_sim_encode_set(PIO_DST_Y, 6),
        pio_sim_encode_jmp(PIO_COND_XNEY, 4),
        pio_sim_encode_set(PIO_DST_X, 3), /* fall-through executes */
        pio_sim_encode_set(PIO_DST_X, 9),
    };
    load_prog(prog, 5);
    pio_sim_run(&pio, 4); /* set x, set y, jmp not taken, set x,3 */
    TEST_ASSERT_EQUAL_UINT32(3U, pio.sm[0].x);
}

static void test_mov_pc_jumps_to_register(void)
{
    /* set x,3 ; mov pc,x -> PC=3 ; set y,1 (skipped) ; set y,9 (target) */
    sm_config_set_wrap(&cfg, 0, 1); /* MOV PC overrides the wrap. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 3),
        pio_sim_encode_mov(PIO_MOV_DST_PC, PIO_MOV_NONE, PIO_SRC_X),
        pio_sim_encode_set(PIO_DST_Y, 1),
        pio_sim_encode_set(PIO_DST_Y, 9),
    };
    load_prog(prog, 4);
    pio_sim_run(&pio, 3); /* set x, mov pc (jump), set y,9 */
    TEST_ASSERT_EQUAL_UINT32(9U, pio.sm[0].y);
}

static void test_out_pc_jumps_to_osr_bits(void)
{
    /* pull 3 ; out pc,5 -> PC = low 5 bits of OSR = 3 ; set y,1 (skip) ; set y,8 */
    sm_config_set_out_shift(&cfg, true, false, 32); /* shift right */
    sm_config_set_wrap(&cfg, 0, 1);                 /* OUT PC overrides the wrap. */
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_OUT_DST_PC, 5),
        pio_sim_encode_set(PIO_DST_Y, 1),
        pio_sim_encode_set(PIO_DST_Y, 8),
    };
    load_prog(prog, 4);
    pio_sim_sm_put(&pio, 0, 3U);
    pio_sim_run(&pio, 3); /* pull, out pc (jump to 3), set y,8 */
    TEST_ASSERT_EQUAL_UINT32(8U, pio.sm[0].y);
}

static void test_mov_to_isr_and_osr(void)
{
    /* mov isr,x sets isr and resets isr_count; mov osr,y sets osr, osr_count. */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 0x15),
        pio_sim_encode_mov(PIO_MOV_DST_ISR, PIO_MOV_NONE, PIO_SRC_X),
        pio_sim_encode_set(PIO_DST_Y, 0x0A),
        pio_sim_encode_mov(PIO_MOV_DST_OSR, PIO_MOV_NONE, PIO_SRC_Y),
    };
    load_prog(prog, 4);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_EQUAL_HEX32(0x15U, pio.sm[0].isr);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count);
    TEST_ASSERT_EQUAL_HEX32(0x0AU, pio.sm[0].osr);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].osr_count);
}

static void test_out_isr_sets_shift_count(void)
{
    /* out isr,N loads the ISR from the OSR and sets isr_count = N. */
    sm_config_set_out_shift(&cfg, true, false, 32); /* shift right */
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_OUT_DST_ISR, 8),
    };
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, 0xFFU);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0xFFU, pio.sm[0].isr);
    TEST_ASSERT_EQUAL_UINT8(8U, pio.sm[0].isr_count);
}

static void test_manual_shift_counts_saturate_at_32(void)
{
    sm_config_set_in_shift(&cfg, true, false, 32);
    sm_config_set_out_shift(&cfg, true, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_OUT_DST_ISR, 31),
        pio_sim_encode_in(PIO_SRC_ISR, 2),
        pio_sim_encode_out(PIO_OUT_DST_Y, 2),
    };
    load_prog(prog, 4);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 0x80000005U));
    pio_sim_run(&pio, 4);
    TEST_ASSERT_EQUAL_UINT8(32, pio_sim_sm_get_isr_count(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(32, pio_sim_sm_get_osr_count(&pio, 0));
    TEST_ASSERT_EQUAL_HEX32(0x40000001, pio_sim_sm_get_isr(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(1, pio_sim_sm_get_y(&pio, 0));
}

static void test_mov_exec_injects_instruction(void)
{
    /* MOV EXEC runs the moved value as the next instruction (a distinct
     * injection path from OUT EXEC). Stage the instruction word in the OSR via
     * pull, then mov exec,osr runs it. */
    sm_config_set_out_shift(&cfg, true, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_mov(PIO_MOV_DST_EXEC, PIO_MOV_NONE, PIO_SRC_OSR),
        pio_sim_encode_set(PIO_DST_Y, 1), /* runs after the injected insn */
    };
    load_prog(prog, 3);
    pio_sim_sm_put(&pio, 0, pio_sim_encode_set(PIO_DST_Y, 6));
    pio_sim_run(&pio, 3); /* pull, mov exec arms, injected `set y,6` runs */
    TEST_ASSERT_EQUAL_UINT32(6U, pio.sm[0].y);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_set_x_and_y);
    RUN_TEST(test_out_exec_injects_instruction);
    RUN_TEST(test_out_exec_injected_instruction_honors_delay);
    RUN_TEST(test_out_exec_own_delay_is_ignored);
    RUN_TEST(test_mov_x_to_y_with_invert);
    RUN_TEST(test_mov_reverse);
    RUN_TEST(test_jmp_not_x_taken_when_zero);
    RUN_TEST(test_jmp_x_dec_loop_counts);
    RUN_TEST(test_jmp_pin);
    RUN_TEST(test_jmp_not_y_taken_when_zero);
    RUN_TEST(test_jmp_y_dec_loop_counts);
    RUN_TEST(test_jmp_x_ne_y_taken_when_unequal);
    RUN_TEST(test_jmp_x_ne_y_not_taken_when_equal);
    RUN_TEST(test_mov_pc_jumps_to_register);
    RUN_TEST(test_out_pc_jumps_to_osr_bits);
    RUN_TEST(test_mov_to_isr_and_osr);
    RUN_TEST(test_out_isr_sets_shift_count);
    RUN_TEST(test_manual_shift_counts_saturate_at_32);
    RUN_TEST(test_mov_exec_injects_instruction);
    RUN_TEST(test_mov_status_tx_level);
    RUN_TEST(test_mov_status_rx_level);
#if PIO_SIM_HAS_IRQ_STATUS
    RUN_TEST(test_mov_status_irq_flag);
#endif
    RUN_TEST(test_mov_status_override);
    return UNITY_END();
}
