/* SPDX-License-Identifier: MIT */
#include "cli_debug.h"

#include <inttypes.h>
#include <signal.h>
#include <string.h>

enum { MAX_COMMAND = 256, MAX_ARGS = 4 };

static volatile sig_atomic_t interrupted;

static void request_pause(int signum)
{
    (void)signum;
    interrupted = 1;
}

bool cli_debug_pause(cli_debugger_t *debug, const cli_sim_t *sim, const pio_block_tick_t *tick,
                     size_t hit)
{
    if (interrupted || hit != SIZE_MAX || tick->end.cycle == 0U) {
        return true;
    }
    if (debug->motion == CLI_CONTINUE) {
        return false;
    }
    if (debug->motion == CLI_STEP) {
        const pio_sm_action_t *action = &tick->action[sim->options.sm];
        if (action->step == PIO_STEP_STALL || !action->enabled) {
            return true;
        }
        if (action->step != PIO_STEP_COMMIT) {
            return false;
        }
    }
    debug->remaining--;
    return debug->remaining == 0U;
}

static void help(void)
{
    (void)puts("step [N] (s)        Step N instructions, stopping on a stall or disabled SM\n"
               "tick [N] (t)        Advance N system clocks, including delays and divider waits\n"
               "continue (c)        Run to a breakpoint or the clock limit. Ctrl-C pauses\n"
               "where (w)           Show the last action, next word and stall reason\n"
               "list [LINE] (l)     Show the original source near LINE or the current PC\n"
               "disasm [PC [N]] (d) Disassemble the program or N words starting at PC\n"
               "regs (r)            Inspect registers, shift counts, IRQ and FIFO debug flags\n"
               "fifo (f)            Show queued words, oldest first, or indexed RX slots\n"
               "pins [GPIO] (p)     Show pad levels, output enables and registered inputs\n"
               "protocols           Decode and check the captured data so far\n"
               "break [execute|commit] LOCATION (b)   Break at LINE, LABEL or pc ADDRESS\n"
               "break stall|rx|tx   Break on a stall, RX ready or TX empty\n"
               "break pin G V       Break when GPIO G reaches level V\n"
               "break irq I V       Break when flag I reaches level V\n"
               "breakpoints (bl)    List breakpoints and IDs\n"
               "delete ID|all       Remove one or all breakpoints\n"
               "tx WORD / rx        Write TX or consume one RX word\n"
               "pin G 0|1|z         Set or release an external GPIO driver\n"
               "irq I 0|1           Clear or set an IRQ flag\n"
               "enable 0|1          Disable or enable this machine\n"
               "help (h) / quit (q) Show this list or finish and check assertions");
}

static bool is(const char *name, const char *command, const char *alias)
{
    return strcmp(name, command) == 0 || strcmp(name, alias) == 0;
}

static bool inspect(const cli_sim_t *sim, const pio_block_tick_t *tick, size_t n,
                    const char *const *args)
{
    const char *name = args[0];
    if (n == 1U && (is(name, "help", "h") || strcmp(name, "?") == 0)) {
        help();
    } else if (n == 1U && is(name, "where", "w")) {
        cli_location(sim, tick);
    } else if (n == 1U && (is(name, "regs", "r") || strcmp(name, "registers") == 0)) {
        cli_registers(sim);
    } else if (n == 1U && is(name, "fifo", "f")) {
        cli_fifos(sim);
    } else if (n <= 2U && is(name, "pins", "p")) {
        return cli_pins(sim, args[1]);
    } else if (n <= 2U && is(name, "list", "l")) {
        return cli_list_source(sim, args[1]);
    } else if (n <= 3U && (is(name, "disasm", "d") || strcmp(name, "disassemble") == 0)) {
        return cli_disassembly(sim, args[1], args[2]);
    } else if (n == 1U && (is(name, "breakpoints", "bl") || is(name, "break", "b"))) {
        cli_breakpoint_list(sim);
    } else if (n == 1U && strcmp(name, "protocols") == 0) {
        if (sim->options.protocols.count == 0U) {
            (void)puts("No protocol assertions.");
        } else if (cli_protocol_check(&sim->options.protocols, true)) {
            (void)puts("Captured protocols match.");
        }
    } else {
        return false;
    }
    return true;
}

static bool host_command(cli_sim_t *sim, size_t n, const char *const *args)
{
    const char *name = args[0];
    uint64_t index;
    uint64_t value;
    pio_sim_t *pio = &sim->pio;
    uint8_t sm = sim->options.sm;
    if (n == 2U && strcmp(name, "tx") == 0 && cli_number(args[1], UINT32_MAX, &value)) {
        if (pio_sim_sm_is_tx_fifo_full(pio, sm)) {
            (void)fputs("TX FIFO full or disabled.\n", stderr);
        } else {
            (void)pio_sim_sm_put(pio, sm, (uint32_t)value);
            (void)printf("TX <- 0x%08" PRIX32 "\n", (uint32_t)value);
        }
    } else if (n == 1U && strcmp(name, "rx") == 0) {
        uint32_t word;
        if (pio_sim_sm_is_rx_fifo_empty(pio, sm)) {
            (void)fputs("RX FIFO empty or disabled.\n", stderr);
        } else if (pio_sim_sm_get(pio, sm, &word)) {
            (void)printf("RX -> 0x%08" PRIX32 "\n", word);
        }
    } else if (n == 3U && strcmp(name, "irq") == 0 &&
               cli_number(args[1], PIO_SIM_NUM_IRQ - 1U, &index) &&
               cli_number(args[2], 1, &value)) {
        pio_sim_irq_force(pio, (uint8_t)index, value != 0U);
    } else if (n == 3U && strcmp(name, "pin") == 0 &&
               cli_number(args[1], PIO_SIM_NUM_PINS - 1U, &index)) {
        if (strcmp(args[2], "z") == 0) {
            pio_sim_release_pin(pio, (uint8_t)index);
        } else if (cli_number(args[2], 1, &value)) {
            pio_sim_set_pin(pio, (uint8_t)index, value != 0U);
        } else {
            return false;
        }
    } else if (n == 2U && strcmp(name, "enable") == 0 && cli_number(args[1], 1, &value)) {
        pio_sim_sm_set_enabled(pio, sm, value != 0U);
    } else {
        return false;
    }
    return true;
}

static bool motion(cli_debugger_t *debug, size_t n, const char *const *args)
{
    if (n == 1U && is(args[0], "continue", "c")) {
        debug->motion = CLI_CONTINUE;
        return true;
    }
    bool step = is(args[0], "step", "s");
    if (!step && !is(args[0], "tick", "t")) {
        return false;
    }
    uint64_t count = 1;
    if (n > 2U || (n == 2U && (!cli_number(args[1], UINT64_MAX, &count) || count == 0U))) {
        return false;
    }
    debug->motion = step ? CLI_STEP : CLI_TICK;
    debug->remaining = count;
    return true;
}

/* Discard malformed lines as a unit. Never execute a truncated prefix. */
static bool read_command(char *line)
{
    size_t used = 0;
    bool valid = true;
    int ch;
    while ((ch = getchar()) != EOF && ch != '\n') {
        if (ch == '\0' || used == MAX_COMMAND - 1U) {
            valid = false;
        } else {
            line[used++] = (char)ch;
        }
    }
    line[used] = '\0';
    if (!valid) {
        (void)fputs("Invalid or overlong command.\n", stderr);
        line[0] = '\0';
    }
    return ch != EOF || used != 0U;
}

static size_t split_command(char *line, const char **args)
{
    size_t n = 0;
    bool start = true;
    for (size_t i = 0; i < MAX_COMMAND && line[i] != '\0'; i++) {
        if (line[i] == ' ' || line[i] == '\t' || line[i] == '\r') {
            line[i] = '\0';
            start = true;
        } else if (start) {
            if (line[i] == '#') {
                break;
            }
            if (n == MAX_ARGS) {
                return MAX_ARGS + 1U;
            }
            args[n++] = &line[i];
            start = false;
        }
    }
    return n;
}

cli_status_t cli_debug_prompt(cli_debugger_t *debug, cli_sim_t *sim, const pio_block_tick_t *tick,
                              size_t hit, bool finished)
{
    (void)signal(SIGINT, SIG_DFL);
    if (tick->end.cycle == 0U) {
        (void)printf("pio-sim %s  %s  limit=%" PRIu64 "  Type help for commands.\n", PIO_CLI_TARGET,
                     sim->program.name, sim->options.cycles);
    }
    if (interrupted) {
        (void)puts("Paused.");
        interrupted = 0;
    }
    if (hit != SIZE_MAX) {
        cli_breakpoint_print(sim, hit);
    }
    cli_location(sim, tick);
    if (finished) {
        (void)puts("Run finished. Inspect state or quit.");
    }
    for (;;) {
        (void)fputs("pio> ", stdout);
        if (fflush(stdout) != 0 || ferror(stdout)) {
            return CLI_IO;
        }
        char line[MAX_COMMAND];
        const char *args[MAX_ARGS] = {0};
        bool input = read_command(line);
        if (ferror(stdin)) {
            return CLI_IO;
        }
        size_t n = split_command(line, args);
        if (!input || (n == 1U && is(args[0], "quit", "q"))) {
            debug->quit = true;
            (void)putchar('\n');
            return CLI_OK;
        }
        if (n == 0U || inspect(sim, tick, n, args)) {
            continue;
        }
        if (finished) {
            (void)fputs("Run finished. Only inspection and quit are available.\n", stderr);
        } else if (motion(debug, n, args)) {
            /* Refresh level breakpoints after edits made while paused. */
            (void)cli_breakpoint_hit(sim, NULL, 0);
            (void)signal(SIGINT, request_pause);
            return CLI_OK;
        } else if (n <= MAX_ARGS && is(args[0], "break", "b")) {
            if (cli_breakpoint_add(debug, sim, n - 1U, args + 1) == CLI_IO) {
                return CLI_IO;
            }
        } else if (n == 2U && strcmp(args[0], "delete") == 0) {
            if (!cli_breakpoint_delete(&sim->options, args[1])) {
                (void)fputs("Unknown breakpoint ID.\n", stderr);
            }
        } else if (!host_command(sim, n, args)) {
            (void)fputs("Unknown command or invalid arguments. Type help for usage.\n", stderr);
        }
    }
}
