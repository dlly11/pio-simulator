/* SPDX-License-Identifier: MIT */
#include "fixture.h"

/* Standard CRC check string, transferred one byte at a time. */
static void sniff_check_string(pio_dma_sniff_calc_t mode, uint32_t seed)
{
    uint8_t message[] = "123456789";
    uint8_t dst[sizeof(message) - 1U] = {0};
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_write_increment(&c, true);
    channel_config_set_sniff_enable(&c, true);
    pio_dma_sniffer_enable(&dma, 0, mode, false);
    pio_dma_sniffer_set_data_accumulator(&dma, seed);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(message),
                              sizeof(dst), true);
    tick_all(sizeof(dst));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(message, dst, sizeof(dst));
}

static void test_sniffer_crc32_check_value(void)
{
    sniff_check_string(PIO_DMA_SNIFF_CRC32R, UINT32_MAX);
    pio_dma_sniffer_set_output_reverse_enabled(&dma, true);
    pio_dma_sniffer_set_output_invert_enabled(&dma, true);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, pio_dma_sniffer_get_data_accumulator(&dma));
}

static void test_sniffer_crc16_ccitt_check_value(void)
{
    sniff_check_string(PIO_DMA_SNIFF_CRC16, UINT16_MAX);
    TEST_ASSERT_EQUAL_HEX32(0x29B1U, pio_dma_sniffer_get_data_accumulator(&dma));
}

/* CRC-32/MPEG-2 uses the raw MSB-first result. */
static void test_sniffer_crc32_msb_check_value(void)
{
    sniff_check_string(PIO_DMA_SNIFF_CRC32, UINT32_MAX);
    TEST_ASSERT_EQUAL_HEX32(0x0376E6E7U, pio_dma_sniffer_get_data_accumulator(&dma));
}

static void test_sniffer_crc16r_check_value(void)
{
    sniff_check_string(PIO_DMA_SNIFF_CRC16R, UINT16_MAX);
    TEST_ASSERT_EQUAL_HEX32(0x89F6U, pio_dma_sniffer_get_data_accumulator(&dma));
    /* OUT_REV reverses all 32 bits, placing the CRC-16/MCRF4XX result in the high half. */
    pio_dma_sniffer_set_output_reverse_enabled(&dma, true);
    TEST_ASSERT_EQUAL_HEX32(0x6F910000U, pio_dma_sniffer_get_data_accumulator(&dma));
}

/* 16-bit (halfword) byte swap: bswap on a DMA_SIZE_16 element swaps the two bytes
 * of the halfword (0x1234 -> 0x3412), a distinct path from the 32-bit swap in
 * test_size8_and_bswap. */
static void test_bswap_halfword(void)
{
    static uint16_t src = 0x1234U;
    static uint16_t dst = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_bswap(&c, true);
    channel_config_set_write_increment(&c, true);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(&src), 1, true);
    (void)pio_dma_tick(&dma);
    TEST_ASSERT_EQUAL_HEX16(0x3412U, dst);
}

/* BSWAP and SNIFF on the same channel: the sniffer taps the POST-byte-swap
 * stream (BSWAP is in the read datapath). CRC is byte-order-sensitive, so this
 * pins the tap point: for 0x11223344, CRC32R over the swapped bytes is
 * 0x880D622E, distinct from the pre-swap 0x21E2D292. */
static void test_bswap_then_sniff_taps_swapped_stream(void)
{
    static uint32_t src = 0x11223344U;
    static uint32_t dst = 0;
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_bswap(&c, true);
    channel_config_set_write_increment(&c, true);
    channel_config_set_sniff_enable(&c, true);
    pio_dma_sniffer_enable(&dma, 0, PIO_DMA_SNIFF_CRC32R, false);
    pio_dma_sniffer_set_data_accumulator(&dma, 0xFFFFFFFFU);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(&src), 1, true);
    (void)pio_dma_tick(&dma);
    TEST_ASSERT_EQUAL_HEX32(0x44332211U, dst); /* byte-swapped in the write */
    TEST_ASSERT_EQUAL_HEX32(0x7446B011U, pio_dma_sniffer_get_data_accumulator(&dma));
    pio_dma_sniffer_set_output_reverse_enabled(&dma, true);
    TEST_ASSERT_EQUAL_HEX32(0x880D622EU, pio_dma_sniffer_get_data_accumulator(&dma));

    /* A second swap cancels the first for the sniffer only. */
    pio_dma_sniffer_set_byte_swap_enabled(&dma, true);
    pio_dma_sniffer_set_data_accumulator(&dma, UINT32_MAX);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(&dst), pio_dma_addr_mem(&src), 1, true);
    TEST_ASSERT_TRUE(pio_dma_tick(&dma));
    TEST_ASSERT_EQUAL_HEX32(0x44332211U, dst);
    TEST_ASSERT_EQUAL_HEX32(0x21E2D292U, pio_dma_sniffer_get_data_accumulator(&dma));
    pio_dma_sniffer_disable(&dma);
    TEST_ASSERT_EQUAL_HEX32(0x494B4784U, pio_dma_sniffer_get_data_accumulator(&dma));
}

static void test_sniffer_sum_and_parity(void)
{
    static uint32_t src[3] = {1, 2, 3};
    static uint32_t dst[3];
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_write_increment(&c, true);
    channel_config_set_sniff_enable(&c, true);
    pio_dma_sniffer_enable(&dma, 0, PIO_DMA_SNIFF_SUM, false);
    pio_dma_sniffer_set_data_accumulator(&dma, 0);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 3, true);
    tick_all(5);
    TEST_ASSERT_EQUAL_HEX32(6U, pio_dma_sniffer_get_data_accumulator(&dma));

    pio_dma_sniffer_enable(&dma, 0, PIO_DMA_SNIFF_EVEN, false);
    pio_dma_sniffer_set_data_accumulator(&dma, 0);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), 3, true);
    tick_all(5);
    TEST_ASSERT_EQUAL_HEX32(0U, pio_dma_sniffer_get_data_accumulator(&dma));
    uint32_t odd = 0x80000003U;
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(&odd), 1, true);
    tick_all(1);
    TEST_ASSERT_EQUAL_HEX32(1U, pio_dma_sniffer_get_data_accumulator(&dma));
}

/* SUM/EVEN must honour the transfer width like the CRC modes. A FIFO source
 * always yields a full 32-bit word, so an 8-bit sniffed drain must fold only the
 * low byte: 4 * 0xFF = 0x3FC, not 4 * 0xFFFFFFFF truncated to 0xFFFFFFFC. */
static void test_sniffer_sum_masks_transfer_width(void)
{
    load_echo_prog();
    static uint32_t in[4] = {0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU};
    static uint8_t out[4] = {0};
    /* Feed full 32-bit words into TX; the echo SM moves each to RX intact. */
    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_TX(0, 0));
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_txf(0, 0), pio_dma_addr_mem(in), 4, true);
    /* Drain RX one byte per element with the SUM sniffer enabled. */
    c = pio_dma_channel_get_default_config(1);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_DREQ_PIO_RX(0, 0));
    pio_dma_channel_configure(&dma, 1, &c, pio_dma_addr_mem(out), pio_dma_addr_rxf(0, 0), 4, true);
    pio_dma_sniffer_enable(&dma, 1, PIO_DMA_SNIFF_SUM, true);
    pio_dma_sniffer_set_data_accumulator(&dma, 0);
    tick_all(100);
    TEST_ASSERT_EQUAL_HEX32(0x3FCU, pio_dma_sniffer_get_data_accumulator(&dma));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, out[0]); /* the low byte was the one transferred */
}

/* The sniffer output-reverse transform bit-reverses the accumulator on read,
 * mirroring the tested invert path. */
static void test_sniffer_output_reverse(void)
{
    pio_dma_sniffer_enable(&dma, 0, PIO_DMA_SNIFF_SUM, false);
    pio_dma_sniffer_set_data_accumulator(&dma, 0x00000001U);
    pio_dma_sniffer_set_output_reverse_enabled(&dma, true);
    TEST_ASSERT_EQUAL_HEX32(0x80000000U, pio_dma_sniffer_get_data_accumulator(&dma));
    pio_dma_sniffer_set_output_reverse_enabled(&dma, false); /* raw accumulator again */
    TEST_ASSERT_EQUAL_HEX32(0x00000001U, pio_dma_sniffer_get_data_accumulator(&dma));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sniffer_crc32_check_value);
    RUN_TEST(test_sniffer_crc16_ccitt_check_value);
    RUN_TEST(test_sniffer_crc32_msb_check_value);
    RUN_TEST(test_sniffer_crc16r_check_value);
    RUN_TEST(test_bswap_halfword);
    RUN_TEST(test_bswap_then_sniff_taps_swapped_stream);
    RUN_TEST(test_sniffer_sum_and_parity);
    RUN_TEST(test_sniffer_sum_masks_transfer_width);
    RUN_TEST(test_sniffer_output_reverse);
    return UNITY_END();
}
