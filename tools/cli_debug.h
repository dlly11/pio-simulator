/* SPDX-License-Identifier: MIT */
#ifndef PIO_CLI_DEBUG_H
#define PIO_CLI_DEBUG_H

#include "pio_cli.h"

typedef enum { CLI_CONTINUE, CLI_TICK, CLI_STEP } cli_motion_t;

typedef struct {
    cli_motion_t motion;
    uint64_t remaining;
    size_t last_id;
    bool quit;
} cli_debugger_t;

/* Command handlers never tick the simulator. The run loop records each
 * boundary once, regardless of the number of prompts or commands. */
bool cli_debug_pause(cli_debugger_t *debug, const cli_sim_t *sim, const pio_block_tick_t *tick,
                     size_t hit);
cli_status_t cli_debug_prompt(cli_debugger_t *debug, cli_sim_t *sim, const pio_block_tick_t *tick,
                              size_t hit, bool finished);

size_t cli_breakpoint_hit(cli_sim_t *sim, const pio_block_tick_t *tick, uint64_t initial_pins);
void cli_breakpoint_list(const cli_sim_t *sim);
bool cli_breakpoint_delete(cli_options_t *options, const char *which);
cli_status_t cli_breakpoint_add(cli_debugger_t *debug, cli_sim_t *sim, size_t count,
                                const char *const *args);
void cli_breakpoint_print(const cli_sim_t *sim, size_t index);

void cli_source_location(const cli_sim_t *sim, uint8_t pc);
void cli_location(const cli_sim_t *sim, const pio_block_tick_t *tick);
void cli_registers(const cli_sim_t *sim);
void cli_fifos(const cli_sim_t *sim);
bool cli_pins(const cli_sim_t *sim, const char *pin);
bool cli_list_source(const cli_sim_t *sim, const char *line);
bool cli_disassembly(const cli_sim_t *sim, const char *pc, const char *count);

#endif
