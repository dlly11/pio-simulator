/* SPDX-License-Identifier: MIT */
#include "trace.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

uint32_t seed;
static bool recording;
static const char *suite;
static unsigned scenario, step;
static unsigned long checkpoints;

void checkpoint(const char *name, unsigned index, unsigned tick)
{
    suite = name;
    scenario = index;
    step = tick;
    checkpoints++;
}

void observe(const char *name, const uint64_t *fields, size_t count)
{
    if (recording) {
        if (fwrite(fields, sizeof(*fields), count, stdout) != count) {
            exit(EXIT_FAILURE);
        }
        return;
    }
    uint64_t expected[64];
    if (count > sizeof(expected) / sizeof(expected[0]) ||
        fread(expected, sizeof(*expected), count, stdin) != count) {
        fprintf(stderr, "Incomplete reference at %s case %u step %u\n", suite, scenario, step);
        exit(EXIT_FAILURE);
    }
    if (memcmp(expected, fields, count * sizeof(*fields)) != 0) {
        for (size_t i = 0; i < count; i++) {
            if (expected[i] != fields[i]) {
                fprintf(
                    stderr,
                    "PIO v%d %s case %u step %u %s[%zu] expected %#" PRIx64 " got %#" PRIx64 "\n",
                    PIO_SIM_PIO_VERSION, suite, scenario, step, name, i, expected[i], fields[i]);
            }
        }
        exit(EXIT_FAILURE);
    }
}

static void observe_fifo(const char *name, const pio_fifo_t *fifo)
{
    OBSERVE(name, fifo->head, fifo->tail, fifo->count, fifo->cap, fifo->buf[0], fifo->buf[1],
            fifo->buf[2], fifo->buf[3], fifo->buf[4], fifo->buf[5], fifo->buf[6], fifo->buf[7]);
}

void observe_block(const pio_sim_t *pio, uint8_t first, uint8_t count)
{
    OBSERVE("block", pio->cycle, pio->unwritten_fetches, pio->irq, pio->irq_set, pio->irq_clear,
            pio->pin_levels, pio->pin_dirs, pio->level_writes, pio->dir_writes, pio->inputs,
            pio->in_sync[0], pio->in_sync[1], pio->event_count, pio->pads->pin_levels,
            pio->pads->pin_dirs);
    for (uint8_t i = first; i < first + count; i++) {
        const pio_sm_t *sm = &pio->sm[i];
        OBSERVE("SM", i, sm->enabled, sm->pc, sm->x, sm->y, sm->isr, sm->osr, sm->isr_count,
                sm->osr_count, sm->delay, sm->step, sm->stall_reason, sm->stalled, sm->forced,
                sm->last_pc, sm->last_insn, sm->exec_pending, sm->exec_insn, sm->fdebug,
                sm->out_pin_val, sm->out_pin_oe, sm->wrote_this_cycle, sm->dir_driven,
                sm->sticky_mask, sm->sticky_value, sm->sticky_dirs, sm->clk_accum);
        observe_fifo("TX", &sm->tx);
        observe_fifo("RX", &sm->rx);
    }
}

void observe_chip(const pio_chip_t *chip)
{
    for (uint8_t i = 0; i < PIO_SIM_NUM_PIO; i++) {
        observe_block(&chip->blocks[i], 0, PIO_SIM_NUM_SM);
    }
    const pio_dma_t *dma = &chip->dma;
    OBSERVE("controller", dma->intr, dma->completed, dma->high_next, dma->rr_next, dma->sniff.en,
            dma->sniff.chan, dma->sniff.calc, dma->sniff.data, pio_dma_get_intr(dma));
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_IRQS; i++) {
        OBSERVE("IRQ", i, dma->inte[i], dma->intf[i], pio_dma_get_ints(dma, i));
    }
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_TIMERS; i++) {
        const pio_dma_timer_t *timer = &dma->timer[i];
        OBSERVE("timer", i, timer->num, timer->den, timer->accum, timer->credit);
    }
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_CHANNELS; i++) {
        const pio_dma_channel_t *ch = &dma->ch[i];
        OBSERVE("channel", i, ch->busy, ch->en, ch->trans_count, ch->count_mode,
                ch->trans_count_reload, ch->read_addr.kind, ch->write_addr.kind, ch->ctrl.treq_sel,
                ch->ctrl.chain_to, ch->ctrl.high_priority, ch->ctrl.data_size, ch->ctrl.sniff_en);
    }
}

static void run(const char *name, void (*test)(void))
{
    checkpoints = 0;
    test();
    if (!recording) {
        printf("PIO v%d matched %lu %s\n", PIO_SIM_PIO_VERSION, checkpoints, name);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "record") != 0 && strcmp(argv[1], "check") != 0)) {
        return EXIT_FAILURE;
    }
    recording = strcmp(argv[1], "record") == 0;
    run("execution states", compare_execution);
    run("DMA ticks", compare_dma);
    run("breakpoint runs", compare_breakpoints);
    if (recording) {
        return fflush(stdout) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (fgetc(stdin) != EOF || ferror(stdin)) {
        fprintf(stderr, "Unexpected data after final checkpoint\n");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
