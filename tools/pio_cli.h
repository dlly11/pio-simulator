/* SPDX-License-Identifier: MIT */
#ifndef PIO_CLI_H
#define PIO_CLI_H

#include "pio.h"

typedef enum { CLI_OK, CLI_FAILURE, CLI_USAGE, CLI_IO } cli_status_t;

typedef enum { CLI_UART, CLI_SPI, CLI_I2C, CLI_WS2812 } cli_protocol_kind_t;

typedef struct {
    struct cli_protocol_check *checks;
    size_t count;
    pio_wire_capture_t capture;
} cli_protocols_t;

typedef struct {
    uint8_t pin;
    uint8_t count;
} cli_span_t;

typedef struct {
    uint64_t tick;
    size_t order;
    uint8_t pin;
    bool high;
} cli_expectation_t;

typedef struct {
    const char *label;
    uint32_t line;
    pio_breakpoint_t resolved;
    size_t id;
    bool matched;
} cli_point_t;

typedef struct {
    const char *source;
    const char *program;
    const char *stimulus;
    const char *actions;
    const char *replay;
    const char *vcd;
    const char *profile;
    bool list;
    bool debug;
    bool history;
    bool trigger_stall;
    bool warn_contention;
    bool fail_contention;
    size_t history_count;
    uint32_t hz;
    uint64_t cycles;
    uint64_t tolerance;
    uint8_t sm;
    uint8_t base;
    uint8_t in;
    uint8_t jmp;
    uint8_t side;
    bool has_out_shift;
    bool shift_right;
    uint8_t pull_threshold;
    cli_span_t out;
    cli_span_t set;
    uint64_t drive;
    uint64_t pull_up;
    uint64_t initial_mask;
    uint64_t initial_levels;
    uint64_t inputs;
    uint64_t compare;
    uint32_t tx[PIO_SIM_FIFO_MAX];
    uint32_t rx[PIO_SIM_FIFO_MAX];
    uint8_t tx_count;
    uint8_t rx_count;
    cli_expectation_t *checks;
    size_t check_count;
    cli_point_t *points;
    size_t point_count;
    cli_protocols_t protocols;
} cli_options_t;

typedef struct {
    cli_options_t options;
    pio_sim_t pio;
    pio_program_t program;
    pio_source_map_t map;
    pio_source_view_t view;
    char *source_text;
    pio_host_action_t *actions;
    pio_host_schedule_t schedule;
    pio_stimulus_t *events;
    pio_wire_sample_t *samples;
    pio_logic_comparator_t comparator;
} cli_sim_t;

typedef struct {
    FILE *vcd_file;
    FILE *profile_file;
    pio_vcd_t vcd;
    pio_vcd_history_t history;
    pio_profile_t profile;
    bool failed;
} cli_output_t;

bool cli_number(const char *text, uint64_t maximum, uint64_t *out);
cli_status_t cli_protocol_add(cli_protocols_t *protocols, cli_protocol_kind_t kind,
                              const char *arg);
bool cli_protocol_begin(cli_protocols_t *protocols, const pio_sim_t *pio);
bool cli_protocol_sample(cli_protocols_t *protocols, const pio_sim_snapshot_t *sample);
bool cli_protocol_check(const cli_protocols_t *protocols, bool preview);
void cli_protocol_free(cli_protocols_t *protocols);
cli_status_t cli_parse(int argc, char **argv, cli_options_t *options);
void cli_help(void);
cli_status_t cli_read(const char *path, char **out);
cli_status_t cli_load_inputs(cli_sim_t *sim);
cli_status_t cli_run(cli_sim_t *sim);
bool cli_output_begin(cli_output_t *output, const cli_options_t *options);
bool cli_output_sample(cli_output_t *output, const cli_options_t *options,
                       const pio_sim_snapshot_t *snapshot, bool trigger);
bool cli_output_end(cli_output_t *output, const cli_options_t *options);

#endif
