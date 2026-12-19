/* SPDX-License-Identifier: MIT */
#include "trace.h"

#include <string.h>

enum { RING_BYTES = 64 };

static pio_chip_t chip;
static _Alignas(RING_BYTES) unsigned char source[PIO_SIM_DMA_NUM_CHANNELS][RING_BYTES];
static _Alignas(RING_BYTES) unsigned char destination[PIO_SIM_DMA_NUM_CHANNELS][RING_BYTES];
static unsigned callbacks, accepted;
static uint8_t last_channel;

static void completed(pio_dma_t *dma, uint8_t ch, void *context)
{
    (void)context;
    last_channel = ch;
    callbacks++;
    OBSERVE("callback", ch, dma->intr, dma->completed, dma->ch[ch].busy, dma->ch[ch].trans_count);
}

static void prepare(void)
{
    callbacks = accepted = last_channel = 0;
    memset(destination, 0, sizeof(destination));
    pio_chip_init(&chip);
    const uint16_t program[] = {pio_sim_encode_pull(false, true),
                                pio_sim_encode_mov(PIO_MOV_DST_ISR, PIO_MOV_NONE, PIO_SRC_OSR),
                                pio_sim_encode_push(false, true)};
    for (uint8_t block = 0; block < PIO_SIM_NUM_PIO; block++) {
        pio_sim_t *pio = &chip.blocks[block];
        pio_sim_load(pio, 0, program, 3);
        pio_sm_config config = pio_get_default_sm_config();
        sm_config_set_wrap(&config, 0, 2);
        for (uint8_t sm = 0; sm < PIO_SIM_NUM_SM; sm++) {
            uint16_t div = (uint16_t)(1U + choose(4));
            sm_config_set_clkdiv_int_frac(&config, div, choose(256));
            pio_sim_sm_init(pio, sm, choose(3), &config);
            pio_sim_sm_set_enabled(pio, sm, true);
            for (unsigned k = choose(5); k > 0; k--) {
                if (!pio_sim_sm_put(pio, sm, next_word())) {
                    exit(EXIT_FAILURE);
                }
            }
        }
    }
    for (unsigned ch = 0; ch < PIO_SIM_DMA_NUM_CHANNELS; ch++) {
        for (unsigned i = 0; i < RING_BYTES; i++) {
            source[ch][i] = choose(256);
        }
    }
}

static void configure(uint8_t ch)
{
    dma_channel_config c = pio_dma_channel_get_default_config(ch);
    c.data_size = (pio_dma_size_t)choose(3);
    c.high_priority = choose(2) != 0U;
    c.sniff_en = choose(2) != 0U;
    c.bswap = choose(2) != 0U;
    c.irq_quiet = choose(2) != 0U;
    c.ring_size = (uint8_t)(2U + choose(5));
    c.ring_sel = choose(2) != 0U;
    c.chain_to = choose(3) ? ch : choose(PIO_SIM_DMA_NUM_CHANNELS);
    /* Only the ring endpoint moves, including during endless transfers. */
    dma_address_update_type_t mode =
        (dma_address_update_type_t)choose(PIO_SIM_HAS_DMA_MODES ? 4 : 2);
    c.read_update = c.ring_sel ? DMA_ADDRESS_UPDATE_NONE : mode;
    c.write_update = c.ring_sel ? mode : DMA_ADDRESS_UPDATE_NONE;
    uint8_t from = choose(PIO_SIM_NUM_PIO);
    uint8_t to = choose(PIO_SIM_NUM_PIO);
    uint8_t rx = choose(PIO_SIM_NUM_SM);
    uint8_t tx = choose(PIO_SIM_NUM_SM);
    uint8_t lane = (uint8_t)(choose(4U >> c.data_size) << c.data_size);
    pio_dma_addr_t src =
        choose(2) ? pio_dma_addr_mem(source[ch]) : pio_dma_addr_rxf_offset(from, rx, lane);
    pio_dma_addr_t dst = choose(2) ? pio_dma_addr_mem(destination[ch]) : pio_dma_addr_txf(to, tx);
    switch (choose(5)) {
    case 0:
        c.treq_sel = PIO_DMA_DREQ_PIO_RX(from, rx);
        break;
    case 1:
        c.treq_sel = PIO_DMA_DREQ_PIO_TX(to, tx);
        break;
    case 2:
        c.treq_sel = PIO_DMA_TREQ_TIMER(choose(PIO_SIM_DMA_NUM_TIMERS));
        break;
    default:
        break;
    }
    uint32_t count = choose(10);
#if PIO_SIM_HAS_DMA_MODES
    if (choose(9) == 0U) {
        count = dma_encode_endless_transfer_count();
    } else if (choose(7) == 0U) {
        count = dma_encode_transfer_count_with_self_trigger(count);
    }
#endif
    /* Include rejected configurations, without supplying unsafe memory ranges. */
    if (choose(17) == 0U) {
        c.ring_size = 22;
        c.read_update = c.write_update = DMA_ADDRESS_UPDATE_NONE;
    }
    if (choose(18) == 0U) {
        src.sm = PIO_SIM_NUM_SM;
    }
    if (choose(19) == 0U) {
        dst.byte_offset = 1;
    }
    if (choose(20) == 0U) {
        c.treq_sel = 52;
    }
    pio_dma_channel_set_callback(&chip.dma, ch, completed, NULL);
    bool ok = pio_dma_channel_try_configure(&chip.dma, ch, &c, dst, src, count, choose(5) != 0U);
    OBSERVE("configuration", ch, ok);
    accepted += ok;
}

static void perturb(void)
{
    static const pio_dma_sniff_calc_t modes[] = {
        PIO_DMA_SNIFF_CRC32,  PIO_DMA_SNIFF_CRC32R, PIO_DMA_SNIFF_CRC16,
        PIO_DMA_SNIFF_CRC16R, PIO_DMA_SNIFF_EVEN,   PIO_DMA_SNIFF_SUM,
    };
    pio_dma_t *dma = &chip.dma;
    uint8_t ch = choose(PIO_SIM_DMA_NUM_CHANNELS);
    uint8_t irq = choose(PIO_SIM_DMA_NUM_IRQS);
    uint32_t value = next_word();
    bool enable = (value & 1U) != 0U;
    switch (choose(18)) {
    case 0:
        pio_dma_irqn_force_channel(dma, irq, ch, enable);
        break;
    case 1:
        pio_dma_irqn_acknowledge_channel(dma, irq, ch);
        break;
    case 2:
        pio_dma_channel_set_enabled(dma, ch, enable);
        break;
    case 3:
        pio_dma_start_channel_mask(dma, value);
        break;
    case 4:
        pio_dma_channel_abort_mask(dma, 1U << ch);
        break;
    case 5:
        pio_dma_sniffer_enable(dma, ch, modes[choose(6)], enable);
        break;
    case 6:
        pio_dma_timer_set_fraction(dma, ch % PIO_SIM_DMA_NUM_TIMERS, (uint16_t)(value % 9U), 10);
        break;
    case 7:
        pio_dma_irqn_set_channel_mask_enabled(dma, irq, value, (ch & 1U) != 0U);
        break;
    case 8:
    case 9:
    case 10:
    case 11:
        configure(ch);
        break;
    default:
        break;
    }
}

static uintptr_t offset(const pio_dma_addr_t *addr, const unsigned char *base)
{
    return addr->mem == NULL ? 0U : (uintptr_t)addr->mem - (uintptr_t)base;
}

void compare_dma(void)
{
    for (unsigned run = 1; run <= 4096; run++) {
        seed = run * 1234567U;
        prepare();
        for (unsigned tick = 0; tick < 256; tick++) {
            checkpoint("DMA", run, tick);
            if (tick == 0U) {
                for (uint8_t ch = 0; ch < PIO_SIM_DMA_NUM_CHANNELS; ch++) {
                    configure(ch);
                }
            }
            perturb();
            pio_sim_group_tick(&chip.grp);
            bool moved = pio_dma_tick(&chip.dma);
            OBSERVE("transfer", moved, accepted, callbacks, last_channel);
            observe_chip(&chip);
            for (uint8_t ch = 0; ch < PIO_SIM_DMA_NUM_CHANNELS; ch++) {
                const pio_dma_channel_t *channel = &chip.dma.ch[ch];
                OBSERVE("cursor", ch, offset(&channel->read_addr, source[ch]),
                        offset(&channel->write_addr, destination[ch]));
                uint64_t words[RING_BYTES / sizeof(uint64_t)];
                memcpy(words, destination[ch], sizeof(words));
                observe("destination", words, sizeof(words) / sizeof(words[0]));
            }
        }
    }
}
