/* SPDX-License-Identifier: MIT */
#include "cli_debug.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static bool location(const cli_sim_t *sim, size_t n, const char *const *args,
                     pio_breakpoint_t *point)
{
    uint8_t sm = sim->options.sm;
    uint64_t number;
    if (n == 1U) {
        if (cli_number(args[0], UINT32_MAX, &number)) {
            return pio_source_break_line(&sim->view, sm, (uint32_t)number, point);
        }
        return pio_source_break_label(&sim->view, sm, args[0], point);
    }
    if (n != 2U) {
        return false;
    }
    if (strcmp(args[0], "label") == 0) {
        return pio_source_break_label(&sim->view, sm, args[1], point);
    }
    if (strcmp(args[0], "line") == 0) {
        return cli_number(args[1], UINT32_MAX, &number) &&
               pio_source_break_line(&sim->view, sm, (uint32_t)number, point);
    }
    if (strcmp(args[0], "pc") == 0 && cli_number(args[1], PIO_SIM_INSN_COUNT - 1U, &number)) {
        *point = (pio_breakpoint_t){PIO_BREAK_PC, sm, (uint8_t)number};
        return true;
    }
    return false;
}

static bool parse_breakpoint(const cli_sim_t *sim, size_t n, const char *const *args,
                             pio_breakpoint_t *point)
{
    if (n == 0U) {
        return false;
    }
    uint8_t sm = sim->options.sm;
    const char *name = args[0];
    if (n == 1U && strcmp(name, "stall") == 0) {
        *point = (pio_breakpoint_t){PIO_BREAK_STALL, sm, PIO_STALL_NONE};
        return true;
    }
    if (n == 1U && (strcmp(name, "rx") == 0 || strcmp(name, "tx") == 0)) {
        *point = (pio_breakpoint_t){*name == 'r' ? PIO_BREAK_RX_READY : PIO_BREAK_TX_EMPTY, sm, 0};
        return true;
    }
    if (n == 3U && (strcmp(name, "pin") == 0 || strcmp(name, "irq") == 0)) {
        bool pin = *name == 'p';
        uint64_t index;
        uint64_t level;
        if (!cli_number(args[1], pin ? PIO_SIM_NUM_PINS - 1U : PIO_SIM_NUM_IRQ - 1U, &index) ||
            !cli_number(args[2], 1, &level)) {
            return false;
        }
        *point =
            (pio_breakpoint_t){pin ? PIO_BREAK_PIN : PIO_BREAK_IRQ, (uint8_t)index, (uint8_t)level};
        return true;
    }
    if (n > 1U && (strcmp(name, "execute") == 0 || strcmp(name, "commit") == 0)) {
        if (!location(sim, n - 1U, args + 1, point)) {
            return false;
        }
        point->kind = *name == 'e' ? PIO_BREAK_EXECUTE : PIO_BREAK_COMMIT;
        return true;
    }
    return location(sim, n, args, point);
}

void cli_breakpoint_print(const cli_sim_t *sim, size_t index)
{
    const cli_point_t *entry = &sim->options.points[index];
    const pio_breakpoint_t *b = &entry->resolved;
    (void)printf("breakpoint %zu  ", entry->id);
    if (b->kind == PIO_BREAK_PC || b->kind == PIO_BREAK_EXECUTE || b->kind == PIO_BREAK_COMMIT) {
        const char *kind =
            b->kind == PIO_BREAK_PC ? "at" : (b->kind == PIO_BREAK_EXECUTE ? "execute" : "commit");
        (void)printf("%s PC %u", kind, b->value);
        cli_source_location(sim, b->value);
    } else if (b->kind == PIO_BREAK_PIN || b->kind == PIO_BREAK_IRQ) {
        (void)printf("%s %u = %u", b->kind == PIO_BREAK_PIN ? "GPIO" : "IRQ", b->index, b->value);
    } else {
        const char *what = b->kind == PIO_BREAK_STALL
                               ? "stall"
                               : (b->kind == PIO_BREAK_RX_READY ? "RX ready" : "TX empty");
        (void)printf("SM%u %s", b->index, what);
    }
    (void)putchar('\n');
}

void cli_breakpoint_list(const cli_sim_t *sim)
{
    if (sim->options.point_count == 0U) {
        (void)puts("No breakpoints.");
    }
    for (size_t i = 0; i < sim->options.point_count; i++) {
        cli_breakpoint_print(sim, i);
    }
}

cli_status_t cli_breakpoint_add(cli_debugger_t *debug, cli_sim_t *sim, size_t count,
                                const char *const *args)
{
    cli_options_t *o = &sim->options;
    pio_breakpoint_t point;
    if (!parse_breakpoint(sim, count, args, &point)) {
        (void)fputs("Invalid breakpoint. Use an instruction line, label, PC or condition.\n",
                    stderr);
        return CLI_USAGE;
    }
    if (debug->last_id == SIZE_MAX || o->point_count >= SIZE_MAX / sizeof *o->points) {
        return CLI_IO;
    }
    cli_point_t *points = realloc(o->points, (o->point_count + 1U) * sizeof *points);
    if (points == NULL) {
        return CLI_IO;
    }
    o->points = points;
    size_t index = o->point_count++;
    debug->last_id++;
    points[index] = (cli_point_t){.resolved = point, .id = debug->last_id};
    cli_breakpoint_print(sim, index);
    return CLI_OK;
}

bool cli_breakpoint_delete(cli_options_t *o, const char *which)
{
    if (strcmp(which, "all") == 0) {
        o->point_count = 0;
        return true;
    }
    uint64_t id;
    if (cli_number(which, SIZE_MAX, &id)) {
        for (size_t i = 0; i < o->point_count; i++) {
            if (o->points[i].id == id) {
                o->point_count--;
                (void)memmove(&o->points[i], &o->points[i + 1U],
                              (o->point_count - i) * sizeof *o->points);
                return true;
            }
        }
    }
    return false;
}

size_t cli_breakpoint_hit(cli_sim_t *sim, const pio_block_tick_t *tick, uint64_t initial_pins)
{
    const cli_options_t *o = &sim->options;
    size_t hit = SIZE_MAX;
    for (size_t i = 0; i < o->point_count; i++) {
        cli_point_t *p = &o->points[i];
        bool match = pio_sim_breakpoint_matches(&sim->pio, &p->resolved, initial_pins, tick);
        if (!o->debug) {
            if (match) {
                return i;
            }
            continue;
        }
        /* Resume past a parked PC during delays and retries. A fetched
         * jump back to its own PC is a new visit. Attempt and commit
         * breakpoints are events and may fire on consecutive clocks. */
        pio_break_kind_t kind = p->resolved.kind;
        bool fresh = kind == PIO_BREAK_EXECUTE || kind == PIO_BREAK_COMMIT;
        if (kind == PIO_BREAK_PC && tick != NULL) {
            const pio_sm_action_t *a = &tick->action[o->sm];
            fresh = a->origin == PIO_ORIGIN_FETCH && a->step == PIO_STEP_COMMIT;
        }
        if (match && (!p->matched || fresh) && hit == SIZE_MAX) {
            hit = i;
        }
        p->matched = match;
    }
    return hit;
}
