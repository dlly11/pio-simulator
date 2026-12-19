/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

#include <string.h>

static pio_sim_t pio;
static pio_profile_t profile;
static pio_block_tick_t tick;

void setUp(void)
{
    pio_sim_init(&pio);
    TEST_ASSERT_TRUE(pio_profile_init(&profile, 0));
}

void tearDown(void) { (void)0; }

static void sample(void)
{
    TEST_ASSERT_TRUE(pio_sim_tick_capture(&pio, &tick));
    TEST_ASSERT_TRUE(pio_profile_add(&profile, &tick));
}

static void test_uart_breakpoints_and_profile(void)
{
    const char *src = ".program uart_tx\n.side_set 1 opt\npull side 1 [7]\nset x, 7 side 0 [7]\n"
                      "bitloop:\nout pins, 1\njmp x-- bitloop [6]\n";
    pio_program_t prog;
    pio_source_map_t map;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble_ex(src, NULL, &prog, &map, NULL), prog.error);
    TEST_ASSERT_EQUAL_INT(28, pio_sim_add_program_and_init_sm(&pio, 0, &prog));
    pio_source_view_t view = {&pio, &prog, &map, 28};
    pio_breakpoint_t point;
    TEST_ASSERT_TRUE(pio_source_break_label(&view, 0, "bitloop", &point));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 0x41));
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_run_result_t result = pio_sim_run_until(&pio, &point, 1, 100);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, result.status);
    TEST_ASSERT_EQUAL_UINT64(9, result.ticks);
    point.kind = PIO_BREAK_EXECUTE;
    result = pio_sim_run_until(&pio, &point, 1, 8);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, result.status);
    TEST_ASSERT_EQUAL_UINT64(8, result.ticks);
    TEST_ASSERT_EQUAL_UINT64(17, pio.cycle);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_LIMIT, pio_sim_run_until(&pio, &point, 1, 0).status);
    point.kind = PIO_BREAK_COMMIT;
    TEST_ASSERT_EQUAL_UINT64(8, pio_sim_run_until(&pio, &point, 1, 10).ticks);
    pio_sim_init(&pio);
    TEST_ASSERT_EQUAL_INT(28, pio_sim_add_program_and_init_sm(&pio, 0, &prog));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 0x41));
    pio_sim_sm_set_enabled(&pio, 0, true);
    for (size_t i = 0; i < 100; i++) {
        sample();
    }
    TEST_ASSERT_EQUAL_UINT64(18, profile.committed);
    TEST_ASSERT_EQUAL_UINT64(62, profile.delay);
    TEST_ASSERT_EQUAL_UINT64(20, profile.stalled);
    TEST_ASSERT_EQUAL_UINT64(20, profile.pc_stalls[28]);
    TEST_ASSERT_EQUAL_UINT64(8, profile.pc_commits[30]);
    TEST_ASSERT_EQUAL_UINT64(100, profile.tx_level[0]);
    TEST_ASSERT_EQUAL_UINT64(20, profile.waiting_clocks[PIO_STALL_TX]);
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_TRUE(pio_profile_write_csv(&profile, stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0, SEEK_SET));
    char csv[4096] = {0};
    TEST_ASSERT_GREATER_THAN_UINT(0, fread(csv, 1, sizeof csv - 1U, stream));
    TEST_ASSERT_NOT_NULL(strstr(csv, "sm,metric,index,value\n0,samples,,100\n0,last_cycle,,100\n"));
    TEST_ASSERT_NOT_NULL(strstr(csv, "0,waiting_clocks,tx,20\n"));
    TEST_ASSERT_NOT_NULL(strstr(csv, "0,pc_commits,30,8\n"));
    TEST_ASSERT_NOT_NULL(strstr(csv, "0,tx_level,0,100\n"));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_pending_stalls_divider_and_breakpoint_priority(void)
{
    const uint16_t pull = pio_sim_encode_pull(false, true);
    pio_sim_load(&pio, 0, &pull, 1);
    pio_sm_config cfg = pio_get_default_sm_config();
    sm_config_set_clkdiv_int_frac(&cfg, 2, 0);
    pio_sim_sm_init(&pio, 0, 0, &cfg);
    pio_sim_sm_set_enabled(&pio, 0, true);
    for (size_t i = 0; i < 4; i++) {
        sample();
    }
    TEST_ASSERT_EQUAL_UINT64(2, profile.divider_wait);
    TEST_ASSERT_EQUAL_UINT64(2, profile.stall_attempts[PIO_STALL_TX]);
    TEST_ASSERT_EQUAL_UINT64(3, profile.waiting_clocks[PIO_STALL_TX]);
    pio_sim_sm_set_enabled(&pio, 0, false);
    sample();
    TEST_ASSERT_EQUAL_UINT64(1, profile.disabled);
    TEST_ASSERT_EQUAL_UINT64(3, profile.waiting_clocks[PIO_STALL_TX]);
    TEST_ASSERT_EQUAL_INT(PIO_ORIGIN_NONE, tick.action[0].origin);
    pio_sim_sm_set_enabled(&pio, 0, true);
    const pio_breakpoint_t points[] = {{PIO_BREAK_COMMIT, 0, 0}, {PIO_BREAK_EXECUTE, 0, 0}};
    pio_run_result_t result = pio_sim_run_until(&pio, points, 2, 2);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, result.status);
    TEST_ASSERT_EQUAL_UINT64(1, result.ticks);
    TEST_ASSERT_EQUAL_UINT(1, result.breakpoint);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 42));
    result = pio_sim_run_until(&pio, points, 2, 2);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, result.status);
    TEST_ASSERT_EQUAL_UINT64(2, result.ticks);
    TEST_ASSERT_EQUAL_UINT(0, result.breakpoint);
}

static void run_host(pio_sim_t *block, void *ctx)
{
    (void)ctx;
    pio_sim_sm_exec(block, 0, pio_sim_encode_set(1, 3));
}

static void test_hooks_and_injected_words(void)
{
    pio_program_t prog;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program demo\nout exec, 16\nnop\n", NULL, &prog));
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 0, &prog));
    pio.sm[0].osr = prog.insns[1];
    pio_sim_sm_set_enabled(&pio, 0, true);
    sample();
    TEST_ASSERT_EQUAL_INT(PIO_ORIGIN_FETCH, tick.action[0].origin);
    sample();
    TEST_ASSERT_EQUAL_INT(PIO_ORIGIN_EXEC, tick.action[0].origin);
    const pio_breakpoint_t point = {PIO_BREAK_COMMIT, 0, 1};
    TEST_ASSERT_FALSE(pio_sim_breakpoint_matches(&pio, &point, 0, &tick));
    TEST_ASSERT_EQUAL_UINT64(1, profile.exec_commits);
    TEST_ASSERT_EQUAL_UINT64(0, profile.pc_commits[1]);
    pio_sim_set_device(&pio, run_host, NULL);
    sample();
    TEST_ASSERT_TRUE(pio_sim_breakpoint_matches(&pio, &point, 0, &tick));
    TEST_ASSERT_EQUAL_HEX16(prog.insns[1], tick.action[0].word);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(1, 3), tick.end.sm[0].last_insn);
    TEST_ASSERT_EQUAL_UINT64(1, profile.pc_commits[1]);
    TEST_ASSERT_EQUAL_UINT64(0, profile.host_commits);
    pio_sim_set_device(&pio, NULL, NULL);
    pio_sim_sm_set_enabled(&pio, 0, false);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true));
    sample();
    TEST_ASSERT_EQUAL_INT(PIO_ORIGIN_HOST, tick.action[0].origin);
    TEST_ASSERT_EQUAL_UINT64(1, profile.stalled);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 7));
    sample();
    TEST_ASSERT_EQUAL_UINT64(1, profile.host_commits);
    TEST_ASSERT_EQUAL_UINT64(0, profile.disabled);
    TEST_ASSERT_FALSE(pio_sim_breakpoint_matches(&pio, &point, 0, &tick));
}

static void test_profile_rejects_bad_records(void)
{
    TEST_ASSERT_FALSE(pio_sim_tick_capture(&pio, NULL));
    TEST_ASSERT_FALSE(pio_sim_tick_capture(NULL, &tick));
    TEST_ASSERT_EQUAL_UINT64(0, pio.cycle);
    TEST_ASSERT_FALSE(pio_profile_init(&profile, PIO_SIM_NUM_SM));
    sample();
    TEST_ASSERT_FALSE(pio_profile_add(&profile, &tick));
    tick.end.cycle += 2;
    TEST_ASSERT_FALSE(pio_profile_add(&profile, &tick));
    tick.end.cycle--;
    tick.action[0].pc = 32;
    TEST_ASSERT_FALSE(pio_profile_add(&profile, &tick));
    tick.action[0].pc = 0;
    /* Invalid recorded enum. NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    tick.action[0].stall = (pio_stall_t)99;
    TEST_ASSERT_FALSE(pio_profile_add(&profile, &tick));
    tick.action[0].stall = PIO_STALL_NONE;
    tick.end.sm[0].rx = 9;
    TEST_ASSERT_FALSE(pio_profile_add(&profile, &tick));
    TEST_ASSERT_EQUAL_UINT64(1, profile.samples);
    TEST_ASSERT_EQUAL_UINT64(1, profile.disabled);
    pio_sm_config cfg = pio_get_default_sm_config();
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX);
    pio_sim_sm_set_config(&pio, 0, &cfg);
    TEST_ASSERT_TRUE(pio_sim_tick_capture(&pio, &tick));
    TEST_ASSERT_FALSE(pio_profile_add(&profile, &tick));
    TEST_ASSERT_TRUE(pio_profile_init(&profile, 0));
    TEST_ASSERT_TRUE(pio_profile_add(&profile, &tick));
    TEST_ASSERT_EQUAL_UINT8(8, profile.tx_capacity);
    TEST_ASSERT_EQUAL_UINT64(0, profile.rx_level[0]);
    profile.samples = UINT64_MAX;
    TEST_ASSERT_TRUE(pio_sim_tick_capture(&pio, &tick));
    TEST_ASSERT_FALSE(pio_profile_add(&profile, &tick));
#if PIO_SIM_PIO_VERSION >= 1
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_GET);
    pio_sim_sm_set_config(&pio, 0, &cfg);
    TEST_ASSERT_TRUE(pio_profile_init(&profile, 0));
    sample();
    TEST_ASSERT_EQUAL_UINT8(0, profile.rx_capacity);
    TEST_ASSERT_EQUAL_UINT64(0, profile.rx_level[0]);
#endif
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_uart_breakpoints_and_profile);
    RUN_TEST(test_pending_stalls_divider_and_breakpoint_priority);
    RUN_TEST(test_hooks_and_injected_words);
    RUN_TEST(test_profile_rejects_bad_records);
    return UNITY_END();
}
