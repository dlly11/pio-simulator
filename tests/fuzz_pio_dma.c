/* SPDX-License-Identifier: MIT */
/* Exercise up to two DMA channels with one shared sniffer and PIO block. */
#include "fuzz_input.h"
#include "pio_dma.h"
#include "pio_sim.h"

#define FUZZ_DMA_BUF 65536U
#define FUZZ_DMA_MAX_TC 1024U
#define FUZZ_DMA_TICKS 4096U

static const pio_dma_sniff_calc_t SNIFF_MODES[6] = {PIO_DMA_SNIFF_CRC32, PIO_DMA_SNIFF_CRC32R,
                                                    PIO_DMA_SNIFF_CRC16, PIO_DMA_SNIFF_CRC16R,
                                                    PIO_DMA_SNIFF_EVEN,  PIO_DMA_SNIFF_SUM};

/* Start in the middle. Up to 4096 double-word steps fit in either direction.
 * Align the arrays so even the largest ring stays within its backing array. */
_Static_assert(FUZZ_DMA_TICKS * 8U <= FUZZ_DMA_BUF / 2U, "DMA span exceeds buffer");
#define FUZZ_DMA_RING_MAX 12U /* window <= 4096 bytes */
_Alignas(1U << FUZZ_DMA_RING_MAX) static uint8_t g_rbuf[FUZZ_DMA_BUF];
_Alignas(1U << FUZZ_DMA_RING_MAX) static uint8_t g_wbuf[FUZZ_DMA_BUF];

/* Pick a DMA endpoint from a fuzzed selector: MEM (bounded buffer base), or a
 * PIO TX/RX FIFO on the one attached block. */
static pio_dma_addr_t pick_endpoint(uint8_t sel, uint8_t *membuf, uint8_t lane)
{
    switch (sel % 3U) {
    case 1:
        return pio_dma_addr_txf(0U, (uint8_t)((sel >> 2U) & 3U));
    case 2:
        return pio_dma_addr_rxf_offset(0U, (uint8_t)((sel >> 2U) & 3U), lane);
    case 0:
    default:
        return pio_dma_addr_mem(membuf + (FUZZ_DMA_BUF / 2U));
    }
}

/* Translate a fuzzed DREQ selector into a valid TREQ (force / timer / PIO). */
static uint8_t pick_dreq(uint8_t sel)
{
    switch (sel & 3U) {
    case 1:
        return PIO_DMA_TREQ_TIMER((sel >> 2U) & 3U);
    case 2:
        return PIO_DMA_DREQ_PIO_TX(0U, (uint8_t)((sel >> 2U) & 3U));
    case 3:
        return PIO_DMA_DREQ_PIO_RX(0U, (uint8_t)((sel >> 2U) & 3U));
    case 0:
    default:
        return PIO_DMA_TREQ_FORCE; /* unpaced: always ready */
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fdp_t f = {data, size, 0U};

    pio_sim_t sim;
    pio_sim_init(&sim);
    pio_sim_t *pios[1] = {&sim};

    pio_dma_t dma;
    pio_dma_init(&dma, pios, 1U);

    /* Configure 1..2 channels from the input. */
    uint8_t nch = (uint8_t)(1U + (rd8(&f) & 1U));
    bool sniff_any = false;
    uint8_t sniff_ch = 0U;
    for (uint8_t ch = 0; ch < nch; ch++) {
        dma_channel_config c = pio_dma_channel_get_default_config(ch);
        uint8_t szb = rd8(&f);
        channel_config_set_transfer_data_size(&c, (pio_dma_size_t)(szb % 3U)); /* mask enum */
        uint8_t flags = rd8(&f);
        channel_config_set_read_increment(&c, (flags & 0x01U) != 0U);
        channel_config_set_write_increment(&c, (flags & 0x02U) != 0U);
        channel_config_set_high_priority(&c, (flags & 0x40U) != 0U);
#if PIO_SIM_HAS_DMA_MODES
        if ((flags & 0x80U) != 0U) {
            channel_config_set_read_address_update_type(
                &c, (dma_address_update_type_t)((flags & 1U) + 2U));
            channel_config_set_write_address_update_type(
                &c, (dma_address_update_type_t)(((flags >> 1U) & 1U) + 2U));
        }
#endif
        channel_config_set_ring(&c, (flags & 0x04U) != 0U,
                                (uint8_t)(rd8(&f) % (FUZZ_DMA_RING_MAX + 1U)));
        channel_config_set_bswap(&c, (flags & 0x08U) != 0U);
        channel_config_set_sniff_enable(&c, (flags & 0x10U) != 0U);
        channel_config_set_chain_to(&c, rd8(&f)); /* clamped mod channel count */
        channel_config_set_dreq(&c, pick_dreq(rd8(&f)));
        if ((flags & 0x10U) != 0U) {
            sniff_any = true;
            sniff_ch = ch;
        }

        uint8_t kinds = rd8(&f);
        uint8_t lane = (uint8_t)((szb >> 2U) & 3U);
        pio_dma_addr_t rd = pick_endpoint((uint8_t)(kinds & 0x0FU), g_rbuf, lane);
        pio_dma_addr_t wr = pick_endpoint((uint8_t)(kinds >> 4U), g_wbuf, 0);
        uint32_t tc = 1U + (rd16(&f) % FUZZ_DMA_MAX_TC);
#if PIO_SIM_HAS_DMA_MODES
        if ((szb & 0x80U) != 0U) {
            tc = (szb & 0x40U) != 0U ? dma_encode_endless_transfer_count()
                                     : dma_encode_transfer_count_with_self_trigger(tc);
        }
#endif
        bool trigger = (flags & 0x20U) != 0U;
        if ((szb & 0x10U) != 0U) {
            (void)pio_dma_channel_try_configure(&dma, ch, &c, wr, rd, tc, trigger);
        } else {
            pio_dma_channel_configure(&dma, ch, &c, wr, rd, tc, trigger);
        }
    }

    if (sniff_any) {
        pio_dma_sniff_calc_t mode = SNIFF_MODES[rd8(&f) % 6U];
        pio_dma_sniffer_enable(&dma, sniff_ch, mode, (rd8(&f) & 1U) != 0U);
        pio_dma_sniffer_set_data_accumulator(&dma, rd32(&f));
        pio_dma_sniffer_set_byte_swap_enabled(&dma, (rd8(&f) & 1U) != 0U);
    }

    /* Interleave transfers with FIFO traffic, timer changes, starts and aborts. */
    uint32_t ticks = 0U;
    uint8_t nact = rd8(&f);
    for (uint8_t a = 0; a < nact; a++) {
        uint8_t ab = rd8(&f);
        uint8_t sm = (uint8_t)((ab >> 4U) & 3U);
        switch (ab & 0x07U) {
        case 0:
        case 1:
        case 2:
        case 3:
            if (ticks < FUZZ_DMA_TICKS) {
                (void)pio_dma_tick(&dma);
                ticks++;
            }
            break;
        case 4:
            (void)pio_sim_sm_put(&sim, sm, rd32(&f));
            if ((ab & 0x80U) != 0U) {
                pio_sim_sm_exec(&sim, sm, pio_sim_encode_pull(false, false));
                pio_sim_sm_exec(&sim, sm,
                                pio_sim_encode_mov(PIO_MOV_DST_ISR, PIO_MOV_NONE, PIO_SRC_OSR));
                pio_sim_sm_exec(&sim, sm, pio_sim_encode_push(false, false));
            }
            break;
        case 5: {
            uint32_t w;
            if ((ab & 0x80U) != 0U) {
                pio_sim_sm_exec(&sim, sm, pio_sim_encode_pull(false, false));
            } else {
                (void)pio_sim_sm_get(&sim, sm, &w);
            }
            break;
        }
        case 6: {
            uint16_t num = rd16(&f);
            pio_dma_timer_set_fraction(&dma, (uint8_t)((ab >> 4U) & 3U), num, rd16(&f));
            break;
        }
        case 7:
        default:
            if ((ab & 0x80U) != 0U) {
                pio_dma_start_channel_mask(&dma, rd32(&f));
            } else {
                pio_dma_channel_abort(&dma, (uint8_t)((ab >> 4U) & 7U));
            }
            break;
        }
    }
    /* Drain any remaining scheduled work, still under the tick cap. */
    while ((ticks < FUZZ_DMA_TICKS) && pio_dma_tick(&dma)) {
        ticks++;
    }

    return 0;
}
