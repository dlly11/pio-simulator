/* SPDX-License-Identifier: MIT */
#include "cli_debug.h"

#include <inttypes.h>

typedef struct {
    pio_block_tick_t tick;
    uint64_t initial_pins;
    size_t checked;
    size_t hit;
    cli_debugger_t debug;
} run_state_t;

static bool check_pins(const cli_options_t *o, run_state_t *run)
{
    const pio_sim_snapshot_t *s = &run->tick.end;
    while (run->checked < o->check_count && o->checks[run->checked].tick == s->cycle) {
        const cli_expectation_t *check = &o->checks[run->checked++];
        bool high = (s->pins & (UINT64_C(1) << check->pin)) != 0U;
        if (high != check->high) {
            (void)fprintf(stderr, "clock %" PRIu64 ": GPIO %u expected %d, got %d\n", s->cycle,
                          check->pin, check->high, high);
            return false;
        }
    }
    return true;
}

static bool check_contention(const cli_options_t *o, const pio_block_tick_t *tick)
{
    if ((!o->warn_contention && !o->fail_contention) || tick->conflicts.pins == 0U) {
        return true;
    }
    for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
        pio_gpio_conflict_t conflict;
        if (!pio_gpio_conflict(tick, pin, &conflict)) {
            continue;
        }
        (void)fprintf(stderr, "%s at clock %" PRIu64 ": GPIO %u contention, chip=%d",
                      o->fail_contention ? "failure" : "warning", conflict.cycle, pin,
                      conflict.chip_high);
        if (conflict.external) {
            (void)fprintf(stderr, " external=%d", !conflict.chip_high);
        }
        for (uint8_t sm = 0; sm < PIO_SIM_NUM_SM; sm++) {
            if (((conflict.low | conflict.high) & (1U << sm)) != 0U) {
                (void)fprintf(stderr, " SM%u=%d", sm, (conflict.high & (1U << sm)) != 0U);
            }
        }
        (void)fputc('\n', stderr);
    }
    return !o->fail_contention;
}

static bool report_comparison(const cli_sim_t *sim, pio_logic_result_t r)
{
    if (r.status == PIO_LOGIC_MATCH) {
        return true;
    }
    const char *path = sim->options.replay;
    if (r.pin == UINT8_MAX) {
        (void)fprintf(stderr,
                      "%s: comparison ended at clock %" PRIu64 " before clock %" PRIu64 "\n", path,
                      r.actual_tick, r.expected_tick);
    } else {
        const char *reason = "initial level";
        if (r.status == PIO_LOGIC_TIMING) {
            reason = "edge timing";
        } else if (r.status == PIO_LOGIC_MISSING) {
            reason = "missing edge";
        } else if (r.status == PIO_LOGIC_EXTRA) {
            reason = "extra edge";
        }
        (void)fprintf(stderr,
                      "%s: GPIO %u %s mismatch, expected %d at clock %" PRIu64
                      ", got %d at clock %" PRIu64 " (tolerance %" PRIu64 ")\n",
                      path, r.pin, reason, r.expected_high, r.expected_tick, r.actual_high,
                      r.actual_tick, sim->comparator.tolerance);
    }
    return false;
}

static bool check_trace(cli_sim_t *sim, const pio_sim_snapshot_t *s)
{
    if (sim->options.compare == 0U) {
        return true;
    }
    pio_logic_comparator_t *compare = &sim->comparator;
    pio_wire_trace_t ref = compare->reference;
    uint64_t last = ref.samples[ref.count - 1U].tick;
    if (s->cycle > last) {
        return true;
    }
    pio_logic_result_t r =
        pio_logic_compare_sample(compare, (pio_wire_sample_t){s->cycle, s->pins});
    if (r.status == PIO_LOGIC_MATCH && s->cycle == last) {
        r = pio_logic_compare_end(compare);
    }
    return report_comparison(sim, r);
}

static bool check_final(cli_sim_t *sim, const run_state_t *run)
{
    const cli_options_t *o = &sim->options;
    uint64_t cycle = run->tick.end.cycle;
    if (o->compare != 0U && !report_comparison(sim, pio_logic_compare_end(&sim->comparator))) {
        return false;
    }
    if (!o->debug && run->hit == SIZE_MAX && o->point_count != 0U) {
        (void)fprintf(stderr, "clock %" PRIu64 ": no required breakpoint hit\n", cycle);
        return false;
    }
    if (run->checked != o->check_count) {
        (void)fprintf(stderr,
                      "clock %" PRIu64 ": stopped before GPIO assertion at clock %" PRIu64 "\n",
                      cycle, o->checks[run->checked].tick);
        return false;
    }
    if (o->protocols.count != 0U && !cli_protocol_check(&o->protocols, false)) {
        return false;
    }
    if (o->rx_count == 0U) {
        return true;
    }
    uint8_t actual = pio_sim_sm_get_rx_fifo_level(&sim->pio, o->sm);
    if (actual != o->rx_count) {
        (void)fprintf(stderr, "clock %" PRIu64 ": expected %u RX words, got %u\n", cycle,
                      o->rx_count, actual);
        return false;
    }
    for (uint8_t i = 0; i < o->rx_count; i++) {
        uint32_t word = 0;
        if (!pio_sim_sm_peek_rx(&sim->pio, o->sm, i, &word) || word != o->rx[i]) {
            (void)fprintf(
                stderr, "clock %" PRIu64 ": RX[%u] expected 0x%08" PRIX32 ", got 0x%08" PRIX32 "\n",
                cycle, i, o->rx[i], word);
            return false;
        }
    }
    return true;
}

static bool apply_host(cli_sim_t *sim)
{
    pio_host_schedule_t *schedule = &sim->schedule;
    pio_host_status_t status = pio_host_apply(schedule);
    if (status == PIO_HOST_OK) {
        return true;
    }
    (void)fprintf(stderr, "%s:%zu: clock %" PRIu64 ": ", sim->options.actions, schedule->next + 2U,
                  sim->pio.cycle);
    if (status == PIO_HOST_RX_MISMATCH) {
        (void)fprintf(stderr, "RX expected 0x%08" PRIX32 ", got 0x%08" PRIX32 "\n",
                      schedule->actions[schedule->next].value, schedule->last_read);
    } else {
        const char *message = "invalid host schedule";
        if (status == PIO_HOST_TX_FULL) {
            message = "TX FIFO full";
        } else if (status == PIO_HOST_RX_EMPTY) {
            message = "RX FIFO empty";
        }
        (void)fprintf(stderr, "%s\n", message);
    }
    return false;
}

static void summary(const cli_sim_t *sim, const run_state_t *run, cli_status_t status)
{
    const cli_options_t *o = &sim->options;
    const pio_sim_snapshot_t *end = &run->tick.end;
    bool hit = !o->debug && run->hit != SIZE_MAX;
    const char *reason = hit ? "breakpoint" : "limit";
    if (o->debug && end->cycle < o->cycles) {
        reason = "quit";
    }
    if (status != CLI_OK) {
        reason = status == CLI_IO ? "io-error" : "failure";
    }
    uint8_t pc = end->sm[o->sm].pc;
    (void)printf("target=%s program=%s sm=%u elapsed=%" PRIu64 " stop=%s pc=%u", PIO_CLI_TARGET,
                 sim->program.name, o->sm, end->cycle, reason, pc);
    if (hit) {
        (void)printf(" breakpoint=%zu", run->hit);
        pc = o->points[run->hit].resolved.value;
    }
    uint32_t line;
    char stall[160];
    if (pio_sim_describe_stall(&sim->pio, o->sm, stall, sizeof stall)) {
        if (pio_source_stall_line(&sim->view, o->sm, &line)) {
            (void)fprintf(stderr, "%s:%" PRIu32 "  %s\n", o->source, line, stall);
        } else {
            (void)fprintf(stderr, "%s  %s\n", sim->pio.sm[o->sm].forced ? "host" : "EXEC", stall);
        }
    } else if (status == CLI_FAILURE && pio_source_line(&sim->view, pc, &line)) {
        (void)fprintf(stderr, "%s:%" PRIu32 "  SM%u PC %u\n", o->source, line, o->sm, pc);
    }
    if (hit && pio_source_line(&sim->view, pc, &line)) {
        (void)printf(" hit_pc=%u line=%" PRIu32, pc, line);
    }
    (void)putchar('\n');
}

static cli_status_t boundary(cli_sim_t *sim, run_state_t *run, bool *stop, bool *trigger)
{
    const cli_options_t *o = &sim->options;
    const pio_sim_snapshot_t *s = &run->tick.end;
    run->hit = SIZE_MAX;
    if (!check_pins(o, run) || !check_contention(o, &run->tick)) {
        return CLI_FAILURE;
    }
    run->hit = cli_breakpoint_hit(sim, s->cycle == 0U ? NULL : &run->tick, run->initial_pins);
    *trigger = run->hit != SIZE_MAX ||
               (o->trigger_stall && run->tick.action[o->sm].step == PIO_STEP_STALL);
    if (!check_trace(sim, s)) {
        return CLI_FAILURE;
    }
    *stop = s->cycle == o->cycles || (!o->debug && run->hit != SIZE_MAX);
    if (o->debug && !*stop && cli_debug_pause(&run->debug, sim, &run->tick, run->hit)) {
        cli_status_t status = cli_debug_prompt(&run->debug, sim, &run->tick, run->hit, false);
        /* The user may have removed the breakpoint during this pause. */
        run->hit = SIZE_MAX;
        if (status != CLI_OK) {
            return status;
        }
        *stop = run->debug.quit;
    }
    bool ok = *stop ? check_final(sim, run) : apply_host(sim);
    return ok ? CLI_OK : CLI_FAILURE;
}

cli_status_t cli_run(cli_sim_t *sim)
{
    const cli_options_t *o = &sim->options;
    cli_output_t output;
    if (!cli_protocol_begin(&sim->options.protocols, &sim->pio)) {
        (void)fprintf(stderr, "pio-sim: could not allocate wire capture\n");
        return CLI_IO;
    }
    if (!cli_output_begin(&output, o)) {
        (void)cli_output_end(&output, o);
        return CLI_IO;
    }
    run_state_t run = {.hit = SIZE_MAX, .debug = {.last_id = o->point_count}};
    pio_sim_capture(&sim->pio, &run.tick.end);
    run.initial_pins = run.tick.end.pins;
    cli_status_t status = CLI_OK;
    for (;;) {
        bool stop = false;
        bool trigger = false;
        status = boundary(sim, &run, &stop, &trigger);
        if (!cli_output_sample(&output, o, &run.tick.end, trigger || status != CLI_OK)) {
            status = CLI_IO;
            break;
        }
        if (stop || status != CLI_OK) {
            break;
        }
        if (!pio_sim_tick_capture(&sim->pio, &run.tick) ||
            (o->protocols.count != 0U &&
             !cli_protocol_sample(&sim->options.protocols, &run.tick.end)) ||
            (o->profile != NULL && !pio_profile_add(&output.profile, &run.tick))) {
            (void)fprintf(stderr, "pio-sim: could not record clock\n");
            status = CLI_IO;
            break;
        }
    }
    if (!cli_output_end(&output, o)) {
        status = CLI_IO;
    }
    if (o->debug && !run.debug.quit && status != CLI_IO &&
        cli_debug_prompt(&run.debug, sim, &run.tick, run.hit, true) != CLI_OK) {
        status = CLI_IO;
    }
    summary(sim, &run, status);
    return status;
}
