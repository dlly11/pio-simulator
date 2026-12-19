/* SPDX-License-Identifier: MIT */
#include "cli_debug.h"

#include <inttypes.h>
#include <string.h>

static const char *origin_name(pio_origin_t origin)
{
    switch (origin) {
    case PIO_ORIGIN_FETCH:
        return "fetch";
    case PIO_ORIGIN_EXEC:
        return "EXEC";
    case PIO_ORIGIN_HOST:
        return "host";
    case PIO_ORIGIN_NONE:
        return "none";
    }
    return "unknown";
}

void cli_source_location(const cli_sim_t *sim, uint8_t pc)
{
    uint32_t line;
    if (pio_source_line(&sim->view, pc, &line)) {
        (void)printf("  %s:%" PRIu32, sim->options.source, line);
        for (uint8_t i = 0; i < sim->map.label_count; i++) {
            const pio_source_label_t *label = &sim->map.labels[i];
            if (sim->view.offset + label->index == pc) {
                (void)printf("  %s", label->name);
            }
        }
    } else if (!sim->pio.insn_used[pc]) {
        (void)fputs("  [unwritten]", stdout);
    }
}

static void instruction(const cli_sim_t *sim, uint8_t pc, uint16_t word, pio_origin_t origin)
{
    char text[64];
    (void)printf("PC %2u  0x%04X  ", pc, word);
    if (pio_sim_sm_disassemble(&sim->pio, sim->options.sm, word, text, sizeof text)) {
        (void)printf("%-28s", text);
    }
    if (origin == PIO_ORIGIN_FETCH) {
        cli_source_location(sim, pc);
    } else {
        (void)printf("  [%s]", origin_name(origin));
    }
    (void)putchar('\n');
}

void cli_location(const cli_sim_t *sim, const pio_block_tick_t *tick)
{
    uint8_t sm = sim->options.sm;
    const pio_sm_t *machine = &sim->pio.sm[sm];
    const pio_sm_action_t *last = &tick->action[sm];
    (void)printf("clock=%" PRIu64 " SM%u pc=%u enabled=%d delay=%u\n", sim->pio.cycle, sm,
                 machine->pc, machine->enabled, machine->delay);
    if (last->origin != PIO_ORIGIN_NONE) {
        (void)printf("  %-6s  ", last->step == PIO_STEP_STALL ? "stall" : "commit");
        instruction(sim, last->pc, last->word, last->origin);
    } else if (sim->pio.cycle != 0U) {
        const char *action = last->step == PIO_STEP_DELAY ? "instruction delay"
                             : last->enabled              ? "waiting for clock divider"
                                                          : "disabled";
        (void)printf("  last    %s\n", action);
    }
    pio_origin_t next = PIO_ORIGIN_FETCH;
    if (machine->exec_pending) {
        next = machine->forced ? PIO_ORIGIN_HOST : PIO_ORIGIN_EXEC;
    }
    (void)fputs("  next    ", stdout);
    instruction(sim, machine->pc, pio_sim_sm_get_instruction(&sim->pio, sm), next);
    char stall[160];
    if (pio_sim_describe_stall(&sim->pio, sm, stall, sizeof stall)) {
        (void)puts(stall);
    }
}

void cli_registers(const cli_sim_t *sim)
{
    uint8_t sm = sim->options.sm;
    const pio_sm_t *m = &sim->pio.sm[sm];
    (void)printf("SM%u PC=%u X=0x%08" PRIX32 " Y=0x%08" PRIX32 " ISR=0x%08" PRIX32
                 " OSR=0x%08" PRIX32 "\n",
                 sm, m->pc, m->x, m->y, m->isr, m->osr);
    (void)printf("in_count=%u out_count=%u delay=%u enabled=%d IRQ=0x%02X FDEBUG=0x%02X\n",
                 m->isr_count, m->osr_count, m->delay, m->enabled, sim->pio.irq, m->fdebug);
    (void)printf("wrap=%u..%u divider=%u+%u/256 phase=%" PRIu32 "/256\n", m->config.wrap_bottom,
                 m->config.wrap_top, m->config.clkdiv_int == 0U ? 65536U : m->config.clkdiv_int,
                 m->config.clkdiv_frac, m->clk_accum);
    const pio_sm_config *config = &m->config;
    unsigned base = sim->options.base;
    (void)printf("OUT base=%u width=%u shift=%s autopull=%d threshold=%u  side base=%u\n",
                 base + config->out_base, config->out_count,
                 config->out_dir == PIO_SHIFT_RIGHT ? "right" : "left", config->autopull,
                 config->pull_thresh, base + config->sideset_base);
}

static void queue(const cli_sim_t *sim, bool tx)
{
    uint8_t sm = sim->options.sm;
    const pio_sm_t *m = &sim->pio.sm[sm];
    const pio_fifo_t *fifo = tx ? &m->tx : &m->rx;
    (void)printf("%s %u/%u", tx ? "TX" : "RX", fifo->count, fifo->cap);
    for (uint8_t i = 0; i < fifo->count; i++) {
        uint32_t word = 0;
        if (tx) {
            (void)pio_sim_sm_peek_tx(&sim->pio, sm, i, &word);
        } else {
            (void)pio_sim_sm_peek_rx(&sim->pio, sm, i, &word);
        }
        (void)printf("  0x%08" PRIX32, word);
    }
    (void)putchar('\n');
}

void cli_fifos(const cli_sim_t *sim)
{
    queue(sim, true);
#if PIO_SIM_HAS_RXFIFO_MOV
    uint8_t sm = sim->options.sm;
    if (sim->pio.sm[sm].config.fifo_join >= PIO_FIFO_JOIN_RX_PUT) {
        (void)fputs("RX indexed", stdout);
        for (uint8_t i = 0; i < PIO_SIM_FIFO_DEPTH; i++) {
            (void)printf("  [%u]=0x%08" PRIX32, i, pio_sim_sm_rxfifo_get(&sim->pio, sm, i));
        }
        (void)putchar('\n');
        return;
    }
#endif
    queue(sim, false);
}

bool cli_pins(const cli_sim_t *sim, const char *pin)
{
    pio_sim_snapshot_t s;
    pio_sim_capture(&sim->pio, &s);
    if (pin == NULL) {
        (void)printf("GPIO levels=0x%" PRIX64 " outputs=0x%" PRIX64 " inputs=0x%" PRIX64 "\n",
                     s.pins, s.outputs, s.inputs);
        return true;
    }
    uint64_t n;
    if (!cli_number(pin, PIO_SIM_NUM_PINS - 1U, &n)) {
        return false;
    }
    uint64_t bit = UINT64_C(1) << n;
    (void)printf("GPIO %" PRIu64 " level=%d output=%d input=%d\n", n, (s.pins & bit) != 0U,
                 (s.outputs & bit) != 0U, (s.inputs & bit) != 0U);
    return true;
}

bool cli_disassembly(const cli_sim_t *sim, const char *pc, const char *count)
{
    uint64_t start = sim->view.offset;
    uint64_t length = pc == NULL ? sim->program.count : 1U;
    if ((pc != NULL && !cli_number(pc, PIO_SIM_INSN_COUNT - 1U, &start)) ||
        (count != NULL && !cli_number(count, PIO_SIM_INSN_COUNT - start, &length)) ||
        length == 0U) {
        return false;
    }
    const pio_sm_t *m = &sim->pio.sm[sim->options.sm];
    for (uint64_t i = start; i < start + length; i++) {
        (void)fputs(i == m->pc && !m->exec_pending ? "-> " : "   ", stdout);
        instruction(sim, (uint8_t)i, sim->pio.insn[i], PIO_ORIGIN_FETCH);
    }
    return true;
}

bool cli_list_source(const cli_sim_t *sim, const char *line)
{
    uint32_t current = 0;
    const pio_sm_t *m = &sim->pio.sm[sim->options.sm];
    if (!m->exec_pending) {
        (void)pio_source_line(&sim->view, m->pc, &current);
    }
    uint64_t centre = current == 0U ? sim->map.line[0] : current;
    if (line != NULL && (!cli_number(line, UINT32_MAX, &centre) || centre == 0U)) {
        return false;
    }
    /* Physical line numbers refer to the entire file, including comments
     * and other programs. Read the text that produced the loaded words. */
    const char *p = sim->source_text;
    uint64_t n = 1;
    const char *first = p;
    while (n < centre && *p != '\0') {
        if (n + 4U == centre) {
            first = p;
        }
        p += strcspn(p, "\n");
        if (*p == '\n') {
            p++;
        }
        n++;
    }
    if (*p == '\0') {
        return false;
    }
    (void)printf("%s\n", sim->options.source);
    p = first;
    n = centre > 4U ? centre - 4U : 1U;
    while (n <= centre + 4U && *p != '\0') {
        size_t len = strcspn(p, "\n");
        (void)printf("%s %4" PRIu64 "  ", n == current ? "->" : "  ", n);
        for (size_t i = 0; i < len; i++) {
            unsigned char ch = (unsigned char)p[i];
            if (ch == '\t' || (ch >= ' ' && ch != 127U)) {
                (void)putchar(ch);
            }
        }
        (void)putchar('\n');
        p += len;
        if (*p == '\n') {
            p++;
        }
        n++;
    }
    return true;
}
