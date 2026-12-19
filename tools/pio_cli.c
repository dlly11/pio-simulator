/* SPDX-License-Identifier: MIT */
#include "pio_cli.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static bool fits(uint8_t base, uint8_t pin, uint8_t width)
{
    return pin >= base && width != 0U && pin + width <= base + PIO_SIM_PIN_WINDOW;
}

static bool configure_pins(const cli_options_t *o, pio_sm_config *config)
{
    uint8_t base = o->base;
    uint8_t sides = config->sideset_total_bits;
    if (config->sideset_opt && sides > 0U) {
        sides--;
    }
    if ((o->in != UINT8_MAX && !fits(base, o->in, 1)) ||
        (o->jmp != UINT8_MAX && !fits(base, o->jmp, 1)) ||
        (o->side != UINT8_MAX && !fits(base, o->side, sides)) ||
        (o->out.count != 0U && !fits(base, o->out.pin, o->out.count)) ||
        (o->set.count != 0U && !fits(base, o->set.pin, o->set.count)) ||
        (o->drive & ~((uint64_t)UINT32_MAX << base)) != 0U) {
        return false;
    }
    if (o->in != UINT8_MAX) {
        sm_config_set_in_pins(config, (uint8_t)(o->in - base));
    }
    if (o->jmp != UINT8_MAX) {
        sm_config_set_jmp_pin(config, (uint8_t)(o->jmp - base));
    }
    if (o->side != UINT8_MAX) {
        sm_config_set_sideset_pins(config, (uint8_t)(o->side - base));
    }
    if (o->out.count != 0U) {
        sm_config_set_out_pins(config, (uint8_t)(o->out.pin - base), o->out.count);
    }
    if (o->has_out_shift) {
        sm_config_set_out_shift(config, o->shift_right, o->pull_threshold != 0U, o->pull_threshold);
    }
    if (o->set.count != 0U) {
        sm_config_set_set_pins(config, (uint8_t)(o->set.pin - base), o->set.count);
    }
    return true;
}

static bool resolve_points(cli_sim_t *sim)
{
    const cli_options_t *o = &sim->options;
    for (size_t i = 0; i < o->point_count; i++) {
        cli_point_t *point = &o->points[i];
        /* Source lookups return PC breakpoints. Keep the requested event. */
        pio_break_kind_t kind = point->resolved.kind;
        if (point->label != NULL) {
            if (!pio_source_break_label(&sim->view, o->sm, point->label, &point->resolved)) {
                (void)fprintf(stderr, "%s: no instruction at label '%s'\n", o->source,
                              point->label);
                return false;
            }
        } else if (!pio_source_break_line(&sim->view, o->sm, point->line, &point->resolved)) {
            (void)fprintf(stderr, "%s:%" PRIu32 ": no instruction on this line\n", o->source,
                          point->line);
            return false;
        }
        point->resolved.kind = kind;
    }
    return true;
}

static bool configure(cli_sim_t *sim)
{
    const cli_options_t *o = &sim->options;
    pio_sim_t *pio = &sim->pio;
    pio_sim_init(pio);
#if PIO_SIM_HAS_GPIO_BASE
    if (!pio_sim_try_set_gpio_base(pio, o->base)) {
#else
    if (o->base != 0U) {
#endif
        (void)fprintf(stderr, "pio-sim: invalid --gpio-base for %s\n", PIO_CLI_TARGET);
        return false;
    }
    int offset = pio_sim_add_program(pio, &sim->program);
    pio_sm_config config;
    if (offset < 0 || !pio_asm_get_program_config(&sim->program, (uint8_t)offset, &config)) {
        (void)fprintf(stderr, "%s: program does not fit the selected target or GPIO window\n",
                      o->source);
        return false;
    }
    if (!configure_pins(o, &config) || !pio_sim_sm_try_init(pio, o->sm, (uint8_t)offset, &config)) {
        (void)fprintf(stderr,
                      "%s: invalid pin mapping or machine configuration in GPIO window %u..%u\n",
                      o->source, o->base, o->base + 31U);
        return false;
    }
    sim->view = (pio_source_view_t){pio, &sim->program, &sim->map, (uint8_t)offset};
    if (!resolve_points(sim)) {
        return false;
    }
    if (o->tx_count > pio->sm[o->sm].tx.cap || o->rx_count > pio->sm[o->sm].rx.cap) {
        (void)fprintf(stderr, "pio-sim: --tx or --expect-rx exceeds FIFO capacity\n");
        return false;
    }
    for (uint8_t i = 0; i < o->tx_count; i++) {
        (void)pio_sim_sm_put(pio, o->sm, o->tx[i]);
    }
    if (o->pull_up != 0U) {
        pio_sim_set_pull_level(pio, o->pull_up, true);
    }
    for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
        if ((o->drive & (UINT64_C(1) << pin)) != 0U) {
            pio_sim_sm_set_consecutive_pindirs(pio, o->sm, (uint8_t)(pin - o->base), 1, true);
        }
    }
    return true;
}

static cli_status_t assemble(cli_sim_t *sim)
{
    const cli_options_t *o = &sim->options;
    char *text = NULL;
    cli_status_t status = cli_read(o->source, &text);
    if (status != CLI_OK) {
        return status;
    }
    pio_asm_constants_t constants = {0};
    bool ok = pio_asm_assemble_ex(text, o->program, &sim->program, &sim->map,
                                  o->list ? &constants : NULL);
    if (o->debug) {
        sim->source_text = text;
    } else {
        free(text);
    }
    if (!ok) {
        (void)fprintf(stderr, "%s:%d: %s\n", o->source, sim->program.error_line,
                      sim->program.error);
        return CLI_USAGE;
    }
    if (o->list) {
        (void)puts("scope,name,value,line");
        for (uint8_t i = 0; i < constants.count; i++) {
            const pio_asm_constant_t *c = &constants.entries[i];
            (void)printf("%s,%s,0x%08" PRIX32 ",%" PRIu32 "\n", c->global ? "global" : "program",
                         c->name, c->value, c->line);
        }
    }
    return CLI_OK;
}

static cli_status_t execute(int argc, char **argv)
{
    cli_sim_t sim = {0};
    cli_status_t status = cli_parse(argc, argv, &sim.options);
    if (status == CLI_OK) {
        status = assemble(&sim);
    }
    if (status == CLI_OK && !sim.options.list) {
        status = configure(&sim) ? cli_load_inputs(&sim) : CLI_USAGE;
        if (status == CLI_OK) {
            pio_sim_sm_set_enabled(&sim.pio, sim.options.sm, true);
            status = cli_run(&sim);
        }
    }
    free(sim.options.checks);
    free(sim.options.points);
    cli_protocol_free(&sim.options.protocols);
    free(sim.actions);
    free(sim.events);
    free(sim.samples);
    free(sim.source_text);
    return status;
}

int main(int argc, char **argv)
{
    cli_status_t status = CLI_OK;
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        cli_help();
    } else if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        (void)printf("pio-sim %s %s\n", PIO_CLI_VERSION, PIO_CLI_TARGET);
    } else {
        status = execute(argc, argv);
    }
    if (fflush(stdout) != 0 || ferror(stdout)) {
        (void)fprintf(stderr, "pio-sim: error writing standard output\n");
        return CLI_IO;
    }
    return (int)status;
}
