/* SPDX-License-Identifier: MIT */
#include "pio_dma_internal.h"
#include "pio_sim_internal.h"

void pio_dma_sniffer_enable(pio_dma_t *d, uint8_t ch, pio_dma_sniff_calc_t mode,
                            bool force_channel_enable)
{
    d->sniff.en = true;
    d->sniff.chan = pio_checked_index(ch, PIO_SIM_DMA_NUM_CHANNELS);
    d->sniff.calc = (uint8_t)mode;
    if (force_channel_enable) {
        d->ch[pio_checked_index(ch, PIO_SIM_DMA_NUM_CHANNELS)].ctrl.sniff_en = true;
    }
}

void pio_dma_sniffer_disable(pio_dma_t *d)
{
    d->sniff.en = false;
    d->sniff.chan = 0;
    d->sniff.calc = 0;
    d->sniff.bswap = false;
    d->sniff.out_inv = false;
    d->sniff.out_rev = false;
}

void pio_dma_sniffer_set_byte_swap_enabled(pio_dma_t *d, bool swap) { d->sniff.bswap = swap; }

void pio_dma_sniffer_set_output_invert_enabled(pio_dma_t *d, bool invert)
{
    d->sniff.out_inv = invert;
}

void pio_dma_sniffer_set_output_reverse_enabled(pio_dma_t *d, bool reverse)
{
    d->sniff.out_rev = reverse;
}

void pio_dma_sniffer_set_data_accumulator(pio_dma_t *d, uint32_t seed_value)
{
    d->sniff.data = seed_value;
}

uint32_t pio_dma_sniffer_get_data_accumulator(const pio_dma_t *d)
{
    uint32_t v = d->sniff.data;
    if (d->sniff.out_rev) {
        v = pio_reverse32(v);
    }
    if (d->sniff.out_inv) {
        v = ~v;
    }
    return v;
}

static uint32_t crc_update_msb(uint32_t crc, uint8_t byte, uint32_t poly, uint8_t width)
{
    uint32_t top = (uint32_t)1U << (width - 1U);
    crc ^= (uint32_t)byte << (width - 8U);
    for (uint8_t b = 0; b < 8U; b++) {
        crc = ((crc & top) != 0U) ? ((crc << 1U) ^ poly) : (crc << 1U);
    }
    return (width == 32U) ? crc : (crc & (((uint32_t)1U << width) - 1U));
}

static uint32_t parity(uint32_t value)
{
    value ^= value >> 16U;
    value ^= value >> 8U;
    value ^= value >> 4U;
    value ^= value >> 2U;
    return (value ^ (value >> 1U)) & 1U;
}

void pio_dma_sniff(pio_dma_t *d, uint32_t value, uint8_t bytes)
{
    if (bytes < 4U) {
        value &= (1U << (8U * bytes)) - 1U;
    }
    if (d->sniff.calc == PIO_DMA_SNIFF_EVEN) {
        d->sniff.data = (d->sniff.data ^ parity(value)) & 1U;
        return;
    }
    if (d->sniff.calc == PIO_DMA_SNIFF_SUM) {
        d->sniff.data += value;
        return;
    }

    /* CRC32R and CRC16R reverse each input byte. OUT_REV independently
     * reverses the result on read, leaving the accumulator intact. */
    bool wide = d->sniff.calc == PIO_DMA_SNIFF_CRC32 || d->sniff.calc == PIO_DMA_SNIFF_CRC32R;
    bool reverse = d->sniff.calc == PIO_DMA_SNIFF_CRC32R || d->sniff.calc == PIO_DMA_SNIFF_CRC16R;
    for (uint8_t i = 0; i < bytes; i++) {
        uint8_t byte = (uint8_t)(value >> (8U * i));
        if (reverse) {
            byte = (uint8_t)(pio_reverse32(byte) >> 24U);
        }
        d->sniff.data =
            crc_update_msb(d->sniff.data, byte, wide ? 0x04C11DB7U : 0x1021U, wide ? 32U : 16U);
    }
}
