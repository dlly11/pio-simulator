/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

#include <string.h>

static pio_chip_t chip;
static pio_chip_recorder_t rec;
static pio_chip_vcd_t writer;
static uint32_t source;
static uint32_t dest;

void setUp(void)
{
    pio_chip_init(&chip);
    source = 42;
    dest = 0;
}
void tearDown(void) { (void)0; }

static void setup_echo(void)
{
    pio_program_t prog;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program echo\npull\nmov isr, osr\npush\n", NULL, &prog));
    TEST_ASSERT_EQUAL_INT(29, pio_sim_add_program_and_init_sm(&chip.blocks[1], 0, &prog));
    pio_sim_sm_set_enabled(&chip.blocks[1], 0, true);
    dma_channel_config cfg = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&cfg, PIO_DMA_DREQ_PIO_TX(1, 0));
    pio_dma_channel_configure(&chip.dma, 0, &cfg, pio_dma_addr_txf(1, 0), pio_dma_addr_mem(&source),
                              1, true);
    cfg = pio_dma_channel_get_default_config(1);
    channel_config_set_dreq(&cfg, PIO_DMA_DREQ_PIO_RX(1, 0));
    channel_config_set_read_increment(&cfg, false);
    pio_dma_channel_configure(&chip.dma, 1, &cfg, pio_dma_addr_mem(&dest), pio_dma_addr_rxf(1, 0),
                              1, true);
    pio_dma_irqn_set_channel_enabled(&chip.dma, 0, 1, true);
}

static void check_echo_vcd(FILE *stream)
{
    static char text[32768];
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0, SEEK_SET));
    size_t n = fread(text, 1, sizeof text - 1U, stream);
    TEST_ASSERT_TRUE(feof(stream));
    text[n] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(text, "$scope module pio1 $end"));
    TEST_ASSERT_NOT_NULL(strstr(text, " p1s0_rx_before rx_before $end"));
    TEST_ASSERT_NULL(strstr(text, "$scope module ch2 "));
    TEST_ASSERT_NULL(strstr(text, "$scope module sm1 "));
    TEST_ASSERT_NULL(strstr(text, " gpio1 "));
    TEST_ASSERT_NOT_NULL(strstr(text, "b1 d0_valid\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "b0 d0_valid\n"));
    const char *last = strrchr(text, '#');
    TEST_ASSERT_NOT_NULL(last);
    TEST_ASSERT_NOT_NULL(strstr(last, "b0001 p1s0_rx_before\n"));
    TEST_ASSERT_NULL(strstr(last, " p1s0_rx\n"));
    TEST_ASSERT_NOT_NULL(strstr(last, "b1 d1_valid\n"));
    TEST_ASSERT_NOT_NULL(strstr(last, "b00000000000000000000000000101010 d1_value\n"));
    TEST_ASSERT_NOT_NULL(strstr(last, " dreq\n"));
}

static void test_chip_echo(void)
{
    setup_echo();
    TEST_ASSERT_TRUE(pio_chip_record_begin(&rec, &chip));
    pio_chip_frame_t *f = &rec.frame;
    TEST_ASSERT_EQUAL_UINT64(0, f->elapsed);
    TEST_ASSERT_EQUAL_UINT32(3, f->busy);
    TEST_ASSERT_EQUAL_UINT32(1, f->remaining[0]);
    TEST_ASSERT_FALSE(f->transfer.valid);
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    pio_chip_vcd_selection_t sel = {.pins = 1, .machines = {0, 1}, .channels = 3};
    TEST_ASSERT_TRUE(pio_chip_vcd_begin(&writer, stream, &rec, &sel));
    sel.channels = 0;
    pio_profile_t profile;
    TEST_ASSERT_TRUE(pio_profile_init(&profile, 0));
    for (unsigned i = 1; i <= 4; i++) {
        TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
        TEST_ASSERT_TRUE(pio_chip_vcd_write(&writer));
        TEST_ASSERT_TRUE(pio_profile_add(&profile, &f->block[1]));
        TEST_ASSERT_EQUAL_UINT64(i, f->elapsed);
        TEST_ASSERT_EQUAL_UINT64(i, f->block[1].end.cycle);
        TEST_ASSERT_EQUAL_UINT8(0, f->tx_before[1][0]);
        TEST_ASSERT_EQUAL_UINT8(i == 4, f->rx_before[1][0]);
        TEST_ASSERT_EQUAL_UINT8(i == 1, f->block[1].end.sm[0].tx);
        TEST_ASSERT_EQUAL_UINT8(0, f->block[1].end.sm[0].rx);
        TEST_ASSERT_EQUAL_INT(i == 1 ? PIO_STEP_STALL : PIO_STEP_COMMIT,
                              f->block[1].action[0].step);
        TEST_ASSERT_EQUAL_INT(i == 4 ? PIO_DMA_ISSUED : PIO_DMA_WAIT_DREQ, f->decision[1]);
        TEST_ASSERT_EQUAL_UINT32(i == 1 ? 1 : (i == 4 ? 2 : 0), f->completed);
        TEST_ASSERT_EQUAL_UINT32(i == 4 ? 3 : 1, f->intr);
        TEST_ASSERT_EQUAL_UINT32(i == 4 ? 2 : 0, f->ints[0]);
        TEST_ASSERT_EQUAL_INT(i == 4, (f->dreq & (1U << PIO_DMA_DREQ_PIO_RX(1, 0))) != 0U);
        TEST_ASSERT_EQUAL_INT(i == 1 || i == 4, f->transfer.valid);
        if (f->transfer.valid) {
            TEST_ASSERT_EQUAL_UINT32(42, f->transfer.value);
            TEST_ASSERT_EQUAL_UINT8(i == 4, f->transfer.channel);
            TEST_ASSERT_EQUAL_UINT8(4, f->transfer.bytes);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(42, dest);
    TEST_ASSERT_EQUAL_UINT64(4, profile.rx_level[0]);
    TEST_ASSERT_TRUE(pio_chip_vcd_end(&writer));
    check_echo_vcd(stream);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_TRUE(pio_chip_record_begin(&rec, &chip));
    TEST_ASSERT_EQUAL_UINT32(0, rec.frame.completed);
    TEST_ASSERT_EQUAL_UINT32(3, rec.frame.intr);
    TEST_ASSERT_EQUAL_UINT64(4, rec.frame.block[1].end.cycle);
    TEST_ASSERT_EQUAL_INT(PIO_ORIGIN_NONE, rec.frame.block[1].action[0].origin);
}

static void test_chip_execution_breakpoints(void)
{
    setup_echo();
    pio_chip_breakpoint_t points[] = {{0, {PIO_BREAK_COMMIT, 0, 29}},
                                      {1, {PIO_BREAK_COMMIT, 0, 29}}};
    pio_run_result_t result = pio_chip_run_until_any(&chip, points, 2, 4);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_HIT, result.status);
    TEST_ASSERT_EQUAL_UINT64(2, result.ticks);
    TEST_ASSERT_EQUAL_UINT(1, result.breakpoint);
    TEST_ASSERT_EQUAL_INT(PIO_RUN_LIMIT, pio_chip_run_until_any(&chip, points, 2, 0).status);
    pio_chip_run(&chip, 2);
    TEST_ASSERT_EQUAL_UINT32(42, dest);
}

static void test_detach_and_reorder(void)
{
    setup_echo();
    TEST_ASSERT_TRUE(pio_chip_record_begin(&rec, &chip));
    pio_sim_group_t extra;
    pio_sim_t *moved[] = {&chip.blocks[1]};
    pio_sim_group_init(&extra, moved, 1);
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_UINT8(0, rec.frame.active & 2U);
    TEST_ASSERT_EQUAL_INT(PIO_DMA_DETACHED, rec.frame.decision[0]);
    TEST_ASSERT_EQUAL_INT(PIO_DMA_DETACHED, rec.frame.decision[1]);
    TEST_ASSERT_EQUAL_UINT32(0, rec.frame.dreq & 0xff00U);
    TEST_ASSERT_FALSE(rec.frame.transfer.valid);
    pio_sim_t *reordered[] = {&chip.blocks[1], &chip.blocks[0]};
    pio_sim_group_init_shared(&chip.grp, reordered, 2);
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_UINT8(3, rec.frame.active);
    TEST_ASSERT_EQUAL_UINT64(2, rec.frame.block[0].end.cycle);
    TEST_ASSERT_EQUAL_UINT64(1, rec.frame.block[1].end.cycle);
    TEST_ASSERT_EQUAL_UINT8(29, rec.frame.block[1].action[0].pc);
    TEST_ASSERT_EQUAL_INT(PIO_DMA_ISSUED, rec.frame.decision[0]);
    TEST_ASSERT_EQUAL_UINT8(1, rec.frame.transfer.write.slot);
    TEST_ASSERT_EQUAL_INT(PIO_DMA_ADDR_PIO_TXF, rec.frame.transfer.write.kind);
}

static void acknowledge(pio_dma_t *d, uint8_t ch, void *ctx)
{
    (void)ctx;
    pio_dma_irqn_acknowledge_channel(d, 0, ch);
    dma_channel_config cfg = pio_dma_channel_get_default_config(ch);
    channel_config_set_dreq(&cfg, PIO_DMA_TREQ_TIMER(2));
    pio_dma_channel_configure(d, ch, &cfg, pio_dma_addr_mem(&dest), pio_dma_addr_mem(&source), 1,
                              true);
}

static void test_arbitration_timer_and_callback(void)
{
    const uint8_t last = PIO_SIM_DMA_NUM_CHANNELS - 1U;
    dma_channel_config cfg = pio_dma_channel_get_default_config(last);
    channel_config_set_high_priority(&cfg, true);
    channel_config_set_transfer_data_size(&cfg, DMA_SIZE_16);
    channel_config_set_bswap(&cfg, true);
    channel_config_set_dreq(&cfg, PIO_DMA_TREQ_TIMER(0));
    uint8_t data[] = {0x12, 0x34};
    pio_dma_channel_configure(&chip.dma, last, &cfg, pio_dma_addr_txf(0, 1), pio_dma_addr_mem(data),
                              1, true);
    pio_dma_channel_set_callback(&chip.dma, last, acknowledge, NULL);
    pio_dma_timer_set_fraction(&chip.dma, 0, 1, 2);
    cfg = pio_dma_channel_get_default_config(0);
    channel_config_set_irq_quiet(&cfg, true);
    pio_dma_channel_configure(&chip.dma, 0, &cfg, pio_dma_addr_mem(&dest),
                              pio_dma_addr_mem(&source), 1, false);
    TEST_ASSERT_TRUE(pio_chip_record_begin(&rec, &chip));
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_INT(PIO_DMA_WAIT_TIMER, rec.frame.decision[last]);
    TEST_ASSERT_EQUAL_INT(PIO_DMA_IDLE, rec.frame.decision[0]);
    pio_dma_start_channel_mask(&chip.dma, 1);
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_INT(PIO_DMA_READY, rec.frame.decision[0]);
    TEST_ASSERT_EQUAL_INT(PIO_DMA_ISSUED, rec.frame.decision[last]);
    TEST_ASSERT_EQUAL_UINT32(1, rec.frame.timer_credit);
    TEST_ASSERT_FALSE(chip.dma.timer[0].credit);
    TEST_ASSERT_EQUAL_UINT32(1U << last, rec.frame.completed);
    TEST_ASSERT_EQUAL_UINT32(0, rec.frame.intr);
    TEST_ASSERT_EQUAL_HEX32(0x1234, rec.frame.transfer.value);
    TEST_ASSERT_EQUAL_UINT8(PIO_DMA_TREQ_TIMER(0), rec.frame.transfer.treq);
    TEST_ASSERT_EQUAL_UINT8(2, rec.frame.transfer.bytes);
    TEST_ASSERT_EQUAL_UINT32(1, rec.frame.remaining[last]);
    pio_sim_sm_exec(&chip.blocks[0], 1, pio_sim_encode_pull(false, true));
    TEST_ASSERT_EQUAL_HEX32(0x12341234, chip.blocks[0].sm[1].osr);
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_INT(PIO_DMA_WAIT_TIMER, rec.frame.decision[last]);
    TEST_ASSERT_EQUAL_UINT32(1, rec.frame.completed);
    TEST_ASSERT_EQUAL_UINT32(0, rec.frame.intr);
    TEST_ASSERT_EQUAL_UINT32(42, dest);
}

/* A cycle callback can issue a second instruction and make an RX request
 * visible between the clocked fetch and arbitration. */
static void push_after_cycle(const pio_sim_snapshot_t *sample, void *context)
{
    pio_sim_t *pio = context;
    TEST_ASSERT_EQUAL_UINT64(1, sample->cycle);
    TEST_ASSERT_EQUAL_UINT8(0, sample->sm[0].rx);
    pio_sim_sm_exec(pio, 0, pio_sim_encode_push(false, true));
    pio_sim_set_cycle_trace(pio, NULL, NULL);
}

static void test_callback_lane_and_unpaced_errors(void)
{
    pio_sim_t *pio = &chip.blocks[0];
    uint16_t nop = pio_sim_encode_nop();
    pio_sim_load(pio, 0, &nop, 1);
    pio_sim_sm_set_enabled(pio, 0, true);
    pio->sm[0].isr = 0xAB452389;
    pio_sim_set_cycle_trace(pio, push_after_cycle, pio);
    dma_channel_config cfg = pio_dma_channel_get_default_config(0);
    channel_config_set_read_increment(&cfg, false);
    channel_config_set_transfer_data_size(&cfg, DMA_SIZE_8);
    channel_config_set_dreq(&cfg, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&chip.dma, 0, &cfg, pio_dma_addr_txf(0, 1),
                              pio_dma_addr_rxf_offset(0, 0, 1), 1, true);
    TEST_ASSERT_TRUE(pio_chip_record_begin(&rec, &chip));
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_UINT16(nop, rec.frame.block[0].action[0].word);
    TEST_ASSERT_EQUAL_UINT16(pio_sim_encode_push(false, true),
                             rec.frame.block[0].end.sm[0].last_insn);
    TEST_ASSERT_EQUAL_UINT8(1, rec.frame.rx_before[0][0]);
    TEST_ASSERT_EQUAL_UINT8(0, rec.frame.block[0].end.sm[0].rx);
    TEST_ASSERT_EQUAL_UINT8(1, rec.frame.transfer.read.byte_offset);
    TEST_ASSERT_EQUAL_UINT8(1, rec.frame.transfer.write.sm);
    TEST_ASSERT_EQUAL_HEX32(0x23, rec.frame.transfer.value);
    for (uint8_t i = 1; i < PIO_SIM_FIFO_DEPTH; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_put(pio, 1, i));
    }
    channel_config_set_dreq(&cfg, PIO_DMA_TREQ_FORCE);
    channel_config_set_irq_quiet(&cfg, true);
    pio_dma_channel_configure(&chip.dma, 0, &cfg, pio_dma_addr_txf(0, 1), pio_dma_addr_rxf(0, 0), 1,
                              true);
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_TRUE(rec.frame.transfer.valid);
    TEST_ASSERT_EQUAL_UINT32(1, rec.frame.completed);
    TEST_ASSERT_EQUAL_UINT8(PIO_FDEBUG_TXOVER, rec.frame.block[0].end.sm[1].fdebug);
    TEST_ASSERT_EQUAL_UINT8(PIO_FDEBUG_RXUNDER, rec.frame.block[0].end.sm[0].fdebug);
    pio_dma_irqn_acknowledge_channel(&chip.dma, 0, 0);
    chip.dma.ch[0].trans_count_reload = 0;
    pio_dma_start_channel_mask(&chip.dma, 1);
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_FALSE(rec.frame.transfer.valid);
    TEST_ASSERT_EQUAL_UINT32(0, rec.frame.completed);
    TEST_ASSERT_EQUAL_UINT32(1, rec.frame.intr);
}

#if PIO_SIM_HAS_DMA_MODES
static void test_retrigger_and_endless(void)
{
    dma_channel_config cfg = pio_dma_channel_get_default_config(15);
    channel_config_set_read_increment(&cfg, false);
    pio_dma_channel_configure(&chip.dma, 15, &cfg, pio_dma_addr_mem(&dest),
                              pio_dma_addr_mem(&source),
                              dma_encode_transfer_count_with_self_trigger(1), true);
    TEST_ASSERT_TRUE(pio_chip_record_begin(&rec, &chip));
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_UINT32(1U << 15, rec.frame.completed);
    TEST_ASSERT_EQUAL_UINT32(1U << 15, rec.frame.busy);
    TEST_ASSERT_EQUAL_UINT32(1, rec.frame.remaining[15]);
    pio_dma_channel_abort(&chip.dma, 15);
    pio_dma_channel_configure(&chip.dma, 15, &cfg, pio_dma_addr_mem(&dest),
                              pio_dma_addr_mem(&source), dma_encode_endless_transfer_count(), true);
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_UINT32(0, rec.frame.completed);
    TEST_ASSERT_EQUAL_UINT32(1U << 15, rec.frame.busy);
    TEST_ASSERT_EQUAL_UINT8(15, rec.frame.transfer.channel);
    TEST_ASSERT_EQUAL_UINT64(2, rec.frame.block[2].end.cycle);
}
#endif

static void test_chip_vcd_invalid(void)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_FALSE(pio_chip_record_begin(&rec, NULL));
    TEST_ASSERT_TRUE(pio_chip_record_begin(&rec, &chip));
    pio_chip_vcd_selection_t sel = {.channels = UINT32_MAX};
    TEST_ASSERT_FALSE(pio_chip_vcd_begin(&writer, stream, &rec, &sel));
    sel.channels = 1;
    sel.machines[1] = 16;
    TEST_ASSERT_FALSE(pio_chip_vcd_begin(&writer, stream, &rec, &sel));
    TEST_ASSERT_TRUE(pio_chip_vcd_begin(&writer, stream, &rec, NULL));
    TEST_ASSERT_FALSE(pio_chip_vcd_write(&writer));
    TEST_ASSERT_FALSE(pio_chip_vcd_end(&writer));
    TEST_ASSERT_TRUE(pio_chip_vcd_begin(&writer, stream, &rec, NULL));
    TEST_ASSERT_TRUE(pio_chip_record_tick(&rec));
    chip.clk.clksys_div_int = 2;
    TEST_ASSERT_FALSE(pio_chip_vcd_write(&writer));
    TEST_ASSERT_FALSE(pio_chip_vcd_end(&writer));
    TEST_ASSERT_FALSE(pio_chip_vcd_begin(&writer, stream, &rec, NULL));
    rec.frame.elapsed = UINT64_MAX;
    TEST_ASSERT_FALSE(pio_chip_record_tick(&rec));
    TEST_ASSERT_EQUAL_UINT64(1, chip.blocks[0].cycle);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_chip_echo);
    RUN_TEST(test_chip_execution_breakpoints);
    RUN_TEST(test_detach_and_reorder);
    RUN_TEST(test_arbitration_timer_and_callback);
    RUN_TEST(test_callback_lane_and_unpaced_errors);
#if PIO_SIM_HAS_DMA_MODES
    RUN_TEST(test_retrigger_and_endless);
#endif
    RUN_TEST(test_chip_vcd_invalid);
    return UNITY_END();
}
