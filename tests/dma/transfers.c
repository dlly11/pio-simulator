/* SPDX-License-Identifier: MIT */
#include "fixture.h"

static void test_dreq_paced_echo_roundtrip(void)
{
    load_echo_prog();
    uint32_t in[3] = {0x11111111U, 0x22222222U, 0x33333333U};
    uint32_t out[3] = {0};
    configure_echo_pair(in, out, 3);
    tick_all(100);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 1));
    TEST_ASSERT_EQUAL_HEX32(0x11111111U, out[0]);
    TEST_ASSERT_EQUAL_HEX32(0x22222222U, out[1]);
    TEST_ASSERT_EQUAL_HEX32(0x33333333U, out[2]);
}

static void test_tx_dreq_pacing_respects_fifo_depth(void)
{
    /* No SM consuming: a TX-paced channel fills the 4-deep FIFO and stalls. */
    static uint32_t in[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(in), 8, true);
    tick_all(20);
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(4U, pio_dma_channel_get_trans_count(&dma, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_full(&pio, 0));
}

static void test_unpaced_tx_drops_excess_word(void)
{
    uint32_t data[] = {7, 8, 9, 10, 11};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0),
                                                   pio_dma_addr_mem(data), 5, true));
    tick_all(5);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(1, pio_dma_get_intr(&dma));
    TEST_ASSERT_EQUAL_UINT8(PIO_FDEBUG_TXOVER, pio_sim_sm_get_fdebug(&pio, 0));
    for (unsigned i = 0; i < 4; i++) {
        pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true));
        TEST_ASSERT_EQUAL_UINT32(data[i], pio_sim_sm_get_osr(&pio, 0));
    }
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
}

static void test_unpaced_rx_completes_with_underflow(void)
{
    uint32_t dst = UINT32_MAX;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_read_increment(&c, false);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&dma, 0, &c, pio_dma_addr_mem(&dst),
                                                   pio_dma_addr_rxf(0, 0), 1, true));
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_UINT32(0, dst);
    TEST_ASSERT_EQUAL_UINT32(0, pio_dma_channel_get_trans_count(&dma, 0));
    TEST_ASSERT_EQUAL_UINT8(PIO_FDEBUG_RXUNDER, pio_sim_sm_get_fdebug(&pio, 0));
}

static void test_size8_and_bswap(void)
{
    load_echo_prog();
    static uint8_t in8[4] = {0xAAU, 0xBBU, 0xCCU, 0xDDU};
    static uint8_t out8[4] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(in8), 4, true);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(out8), pio_dma_addr_rxf(0, 0), 4, true);
    tick_all(100);
    TEST_ASSERT_EQUAL_HEX8(0xAAU, out8[0]);
    TEST_ASSERT_EQUAL_HEX8(0xDDU, out8[3]);

    /* 32-bit byte swap, mem-to-mem. */
    static uint32_t src = 0x11223344U;
    static uint32_t dst = 0;
    c = pio_dma_channel_get_default_config(2);
    channel_config_set_bswap(&c, true);
    channel_config_set_write_increment(&c, true);
    pio_dma_channel_configure(&dma, 2, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(&src), 1, true);
    (void)pio_dma_tick(&dma);
    TEST_ASSERT_EQUAL_HEX32(0x44332211U, dst);
}

static void test_address_update_modes(void)
{
    uint32_t src[] = {7, 8, 9};
    uint32_t dst[] = {0, 0, 0};
    pio_dma_addr_t read = pio_dma_addr_mem(src);
    pio_dma_addr_t write = pio_dma_addr_mem(dst);
    dma_channel_config c = pio_dma_channel_get_default_config(0);

    channel_config_set_read_address_update_type(&c, DMA_ADDRESS_UPDATE_NONE);
    channel_config_set_write_address_update_type(&c, DMA_ADDRESS_UPDATE_INCREMENT);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&dma, 0, &c, write, read, 3, true));
    tick_all(3);
    TEST_ASSERT_EACH_EQUAL_UINT32(7, dst, 3);

    channel_config_set_read_address_update_type(&c, DMA_ADDRESS_UPDATE_INCREMENT);
    channel_config_set_write_address_update_type(&c, DMA_ADDRESS_UPDATE_NONE);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&dma, 0, &c, write, read, 3, true));
    tick_all(3);
    TEST_ASSERT_EQUAL_UINT32(9, dst[0]);
    TEST_ASSERT_EACH_EQUAL_UINT32(7, &dst[1], 2);
}

static void test_ring_wraps_read_side(void)
{
    load_echo_prog();
    /* 2-word (8-byte) ring on the read side: buffer must be 8-aligned. */
    _Alignas(8) static uint32_t in[2] = {0x55U, 0x66U};
    static uint32_t out[4] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_ring(&c, false, 3); /* wrap read addr, 2^3 bytes = two words */
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(in), 4, true);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(out), pio_dma_addr_rxf(0, 0), 4, true);
    tick_all(120);
    const uint32_t expect[4] = {0x55U, 0x66U, 0x55U, 0x66U};
    for (uint8_t i = 0; i < 4U; i++) {
        TEST_ASSERT_EQUAL_HEX32(expect[i], out[i]);
    }
}

/* Write-side ring (mirror of the read-side test): four words wrap into a
 * two-word destination window, so the last two overwrite the first two. */
static void test_ring_wraps_write_side(void)
{
    load_echo_prog();
    static uint32_t in[4] = {0x11U, 0x22U, 0x33U, 0x44U};
    _Alignas(8) static uint32_t out[2] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(in), 4, true);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_ring(&c, true, 3); /* wrap WRITE addr, 2^3 bytes = two words */
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(out), pio_dma_addr_rxf(0, 0), 4, true);
    tick_all(120);
    /* Words 3 and 4 land back in slots 0 and 1. */
    TEST_ASSERT_EQUAL_HEX32(0x33U, out[0]);
    TEST_ASSERT_EQUAL_HEX32(0x44U, out[1]);
}

/* An RX-paced channel with no producer finds the RX FIFO empty and stalls,
 * transferring nothing (mirror of the TX-pacing test). */
static void test_rx_dreq_pacing_stalls_on_empty_fifo(void)
{
    static uint32_t out[8] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(out), pio_dma_addr_rxf(0, 0), 8, true);
    tick_all(20);
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(8U, pio_dma_channel_get_trans_count(&dma, 0)); /* nothing moved */
}

/* Config-error endpoints (read a TX FIFO, write an RX FIFO, or a NULL memory
 * pointer) are "never ready": the channel stays busy and moves no data rather
 * than faulting or moving garbage. */
static void test_config_error_endpoints_never_ready(void)
{
    static uint32_t buf[4] = {1, 2, 3, 4};
    /* Read from a TX FIFO (a write-only endpoint), unpaced. */
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_TREQ_FORCE);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(buf), pio_dma_addr_txf(0, 0), 4, true);
    /* Write to an RX FIFO (a read-only endpoint), unpaced. */
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_dreq(&c, PIO_DMA_TREQ_FORCE);
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_rxf(0, 0), pio_dma_addr_mem(buf), 4, true);
    /* NULL memory endpoint, unpaced. */
    c = pio_dma_channel_get_default_config(2);
    channel_config_set_dreq(&c, PIO_DMA_TREQ_FORCE);
    pio_dma_channel_configure(&dma, 2, &c, pio_dma_addr_mem(buf), pio_dma_addr_mem(NULL), 4, true);
    tick_all(20);
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 1));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 2));
    TEST_ASSERT_EQUAL_UINT32(4U, pio_dma_channel_get_trans_count(&dma, 0));
    TEST_ASSERT_EQUAL_UINT32(4U, pio_dma_channel_get_trans_count(&dma, 1));
    TEST_ASSERT_EQUAL_UINT32(4U, pio_dma_channel_get_trans_count(&dma, 2));
}

/* The transfer engine assembles each element in a 32-bit word. */
static void test_transfer_size_out_of_range_clamped(void)
{
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    /* Deliberately out-of-range size to exercise the clamp. */
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    channel_config_set_transfer_data_size(&c, (pio_dma_size_t)7);
    TEST_ASSERT_EQUAL_INT(DMA_SIZE_32, c.data_size);

    /* A mem-to-mem transfer with the (clamped) size must not overrun. */
    static uint32_t src = 0xDEADBEEFU;
    static uint32_t dst = 0;
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(&src), 1, true);
    (void)pio_dma_tick(&dma);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFU, dst);
}

/* A hand-built config bypasses the setter. The four guard bytes catch
 * a transfer wider than the register on builds without sanitizers. */
static void test_transfer_size_out_of_range_raw_config_clamped(void)
{
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    /* Deliberately out-of-range, set directly (not via the clamping setter). */
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    c.data_size = (pio_dma_size_t)3;

    static unsigned char src[8] = {0xEF, 0xBE, 0xAD, 0xDE, 0x11, 0x22, 0x33, 0x44};
    static unsigned char dst[8] = {0, 0, 0, 0, 0xA5, 0xA5, 0xA5, 0xA5};
    static const unsigned char want[8] = {0xEF, 0xBE, 0xAD, 0xDE, 0xA5, 0xA5, 0xA5, 0xA5};
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 1, true);
    (void)pio_dma_tick(&dma);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, dst, 8);
}

static void test_cross_pio_transfer_in_group(void)
{
    /* One channel moves words directly from PIO0 RX to PIO1 TX. */
    pio_sim_t p2;
    pio_sim_init(&p2);
    pio_sim_t *blocks[] = {&pio, &p2};
    pio_dma_init(&dma, blocks, 2);

    load_echo_prog(); /* pio echoes TX->RX */
    const uint16_t sink[] = {pio_sim_encode_pull(false, true),
                             pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    pio_sim_load(&p2, 0, sink, 2);
    pio_sm_config c2 = pio_get_default_sm_config();
    sm_config_set_wrap(&c2, 0, 1);
    pio_sim_sm_init(&p2, 0, 0, &c2);
    pio_sim_sm_set_enabled(&p2, 0, true);

    static uint32_t in[2] = {0xAB1U, 0xAB2U};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(in), 2, true);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_read_increment(&c, false);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_txf(1, 0), pio_dma_addr_rxf(0, 0), 2, true);
    for (int i = 0; i < 100; i++) {
        pio_sim_tick(&pio);
        pio_sim_tick(&p2);
        (void)pio_dma_tick(&dma);
    }
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 1));
    /* The sink SM pulled both words through PIO1's TX FIFO. */
    TEST_ASSERT_EQUAL_HEX32(0xAB2U, pio_sim_sm_get_osr(&p2, 0));
}

static pio_chip_t chip; /* file scope: too large for the test stack */

static void test_chip_dma_pauses_fifo_writes_until_the_original_block_returns(void)
{
    pio_chip_init(&chip);
    pio_sim_t *blocks[PIO_SIM_NUM_PIO];
    for (uint8_t i = 0; i < PIO_SIM_NUM_PIO; i++) {
        blocks[i] = pio_chip_pio(&chip, i);
    }
    uint32_t data[] = {17, 29};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&chip.dma, 0, &c, pio_dma_addr_txf(0, 0),
                                                   pio_dma_addr_mem(data), 2, true));
    pio_chip_tick(&chip);

    /* PIO1 becomes the first clocked block but keeps its DMA slot. */
    pio_sim_group_t moved;
    pio_sim_group_init(&moved, blocks, 1);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(1, 0));
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&chip.dma, 1, &c, pio_dma_addr_txf(1, 0),
                                                   pio_dma_addr_mem(data), 1, true));
    pio_chip_run(&chip, 3);
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(blocks[0], 0));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(blocks[1], 0));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&chip.dma, 0));
    TEST_ASSERT_EQUAL_UINT32(1, pio_dma_channel_get_trans_count(&chip.dma, 0));
    TEST_ASSERT_EQUAL_UINT32(2, pio_dma_get_intr(&chip.dma));

    pio_sim_group_init_shared(&chip.grp, blocks, PIO_SIM_NUM_PIO);
    pio_chip_tick(&chip);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&chip.dma, 0));
    TEST_ASSERT_EQUAL_UINT32(3, pio_dma_get_intr(&chip.dma));
    for (unsigned i = 0; i < 2; i++) {
        pio_sim_sm_exec(blocks[0], 0, pio_sim_encode_pull(false, true));
        TEST_ASSERT_EQUAL_UINT32(data[i], pio_sim_sm_get_osr(blocks[0], 0));
    }
}

static void test_chip_dma_ignores_detached_rx_and_pacing_requests(void)
{
    pio_chip_init(&chip);
    pio_sim_t *block = pio_chip_pio(&chip, 1);
    pio_sim_sm_exec(block, 0, pio_sim_encode_push(false, true));
    uint32_t src = 7, dst = UINT32_MAX;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&chip.dma, 0, &c, pio_dma_addr_mem(&dst),
                                                   pio_dma_addr_rxf(1, 0), 1, true));
    /* A PIO request can pace a transfer with no FIFO endpoint. */
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(1, 0));
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&chip.dma, 1, &c, pio_dma_addr_mem(&dst),
                                                   pio_dma_addr_mem(&src), 1, true));
    pio_sim_group_t moved;
    pio_sim_group_init_shared(&moved, &block, 1);
    TEST_ASSERT_FALSE(pio_dma_tick(&chip.dma));
    pio_sim_group_deinit(&moved);
    TEST_ASSERT_FALSE(pio_dma_tick(&chip.dma));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, dst);
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_rx_fifo_level(block, 0));
    TEST_ASSERT_EQUAL_UINT32(0, pio_dma_get_intr(&chip.dma));
    pio_dma_channel_abort_mask(&chip.dma, 3);
}

static void test_chip_dma_rejects_detached_slots_but_explicit_dma_stays_connected(void)
{
    pio_chip_init(&chip);
    pio_sim_t *block = pio_chip_pio(&chip, 1);
    pio_dma_init(&dma, &block, 1);
    pio_sim_group_deinit(&chip.grp);
    uint32_t src = 42, dst = 0;
    pio_dma_addr_t r = pio_dma_addr_mem(&src);
    pio_dma_addr_t w = pio_dma_addr_mem(&dst);
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    TEST_ASSERT_FALSE(
        pio_dma_channel_try_configure(&chip.dma, 0, &c, pio_dma_addr_txf(1, 0), r, 1, true));
    TEST_ASSERT_FALSE(
        pio_dma_channel_try_configure(&chip.dma, 0, &c, w, pio_dma_addr_rxf(1, 0), 1, true));
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(1, 0));
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&chip.dma, 0, &c, w, r, 1, true));
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&chip.dma, 0));

    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    TEST_ASSERT_TRUE(
        pio_dma_channel_try_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), r, 1, true));
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(block, 0));
}

static void test_chip_loopback_dma_pin_dma(void)
{
    /* Whole-chip path: DMA -> PIO0 TX -> pin 0 (via FUNCSEL) -> PIO1 input ->
     * PIO1 RX -> DMA, using pio_chip_tick for lockstep, plus a wall-clock
     * conversion from the default tree. */
    pio_chip_init(&chip);
    pio_sim_t *p0 = pio_chip_pio(&chip, 0);
    pio_sim_t *p1 = pio_chip_pio(&chip, 1);

    /* PIO0 SM0: pull a word, drive its LSB onto pin 0 (shift right = LSB first). */
    pio_sm_config c0 = pio_get_default_sm_config();
    sm_config_set_out_shift(&c0, true, false, 32);
    sm_config_set_out_pins(&c0, 0, 1);
    sm_config_set_wrap(&c0, 0, 2);
    const uint16_t src_prog[] = {pio_sim_encode_pull(false, true),
                                 pio_sim_encode_out(PIO_DST_PINS, 1),
                                 pio_sim_encode_jmp(PIO_COND_ALWAYS, 2)};
    pio_sim_load(p0, 0, src_prog, 3);
    pio_sim_sm_init(p0, 0, 0, &c0);
    pio_sim_sm_set_consecutive_pindirs(p0, 0, 0, 1, true);
    pio_sim_sm_set_enabled(p0, 0, true);
    pio_sim_gpio_set_function(p0, 0, PIO_GPIO_FUNC_PIO0); /* pad follows PIO0 */

    /* PIO1 SM0: wait for the rising pin, capture it, push once, park. */
    pio_sm_config c1 = pio_get_default_sm_config();
    sm_config_set_in_pins(&c1, 0);
    sm_config_set_wrap(&c1, 0, 3);
    const uint16_t cap_prog[] = {
        pio_sim_encode_wait(1, PIO_WAIT_PIN, 0), pio_sim_encode_in(PIO_SRC_PINS, 1),
        pio_sim_encode_push(false, true), pio_sim_encode_jmp(PIO_COND_ALWAYS, 3)};
    pio_sim_load(p1, 0, cap_prog, 4);
    pio_sim_sm_init(p1, 0, 0, &c1);
    pio_sim_sm_set_enabled(p1, 0, true);

    static uint32_t word_in = 0x1U;
    static uint32_t word_out = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&chip.dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(&word_in),
                              1, true);
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(1, 0));
    pio_dma_channel_configure(&chip.dma, 1, &c, pio_dma_addr_mem(&word_out), pio_dma_addr_rxf(1, 0),
                              1, true);

    pio_chip_run(&chip, 40);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&chip.dma, 1));
    TEST_ASSERT_EQUAL_HEX32(0x80000000U, word_out); /* default right shift */
    /* 40 chip ticks at the boot-default clk_sys have a defined duration. */
#if PIO_SIM_PIO_VERSION >= 1
    TEST_ASSERT_EQUAL_UINT64(267ULL, pio_chip_ticks_to_ns(&chip, 40)); /* 150 MHz */
#else
    TEST_ASSERT_EQUAL_UINT64(320ULL, pio_chip_ticks_to_ns(&chip, 40)); /* 125 MHz */
#endif
}

static void test_ring_size_out_of_range_no_ub(void)
{
    static uint32_t src[4] = {1, 2, 3, 4};
    static uint32_t dst[4] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_ring(&c, false, 64);
    TEST_ASSERT_EQUAL_UINT8(15U, c.ring_size);
    channel_config_set_write_increment(&c, true);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 2, true);
    (void)pio_dma_tick(&dma);
    TEST_ASSERT_EQUAL_HEX32(1U, dst[0]);
}

static void test_null_block_slot_no_crash(void)
{
    pio_sim_t p0;
    pio_sim_init(&p0);
    pio_sim_t *blocks[] = {&p0, NULL};
    pio_dma_t d;
    pio_dma_init(&d, blocks, 2);
    static uint32_t src[2] = {7, 8};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(1, 0)); /* endpoint on the NULL slot */
    pio_dma_channel_configure(&d, 0, &c, pio_dma_addr_txf(1, 0), pio_dma_addr_mem(src), 2, true);
    (void)pio_dma_tick(&d); /* must not crash; the channel never becomes ready */
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&d, 0));
}

static void test_checked_dma_rejects_invalid_endpoints_and_reconfiguration(void)
{
    uint32_t src = 42;
    uint32_t dst = 0;
    pio_dma_addr_t r = pio_dma_addr_mem(&src);
    pio_dma_addr_t w = pio_dma_addr_mem(&dst);
    pio_dma_addr_t bad = pio_dma_addr_rxf(UINT8_MAX, 0);
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, w, bad, 1, true));
    TEST_ASSERT_FALSE(
        pio_dma_channel_try_configure(&dma, 0, &c, pio_dma_addr_rxf(0, 0), r, 1, true));
    TEST_ASSERT_FALSE(
        pio_dma_channel_try_configure(&dma, 0, &c, w, pio_dma_addr_mem(NULL), 1, true));
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, UINT8_MAX, &c, w, r, 1, true));
    pio_dma_channel_configure(&dma, 0, &c, w, bad, 1, true);
    TEST_ASSERT_FALSE(pio_dma_tick(&dma));
    pio_dma_channel_abort(&dma, 0);
    channel_config_set_dreq(&c, 48);
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, w, r, 1, true));
    channel_config_set_dreq(&c, PIO_DMA_TREQ_FORCE);
    /* The checked API must reject an unrecognised mode on either address. */
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    const dma_address_update_type_t invalid = (dma_address_update_type_t)4;
    channel_config_set_read_address_update_type(&c, invalid);
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, w, r, 1, true));
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_address_update_type(&c, invalid);
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, w, r, 1, true));
    channel_config_set_write_increment(&c, false);
#if PIO_SIM_HAS_DMA_MODES
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, w, r, 0x20000001, true));
#endif
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&dma, 0, &c, w, r, 1, true));
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, r, w, 1, true));
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_UINT32(42, dst);
}

static void check_invalid_lane(pio_dma_addr_t write, pio_dma_addr_t read, pio_dma_size_t size)
{
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, size);
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, write, read, 1, true));
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));

    /* The unchecked API starts the channel, but the transfer stays pending. */
    pio_dma_channel_configure(&dma, 0, &c, write, read, 1, true);
    TEST_ASSERT_FALSE(pio_dma_tick(&dma));
    TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
    pio_dma_channel_abort(&dma, 0);
}

static void test_invalid_lanes_leave_fifos_untouched(void)
{
    uint32_t word = UINT32_MAX;
    pio_dma_addr_t mem = pio_dma_addr_mem(&word);
    check_invalid_lane(mem, pio_dma_addr_rxf_offset(0, 0, 4), DMA_SIZE_8);
    check_invalid_lane(mem, pio_dma_addr_rxf_offset(0, 0, 1), DMA_SIZE_16);
    check_invalid_lane(mem, pio_dma_addr_rxf_offset(0, 0, 2), DMA_SIZE_32);
    pio_dma_addr_t tx = pio_dma_addr_txf(0, 0);
    tx.byte_offset = 1;
    check_invalid_lane(tx, mem, DMA_SIZE_8);
    mem.byte_offset = 1;
    check_invalid_lane(pio_dma_addr_txf(0, 0), mem, DMA_SIZE_8);
    check_invalid_lane(mem, pio_dma_addr_rxf(0, 0), DMA_SIZE_8);
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(0, pio_sim_sm_get_fdebug(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, word);
}

static void test_rxf_lane_selects_shifted_data(void)
{
    uint32_t word = 0xAB452389U;
    uint8_t bytes[4] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_read_increment(&c, false);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    pio_dma_addr_t src = pio_dma_addr_rxf_offset(0, 0, 3);
    pio_dma_addr_t dst = pio_dma_addr_mem(bytes);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, word));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_pull(false, true));
    for (unsigned i = 0; i < 2; i++) {
        pio_sim_sm_exec(&pio, 0, pio_sim_encode_mov(PIO_MOV_DST_ISR, PIO_MOV_NONE, PIO_SRC_OSR));
        pio_sim_sm_exec(&pio, 0, pio_sim_encode_push(false, true));
    }
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&dma, 0, &c, dst, src, 1, true));
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_HEX8(0xABU, bytes[0]);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    TEST_ASSERT_FALSE(pio_dma_channel_try_configure(&dma, 0, &c, dst, src, 1, true));
    src = pio_dma_addr_rxf_offset(0, 0, 2);
    TEST_ASSERT_TRUE(pio_dma_channel_try_configure(&dma, 0, &c, dst, src, 1, true));
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_HEX8(0x45U, bytes[0]);
    TEST_ASSERT_EQUAL_HEX8(0xABU, bytes[1]);
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_rxf_lane_selects_shifted_data);
    RUN_TEST(test_invalid_lanes_leave_fifos_untouched);
    RUN_TEST(test_checked_dma_rejects_invalid_endpoints_and_reconfiguration);
    RUN_TEST(test_ring_size_out_of_range_no_ub);
    RUN_TEST(test_null_block_slot_no_crash);
    RUN_TEST(test_dreq_paced_echo_roundtrip);
    RUN_TEST(test_tx_dreq_pacing_respects_fifo_depth);
    RUN_TEST(test_unpaced_tx_drops_excess_word);
    RUN_TEST(test_unpaced_rx_completes_with_underflow);
    RUN_TEST(test_size8_and_bswap);
    RUN_TEST(test_address_update_modes);
    RUN_TEST(test_ring_wraps_read_side);
    RUN_TEST(test_ring_wraps_write_side);
    RUN_TEST(test_rx_dreq_pacing_stalls_on_empty_fifo);
    RUN_TEST(test_config_error_endpoints_never_ready);
    RUN_TEST(test_transfer_size_out_of_range_clamped);
    RUN_TEST(test_transfer_size_out_of_range_raw_config_clamped);
    RUN_TEST(test_cross_pio_transfer_in_group);
    RUN_TEST(test_chip_dma_pauses_fifo_writes_until_the_original_block_returns);
    RUN_TEST(test_chip_dma_ignores_detached_rx_and_pacing_requests);
    RUN_TEST(test_chip_dma_rejects_detached_slots_but_explicit_dma_stays_connected);
    RUN_TEST(test_chip_loopback_dma_pin_dma);
    return UNITY_END();
}
