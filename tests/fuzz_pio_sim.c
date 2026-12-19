/* SPDX-License-Identifier: MIT */
/* Run raw instructions and host actions on two machines sharing a block. */
#include "fuzz_input.h"
#include "pio_gpio.h"
#include "pio_profile.h"
#include "pio_sim.h"

#include <stdlib.h>

#if PIO_SIM_HAS_IRQ_STATUS && PIO_SIM_HAS_IRQ_PREVNEXT
#define FUZZ_STATUS_SEL_COUNT 5U
#else
#define FUZZ_STATUS_SEL_COUNT 3U
#endif

#define FUZZ_ACTIONS_MAX 64U

static void configure_sm(fdp_t *f, pio_sim_t *pio, uint8_t sm)
{
    pio_sm_config c = pio_get_default_sm_config();

    uint8_t out = rd8(f);
    sm_config_set_out_pins(&c, (uint8_t)(out >> 4U), (uint8_t)(out & 0x0FU));
    uint8_t set = rd8(f);
    sm_config_set_set_pins(&c, (uint8_t)(set >> 4U), (uint8_t)(set & 0x0FU));
    sm_config_set_in_pins(&c, rd8(f));

    uint8_t ss = rd8(f);
    sm_config_set_sideset(&c, (uint8_t)(ss & 0x07U), (ss & 0x08U) != 0U, (ss & 0x10U) != 0U);
    sm_config_set_sideset_pins(&c, rd8(f));
    sm_config_set_jmp_pin(&c, rd8(f));

    uint8_t sh = rd8(f);
    sm_config_set_out_shift(&c, (sh & 0x01U) != 0U, (sh & 0x02U) != 0U, rd8(f));
    sm_config_set_in_shift(&c, (sh & 0x04U) != 0U, (sh & 0x08U) != 0U, rd8(f));

    uint8_t bottom = rd8(f);
    sm_config_set_wrap(&c, bottom, rd8(f));

    sm_config_set_fifo_join(&c, (pio_fifo_join_t)(rd8(f) % 6U));
    uint8_t st = rd8(f);
    sm_config_set_mov_status(&c, (pio_status_sel_t)(st % FUZZ_STATUS_SEL_COUNT),
                             (uint8_t)(st >> 4U));

    uint8_t osp = rd8(f);
    sm_config_set_out_special(&c, (osp & 0x01U) != 0U, (osp & 0x02U) != 0U,
                              (uint8_t)((osp >> 2U) & 0x1FU));

    uint8_t div = rd8(f);
    sm_config_set_clkdiv_int_frac(&c, (uint16_t)(1U + (div & 3U)), (uint8_t)(div & 0xfcU));

    pio_sim_sm_init(pio, sm, (uint8_t)(rd8(f) % PIO_SIM_INSN_COUNT), &c);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fdp_t f = {data, size, 0U};

    pio_sim_t pio;
    pio_sim_init(&pio);

    configure_sm(&f, &pio, 0U);
    configure_sm(&f, &pio, 1U);

    uint16_t prog[PIO_SIM_INSN_COUNT] = {0};
    uint8_t nwords = (uint8_t)(rd8(&f) % (PIO_SIM_INSN_COUNT + 1U));
    for (uint8_t i = 0; i < nwords; i++) {
        prog[i] = rd16(&f);
    }
    pio_sim_load(&pio, (uint8_t)(rd8(&f) % PIO_SIM_INSN_COUNT), prog, nwords);

    pio_sim_sm_set_enabled(&pio, 0U, true);
    pio_sim_sm_set_enabled(&pio, 1U, true);

    uint32_t nactions = rd8(&f);
    if (nactions > FUZZ_ACTIONS_MAX) {
        nactions = FUZZ_ACTIONS_MAX;
    }
    for (uint32_t a = 0; a < nactions; a++) {
        uint8_t ab = rd8(&f);
        uint8_t sm = (uint8_t)((ab >> 4U) & 1U);
        uint8_t line = (uint8_t)((ab >> 7U) & 1U);
        bool flag = (ab & 0x40U) != 0U;
        switch (ab & 0x0FU) {
        case 0: {
            pio_profile_t profile;
            (void)pio_profile_init(&profile, sm);
            for (unsigned i = 0; i < 1U + ((ab >> 5U) & 7U); i++) {
                pio_block_tick_t tick;
                if (!pio_sim_tick_capture(&pio, &tick) || !pio_profile_add(&profile, &tick)) {
                    abort();
                }
            }
            break;
        }
        case 1:
        case 2:
            pio_sim_run(&pio, 1U + ((ab >> 5U) & 7U));
            break;
        case 3:
            (void)pio_sim_sm_put(&pio, sm, rd32(&f));
            break;
        case 4: {
            uint32_t word = 0U;
            (void)pio_sim_sm_get(&pio, sm, &word);
            (void)word;
            break;
        }
        case 5: {
            uint8_t pin = rd8(&f);
            if (flag) {
                (void)pio_sim_gpio_init(&pio, pin);
            }
            pio_sim_set_pin(&pio, pin, (ab & 0x80U) != 0U);
            break;
        }
        case 6:
            pio_sim_release_pin(&pio, rd8(&f));
            break;
        case 7:
        case 8:
            pio_sim_sm_exec(&pio, sm, rd16(&f)); /* arbitrary 16-bit opcode */
            break;
        case 9:
            pio_sim_sm_set_enabled(&pio, sm, (ab & 0x80U) != 0U);
            break;
        case 10:
            pio_sim_sm_set_pc(&pio, sm, rd8(&f));
            break;
        case 11:
#if PIO_SIM_HAS_GPIO_BASE
            pio_sim_set_gpio_base(&pio, rd8(&f));
#else
            (void)rd8(&f);
#endif
            break;
        case 12:
            if ((ab & 0x20U) != 0U) {
                pio_sim_set_irqn_source_enabled(&pio, line, rd8(&f), flag);
            } else {
                pio_sim_set_irqn_source_mask_enabled(&pio, line, rd32(&f), flag);
            }
            break;
        case 13:
            pio_sim_set_intf(&pio, line, rd32(&f), flag);
            break;
        case 14: {
            uint8_t index = rd8(&f);
            uint32_t value = rd32(&f);
#if PIO_SIM_HAS_RXFIFO_MOV
            if (flag) {
                (void)pio_sim_sm_rxfifo_try_put(&pio, sm, index, value);
                break;
            }
#endif
            pio_sim_set_input_sync_bypass(&pio, (uint64_t)value << (index & 31U));
            break;
        }
        case 15:
        default:
            if ((ab & 0x80U) != 0U) {
                pio_sim_sm_restart(&pio, sm);
            } else {
                pio_sim_sm_clear_fifos(&pio, sm);
            }
            break;
        }
    }

    for (uint8_t i = 0; i < 2; i++) {
        const pio_sm_t *sm = &pio.sm[i];
        if (sm->pc >= PIO_SIM_INSN_COUNT || sm->tx.count > sm->tx.cap ||
            sm->rx.count > sm->rx.cap || sm->osr_count > 32U || sm->isr_count > 32U) {
            abort();
        }
    }
    return 0;
}
