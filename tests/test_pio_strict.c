/* SPDX-License-Identifier: MIT */
#include "pio.h"

#include <signal.h>
#include <stdlib.h>

static void rejected(int sig) { _Exit(sig == SIGABRT ? EXIT_SUCCESS : EXIT_FAILURE); }

int main(int argc, char **argv)
{
    if (argc != 2 || signal(SIGABRT, rejected) == SIG_ERR) {
        return EXIT_FAILURE;
    }
    pio_chip_t chip;
    pio_chip_init(&chip);
    pio_sim_t *pio = pio_chip_pio(&chip, 0);
    switch (argv[1][0]) {
    case 's':
        pio_sim_sm_exec(pio, PIO_SIM_NUM_SM, pio_sim_encode_nop());
        break;
    case 'p':
        pio_sim_set_pin(pio, PIO_SIM_NUM_PINS, true);
        break;
    case 'i':
        pio_sim_irq_clear(pio, PIO_SIM_NUM_IRQ);
        break;
    case 'f':
        pio_sim_set_irqn_source_enabled(pio, 0, 32U, true);
        break;
    case 'd':
        pio_dma_channel_abort(&chip.dma, PIO_SIM_DMA_NUM_CHANNELS);
        break;
    case 'a':
        pio_dma_irqn_acknowledge_channel(&chip.dma, PIO_SIM_DMA_NUM_IRQS, 0);
        break;
    case 'c':
        channel_config_set_chain_to(&chip.dma.ch[0].ctrl, PIO_SIM_DMA_NUM_CHANNELS);
        break;
    default:
        break;
    }
    return EXIT_FAILURE;
}
