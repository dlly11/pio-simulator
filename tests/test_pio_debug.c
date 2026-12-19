/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

#include <stdio.h>
#include <string.h>

static pio_sim_t pio;

void setUp(void) { pio_sim_init(&pio); }
void tearDown(void) {}

static void test_inspect_words_and_wrapped_fifos(void)
{
    pio_program_t program;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program echo\npull\nmov isr, osr\npush\n", NULL, &program));
    TEST_ASSERT_EQUAL_INT(29, pio_sim_add_program_and_init_sm(&pio, 2, &program));
    char text[64];
    uint16_t first = pio_sim_sm_get_instruction(&pio, 2);
    TEST_ASSERT_TRUE(pio_sim_sm_disassemble(&pio, 2, first, text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("pull block", text);
    TEST_ASSERT_FALSE(pio_sim_sm_disassemble(NULL, 2, first, text, sizeof text));
    TEST_ASSERT_FALSE(pio_sim_sm_disassemble(&pio, 4, first, text, sizeof text));
    pio_sim_sm_set_enabled(&pio, 2, true);
    uint32_t word = 0;
    for (uint32_t i = 0; i < 7; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 2, i));
        pio_sim_run(&pio, 3);
        TEST_ASSERT_TRUE(pio_sim_sm_get(&pio, 2, &word));
    }
    for (uint32_t i = 7; i < 11; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 2, i));
    }
    for (uint8_t i = 0; i < 4; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_peek_tx(&pio, 2, i, &word));
        TEST_ASSERT_EQUAL_UINT32(7U + i, word);
    }
    pio_sim_run(&pio, 12);
    for (uint8_t i = 0; i < 4; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_peek_rx(&pio, 2, i, &word));
        TEST_ASSERT_EQUAL_UINT32(7U + i, word);
    }
    TEST_ASSERT_FALSE(pio_sim_sm_peek_rx(&pio, 2, 4, &word));
    TEST_ASSERT_FALSE(pio_sim_sm_peek_tx(&pio, 2, 0, &word));
    TEST_ASSERT_FALSE(pio_sim_sm_peek_rx(&pio, 2, 0, NULL));
    TEST_ASSERT_FALSE(pio_sim_sm_peek_rx(NULL, 2, 0, &word));
    TEST_ASSERT_FALSE(pio_sim_sm_peek_tx(&pio, 4, 0, &word));
    TEST_ASSERT_EQUAL_UINT32(10, word);
    TEST_ASSERT_EQUAL_UINT8(0, pio_sim_sm_get_fdebug(&pio, 2));
    TEST_ASSERT_EQUAL_UINT8(4, pio_sim_sm_get_rx_fifo_level(&pio, 2));
    TEST_ASSERT_TRUE(pio_sim_sm_get(&pio, 2, &word));
    TEST_ASSERT_EQUAL_UINT32(7, word);
}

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

static void detach_after_first(const pio_sim_t *block, uint8_t sm, uint8_t pc, uint16_t word,
                               void *ctx)
{
    (void)pc;
    (void)word;
    TEST_ASSERT_EQUAL_PTR(&pio, block);
    TEST_ASSERT_EQUAL_UINT8(0, sm);
    (*(unsigned *)ctx)++;
    pio_sim_set_trace(&pio, NULL, NULL);
}

static void test_trace_can_detach_during_simultaneous_commits(void)
{
    unsigned calls = 0;
    const uint16_t words[] = {pio_sim_encode_nop(), pio_sim_encode_nop()};
    pio_sim_load(&pio, 0, words, 2);
    pio_sim_set_sm_mask_enabled(&pio, 3, true);
    pio_sim_set_trace(&pio, detach_after_first, &calls);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT(1, calls);
    TEST_ASSERT_EQUAL_UINT8(2, pio_sim_sm_get_pc(&pio, 1));
}

typedef struct {
    uint8_t sm;
    uint8_t pc;
    uint16_t word;
} commit_t;

typedef struct {
    commit_t entries[3];
    size_t count;
} commit_log_t;

static void remember_commit(const pio_sim_t *block, uint8_t sm, uint8_t pc, uint16_t word,
                            void *ctx)
{
    (void)block;
    commit_log_t *log = ctx;
    TEST_ASSERT_LESS_THAN_UINT(3, log->count);
    log->entries[log->count++] = (commit_t){sm, pc, word};
}

static void exec_on_other_block(pio_sim_t *block, void *ctx)
{
    (void)block;
    pio_sim_sm_exec(ctx, 0, pio_sim_encode_set(PIO_DST_Y, 5));
}

static void test_device_exec_does_not_duplicate_or_replace_a_commit(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *second = pio_chip_pio(&chip, 1);
    const uint16_t set_x = pio_sim_encode_set(PIO_DST_X, 3);
    const uint16_t set_y = pio_sim_encode_set(PIO_DST_Y, 5);
    pio_sim_load(second, 0, &set_x, 1);
    commit_log_t log = {0};
    pio_sim_set_trace(second, remember_commit, &log);
    pio_sim_set_device(pio_chip_pio(&chip, 0), exec_on_other_block, second);

    /* Disabled SM. Only the synchronous host instruction commits. */
    pio_chip_tick(&chip);
    TEST_ASSERT_EQUAL_UINT(1, log.count);
    TEST_ASSERT_EQUAL_HEX16(set_y, log.entries[0].word);
    TEST_ASSERT_EQUAL_UINT8(0, log.entries[0].pc);

    /* The host instruction runs before the second block dispatches its trace. */
    pio_sim_sm_set_enabled(second, 0, true);
    pio_chip_tick(&chip);
    TEST_ASSERT_EQUAL_UINT(3, log.count);
    TEST_ASSERT_EQUAL_HEX16(set_y, log.entries[1].word);
    TEST_ASSERT_EQUAL_UINT8(1, log.entries[1].pc);
    TEST_ASSERT_EQUAL_HEX16(set_x, log.entries[2].word);
    TEST_ASSERT_EQUAL_UINT8(0, log.entries[2].pc);
}

static void replace_trace_and_exec(const pio_sim_t *block, uint8_t sm, uint8_t pc, uint16_t word,
                                   void *ctx)
{
    commit_log_t *logs = ctx;
    TEST_ASSERT_EQUAL_UINT8(0, sm);
    remember_commit(block, sm, pc, word, &logs[0]);
    pio_sim_set_trace(&pio, remember_commit, &logs[1]);
    pio_sim_sm_exec(&pio, 1, pio_sim_encode_set(PIO_DST_Y, 6));
}

static void test_replacement_trace_receives_original_sibling_commit(void)
{
    const uint16_t nop = pio_sim_encode_nop();
    pio_sim_load(&pio, 0, &nop, 1);
    pio_sim_set_sm_mask_enabled(&pio, 3, true);
    commit_log_t logs[2] = {0};
    pio_sim_set_trace(&pio, replace_trace_and_exec, logs);
    pio_sim_tick(&pio);
    TEST_ASSERT_EQUAL_UINT(1, logs[0].count);
    TEST_ASSERT_EQUAL_HEX16(nop, logs[0].entries[0].word);
    TEST_ASSERT_EQUAL_UINT(2, logs[1].count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 6), logs[1].entries[0].word);
    TEST_ASSERT_EQUAL_HEX16(nop, logs[1].entries[1].word);
    TEST_ASSERT_EQUAL_UINT8(1, logs[1].entries[1].sm);
    TEST_ASSERT_EQUAL_UINT8(0, logs[1].entries[1].pc);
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

static void post_events(pio_sim_t *block, void *ctx)
{
    static const pio_stimulus_t stale[] = {{0, 0, PIO_DRIVE_HIGH}, {1, 1, PIO_DRIVE_HIGH}};
    pio_sim_t *other = ctx;
    TEST_ASSERT_FALSE(pio_sim_set_stimulus(block, stale, 2));
    TEST_ASSERT_FALSE(pio_sim_set_stimulus(other, stale, 2));
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(other, stale + 1, 1));
    pio_sim_set_device(block, NULL, NULL);
}

static void post_after_clock(const pio_sim_snapshot_t *sample, void *ctx)
{
    static const pio_stimulus_t event = {1, 3, PIO_DRIVE_HIGH};
    TEST_ASSERT_EQUAL_UINT64(event.cycle, sample->cycle);
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(ctx, &event, 1));
    pio_sim_set_cycle_trace(ctx, NULL, NULL);
}

static void test_schedule_from_callbacks_respects_the_input_phase(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *first = pio_chip_pio(&chip, 0);
    const pio_stimulus_t original = {1, 2, PIO_DRIVE_HIGH};
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(first, &original, 1));
    pio_sim_set_device(first, post_events, pio_chip_pio(&chip, 1));
    pio_chip_tick(&chip);
    pio_chip_tick(&chip);
    TEST_ASSERT_FALSE(pio_sim_get_pin(first, 0));
    TEST_ASSERT_TRUE(pio_sim_get_pin(first, 1));
    TEST_ASSERT_TRUE(pio_sim_get_pin(first, 2));

    pio_sim_set_cycle_trace(&pio, post_after_clock, &pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 3));
}

static void schedule_on_last_block(const pio_sim_snapshot_t *sample, void *ctx)
{
    pio_chip_t *chip = ctx;
    pio_sim_t *last = pio_chip_pio(chip, PIO_SIM_NUM_PIO - 1U);
    TEST_ASSERT_EQUAL_UINT64(sample->cycle, pio_sim_get_cycle(last));
    static const pio_stimulus_t next = {1, 5, PIO_DRIVE_HIGH};
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(last, &next, 1));
    pio_sim_set_cycle_trace(pio_chip_pio(chip, 0), NULL, NULL);
}

static void test_cycle_trace_observes_all_blocks_at_the_same_clock(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *first = pio_chip_pio(&chip, 0);
    pio_sim_set_cycle_trace(first, schedule_on_last_block, &chip);
    pio_chip_tick(&chip);
    TEST_ASSERT_FALSE(pio_sim_get_pin(first, 5));
    pio_chip_tick(&chip);
    TEST_ASSERT_TRUE(pio_sim_get_pin(first, 5));
}

#if PIO_SIM_HAS_GPIO_BASE
static void test_stall_description_uses_absolute_gpio(void)
{
    pio_program_t program;
    TEST_ASSERT_TRUE(
        pio_asm_assemble(".program t\nwait 1 gpio 40 [2]\nwait 1 pin 3\n", NULL, &program));
    TEST_ASSERT_TRUE(pio_sim_try_set_gpio_base(&pio, 16));
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 7, &program));
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_tick(&pio);
    char text[128];
    TEST_ASSERT_TRUE(pio_sim_describe_stall(&pio, 0, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("SM0 PC 7 (wait 1 gpio 40 [2]) waiting for pin level", text);
    TEST_ASSERT_TRUE(
        pio_sim_sm_disassemble(&pio, 0, pio_sim_sm_get_instruction(&pio, 0), text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("wait 1 gpio 40 [2]", text);
    /* A raw word only carries the position within the block's window. */
    TEST_ASSERT_TRUE(
        pio_sim_disassemble(pio_sim_sm_get_instruction(&pio, 0), NULL, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("wait 1 gpio 24 [2]", text);
    pio_sim_set_pin(&pio, 40, true);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_TRUE(pio_sim_describe_stall(&pio, 0, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("SM0 PC 8 (wait 1 pin 3) waiting for pin level", text);
}
#endif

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

static void test_pin_change_tracks_each_blocks_own_pads(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_group_init(&chip.grp, chip.grp.blk, chip.grp.count);
    const uint8_t last = PIO_SIM_NUM_PIO - 1U;
    pio_sim_t *watched = pio_chip_pio(&chip, last);
    pio_sim_set_pin(watched, 4, true);
    TEST_ASSERT_FALSE(pio_sim_get_pin(pio_chip_pio(&chip, 0), 4));

    const pio_breakpoint_t change = {PIO_BREAK_PIN_CHANGE, 4, 0};
    const pio_chip_breakpoint_t points[] = {
        {0, change}, {last, {PIO_BREAK_PIN_CHANGE, 3, 0}}, {last, change}};
    pio_run_result_t hit = pio_chip_run_until(&chip, last, &change, 1, 0);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_LIMIT, hit.status);
    const pio_stimulus_t event = {2, 4, PIO_DRIVE_LOW};
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(watched, &event, 1));
    hit = pio_chip_run_until_any(&chip, points, 3, 6);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, hit.status);
    TEST_ASSERT_EQUAL_UINT(2, hit.breakpoint);
    TEST_ASSERT_EQUAL_UINT64(3, hit.ticks);
    TEST_ASSERT_FALSE(pio_sim_get_pin(watched, 4));

    const pio_stimulus_t rise = {3, 4, PIO_DRIVE_HIGH};
    TEST_ASSERT_TRUE(pio_sim_set_stimulus(watched, &rise, 1));
    hit = pio_chip_run_until(&chip, last, &change, 1, 1);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, hit.status);
    TEST_ASSERT_EQUAL_UINT64(1, hit.ticks);
}

static void test_chip_breakpoints_check_all_blocks_in_array_order(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *first = pio_chip_pio(&chip, 0);
    pio_sim_t *second = pio_chip_pio(&chip, 1);
    const uint16_t signal = pio_sim_encode_irq(false, false, 3);
    const uint16_t nop = pio_sim_encode_nop();
    pio_sim_load(first, 0, &nop, 1);
    pio_sim_load(second, 0, &signal, 1);
    pio_sim_sm_set_enabled(first, 0, true);
    pio_sim_sm_set_enabled(second, 0, true);
    pio_chip_breakpoint_t points[] = {
        {0, {PIO_BREAK_IRQ, 3, 1}}, {1, {PIO_BREAK_IRQ, 3, 1}}, {0, {PIO_BREAK_PC, 0, 1}}};
    pio_run_result_t hit = pio_chip_run_until_any(&chip, points, 3, 2);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, hit.status);
    TEST_ASSERT_EQUAL_UINT(1, hit.breakpoint);
    TEST_ASSERT_EQUAL_UINT64(1, hit.ticks);
    TEST_ASSERT_EQUAL_UINT64(0, pio_chip_run_until_any(&chip, points, 3, 0).ticks);
    points[2].block = PIO_SIM_NUM_PIO;
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until_any(&chip, points, 3, 1).status);
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(first));
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until_any(NULL, points, 3, 1).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until_any(&chip, NULL, 1, 1).status);
}

static void test_single_block_and_chip_breakpoints_agree_on_last_block(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    const uint8_t last = PIO_SIM_NUM_PIO - 1U;
    pio_sim_t *block = pio_chip_pio(&chip, last);
    const uint16_t wait = pio_sim_encode_wait(1, PIO_WAIT_IRQ, 1);
    pio_sim_load(block, 0, &wait, 1);
    pio_sim_sm_set_enabled(block, 0, true);

    const pio_breakpoint_t points[] = {{PIO_BREAK_STALL, 0, PIO_STALL_PIN},
                                       {PIO_BREAK_STALL, 0, PIO_STALL_IRQ},
                                       {PIO_BREAK_STALL, 0, PIO_STALL_NONE}};
    const pio_chip_breakpoint_t multi[] = {{last, points[0]}, {last, points[1]}, {last, points[2]}};
    pio_run_result_t hit = pio_chip_run_until(&chip, last, points, 3, 1);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, hit.status);
    TEST_ASSERT_EQUAL_UINT64(1, hit.ticks);
    TEST_ASSERT_EQUAL_UINT(1, hit.breakpoint);
    TEST_ASSERT_EQUAL_UINT(1, pio_chip_run_until_any(&chip, multi, 3, 0).breakpoint);
    TEST_ASSERT_EQUAL_UINT(1, pio_sim_run_until(block, points, 3, 0).breakpoint);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_LIMIT, pio_chip_run_until(&chip, 0, points, 3, 0).status);
}

static void test_invalid_breakpoints_take_precedence_over_initial_hits(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    const pio_breakpoint_t points[] = {{PIO_BREAK_PC, 0, 0}, {PIO_BREAK_IRQ, 0, 2}};
    const pio_chip_breakpoint_t multi[] = {{1, points[0]}, {0, points[1]}};
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_sim_run_until(&pio, points, 2, 1).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until(&chip, 1, points, 2, 1).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until_any(&chip, multi, 2, 1).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until(NULL, 1, points, 1, 1).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until(&chip, 1, NULL, 1, 1).status);
    pio_run_result_t bad = pio_chip_run_until(&chip, PIO_SIM_NUM_PIO, points, 1, 1);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, bad.status);
    TEST_ASSERT_TRUE(bad.breakpoint == SIZE_MAX);
    TEST_ASSERT_EQUAL_UINT64(0, bad.ticks);
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(pio_chip_pio(&chip, 0)));
}

static void test_dma_breakpoint_is_a_fresh_completion_even_when_quiet(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    uint32_t src[] = {10, 20};
    uint32_t dst = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(2);
    channel_config_set_irq_quiet(&c, true);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&chip.dma, 2, &c, pio_dma_addr_mem(&dst),
                                                   pio_dma_addr_mem(src), 2, true));
    pio_chip_breakpoint_t points[] = {{1, {PIO_BREAK_DMA_COMPLETE, 1, 0}},
                                      {0, {PIO_BREAK_DMA_COMPLETE, 2, 0}}};
    pio_run_result_t hit = pio_chip_run_until_any(&chip, points, 2, 2);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, hit.status);
    TEST_ASSERT_EQUAL_UINT(1, hit.breakpoint);
    TEST_ASSERT_EQUAL_UINT64(2, hit.ticks);
    TEST_ASSERT_EQUAL_UINT32(20, dst);
    TEST_ASSERT_EQUAL_UINT32(0, pio_dma_get_intr(&chip.dma));
    pio_breakpoint_t done = points[1].point;
    TEST_ASSERT_EQUAL_INT(PIO_RUN_LIMIT, pio_chip_run_until(&chip, 0, &done, 1, 0).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_LIMIT, pio_chip_run_until_any(&chip, points, 2, 1).status);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_sim_run_until(&pio, &done, 1, 1).status);
    done.index = PIO_SIM_DMA_NUM_CHANNELS;
    TEST_ASSERT_EQUAL_INT(PIO_RUN_INVALID, pio_chip_run_until(&chip, 0, &done, 1, 1).status);
}

#if PIO_SIM_HAS_DMA_MODES
static void test_dma_breakpoint_observes_repeating_channel(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    uint32_t src = 42;
    uint32_t dst = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_read_increment(&c, false);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(
        &chip.dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(&src),
        dma_encode_transfer_count_with_self_trigger(2), true));
    const pio_breakpoint_t done = {PIO_BREAK_DMA_COMPLETE, 0, 0};
    for (unsigned i = 0; i < 2; i++) {
        pio_run_result_t r = pio_chip_run_until(&chip, 0, &done, 1, 3);
        TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, r.status);
        TEST_ASSERT_EQUAL_UINT64(2, r.ticks);
        TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&chip.dma, 0));
    }
    pio_dma_channel_abort(&chip.dma, 0);
}
#endif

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

static void check_clock_timestamp(pio_clk_tree_t clock, uint64_t cycle, const char *expected)
{
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    pio_vcd_t vcd;
    TEST_ASSERT_TRUE(pio_vcd_begin_clock(&vcd, f, &clock, 0, 0));
    pio_clk_init_default(&clock); /* The writer keeps the rate captured at open. */
    pio_sim_snapshot_t sample = {.cycle = cycle};
    TEST_ASSERT_TRUE(pio_vcd_write(&vcd, &sample));
    TEST_ASSERT_TRUE(pio_vcd_end(&vcd));
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    char line[128];
    do {
        TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), f));
    } while (line[0] != '#');
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
    TEST_ASSERT_EQUAL_STRING(expected, line);
}

static void test_vcd_retains_fractional_clock_frequency(void)
{
    pio_clk_tree_t clock;
    pio_clk_init_default(&clock);
    clock.bypass_pll = true;
    clock.clksys_div_int = 8192;
    /* 12 MHz / 8192 is 1464.84375 Hz. Rounding to 1465 loses almost 1 ms. */
    check_clock_timestamp(clock, 12000, "#8192000000000\n");
#if PIO_SIM_PIO_VERSION == 0
    clock.xosc_hz = 1000000;
    clock.clksys_div_int = 16000000;
    TEST_ASSERT_EQUAL_UINT64(0, pio_clk_sys_hz(&clock));
    check_clock_timestamp(clock, 1, "#16000000000000\n");
#endif
}

static void test_vcd_long_trace_with_fractional_pll_and_divider(void)
{
    pio_clk_tree_t clock;
    pio_clk_init_default(&clock);
    clock.xosc_hz = 11999999;
    clock.pll_fbdiv = 123;
    clock.pll_postdiv1 = 6;
    clock.clksys_div_int = 2;
    clock.clksys_div_frac = 1;
    /* Round cycles * 10^12 * 12 * (2 + 1/scale) / (11999999 * 123) only once. */
#if PIO_SIM_PIO_VERSION == 0
    check_clock_timestamp(clock, UINT64_C(900000000000000), "#14662729880430742068\n");
#else
    check_clock_timestamp(clock, UINT64_C(900000000000000), "#14634259210661082596\n");
#endif
}

static void test_vcd_fractional_timestamp_overflow(void)
{
    pio_clk_tree_t clock;
    pio_clk_init_default(&clock);
    clock.bypass_pll = true;
    clock.clksys_div_int = 8192;
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    pio_vcd_t vcd;
    TEST_ASSERT_TRUE(pio_vcd_begin_clock(&vcd, f, &clock, 0, 0));
    /* Last full cycle before UINT64_MAX picoseconds at 12 MHz / 8192. */
    pio_sim_snapshot_t sample = {.cycle = UINT64_C(27021597764)};
    TEST_ASSERT_TRUE(pio_vcd_write(&vcd, &sample));
    sample.cycle++;
    TEST_ASSERT_FALSE(pio_vcd_write(&vcd, &sample));
    TEST_ASSERT_FALSE(pio_vcd_end(&vcd));
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

static void test_vcd_errors(void)
{
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    pio_vcd_t vcd;
    pio_sim_snapshot_t sample = {0};
    pio_clk_tree_t invalid = {0};
    TEST_ASSERT_FALSE(pio_vcd_begin_clock(&vcd, f, NULL, 1, 1));
    TEST_ASSERT_FALSE(pio_vcd_begin_clock(&vcd, f, &invalid, 1, 1));
    TEST_ASSERT_FALSE(pio_vcd_begin(&vcd, f, 0, 1, 1));
    TEST_ASSERT_FALSE(pio_vcd_begin(&vcd, f, UINT64_C(1) + UINT32_MAX, 1, 1));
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
    RUN_TEST(test_inspect_words_and_wrapped_fifos);
    RUN_TEST(test_trace_can_detach_during_simultaneous_commits);
    RUN_TEST(test_device_exec_does_not_duplicate_or_replace_a_commit);
    RUN_TEST(test_replacement_trace_receives_original_sibling_commit);
    RUN_TEST(test_cycle_trace_includes_delay_stall_and_idle);
    RUN_TEST(test_schedule_validates_before_replacing);
    RUN_TEST(test_schedule_from_callbacks_respects_the_input_phase);
    RUN_TEST(test_cycle_trace_observes_all_blocks_at_the_same_clock);
#if PIO_SIM_HAS_GPIO_BASE
    RUN_TEST(test_stall_description_uses_absolute_gpio);
#endif
    RUN_TEST(test_stall_and_breakpoint_order);
    RUN_TEST(test_chip_run_steps_dma_and_shared_inputs);
    RUN_TEST(test_pin_change_tracks_each_blocks_own_pads);
    RUN_TEST(test_chip_breakpoints_check_all_blocks_in_array_order);
    RUN_TEST(test_single_block_and_chip_breakpoints_agree_on_last_block);
    RUN_TEST(test_invalid_breakpoints_take_precedence_over_initial_hits);
    RUN_TEST(test_dma_breakpoint_is_a_fresh_completion_even_when_quiet);
#if PIO_SIM_HAS_DMA_MODES
    RUN_TEST(test_dma_breakpoint_observes_repeating_channel);
#endif
    RUN_TEST(test_vcd_timestamps_and_values);
    RUN_TEST(test_vcd_retains_fractional_clock_frequency);
    RUN_TEST(test_vcd_long_trace_with_fractional_pll_and_divider);
    RUN_TEST(test_vcd_fractional_timestamp_overflow);
    RUN_TEST(test_vcd_errors);
    return UNITY_END();
}
