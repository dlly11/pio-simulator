/* SPDX-License-Identifier: MIT */
#include "pio_cli.h"

#include <stdlib.h>
#include <string.h>

static cli_status_t io_error(const char *path, const char *message)
{
    (void)fprintf(stderr, "%s: %s\n", path, message);
    return CLI_IO;
}

cli_status_t cli_read(const char *path, char **out)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return io_error(path, "could not open input");
    }
    cli_status_t status = CLI_OK;
    char *text = NULL;
    size_t length = 0;
    size_t capacity = 4096;
    for (;;) {
        char *larger = realloc(text, capacity);
        if (larger == NULL) {
            status = io_error(path, "could not allocate input buffer");
            break;
        }
        text = larger;
        size_t n = fread(text + length, 1, capacity - length - 1U, file);
        if (memchr(text + length, '\0', n) != NULL) {
            (void)fprintf(stderr, "%s: embedded NUL in input\n", path);
            status = CLI_USAGE;
            break;
        }
        length += n;
        if (ferror(file)) {
            status = io_error(path, "read failed");
            break;
        }
        if (feof(file)) {
            text[length] = '\0';
            break;
        }
        if (capacity > SIZE_MAX / 2U) {
            status = io_error(path, "input too large");
            break;
        }
        capacity *= 2U;
    }
    if (fclose(file) != 0) {
        status = io_error(path, "could not close input");
    }
    if (status == CLI_OK) {
        *out = text;
    } else {
        free(text);
    }
    return status;
}

static char *next_line(char **cursor)
{
    char *start = *cursor;
    char *end = strchr(start, '\n');
    if (end != NULL) {
        *cursor = end + 1;
        if (end > start && end[-1] == '\r') {
            end--;
        }
        *end = '\0';
    } else {
        *cursor = start + strlen(start);
    }
    return start;
}

static bool split(char *line, char **fields, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        fields[i] = line;
        char *comma = strchr(line, ',');
        if (comma == NULL) {
            return i + 1U == n && *line != '\0';
        }
        *comma = '\0';
        line = comma + 1;
    }
    return false;
}

static bool parse_stimulus(const cli_options_t *o, char *line, uint64_t first,
                           pio_stimulus_t *event)
{
    char *fields[3];
    uint64_t pin;
    if (!split(line, fields, 3) || !cli_number(fields[0], UINT64_MAX, &event->cycle) ||
        event->cycle < first || event->cycle >= o->cycles ||
        !cli_number(fields[1], PIO_SIM_NUM_PINS - 1U, &pin) ||
        (o->inputs & (UINT64_C(1) << pin)) != 0U) {
        return false;
    }
    event->pin = (uint8_t)pin;
    if (strcmp(fields[2], "0") == 0) {
        event->drive = PIO_DRIVE_LOW;
    } else if (strcmp(fields[2], "1") == 0) {
        event->drive = PIO_DRIVE_HIGH;
    } else if (strcmp(fields[2], "z") == 0) {
        event->drive = PIO_RELEASE;
    } else {
        return false;
    }
    return true;
}

static bool parse_action(const cli_options_t *o, char *line, uint64_t first, pio_host_action_t *a)
{
    char *fields[4];
    uint64_t index;
    uint64_t value;
    if (!split(line, fields, 4) || !cli_number(fields[0], UINT64_MAX, &a->cycle) ||
        a->cycle < first || a->cycle >= o->cycles ||
        !cli_number(fields[2], PIO_SIM_NUM_IRQ - 1U, &index)) {
        return false;
    }
    a->index = (uint8_t)index;
    if (strcmp(fields[1], "irq") == 0) {
        a->op = PIO_HOST_IRQ;
    } else if (index != o->sm) {
        return false;
    } else if (strcmp(fields[1], "enable") == 0) {
        a->op = PIO_HOST_ENABLE;
    } else if (strcmp(fields[1], "tx") == 0) {
        a->op = PIO_HOST_TX;
    } else if (strcmp(fields[1], "rx") == 0) {
        if (strcmp(fields[3], "*") == 0) {
            a->op = PIO_HOST_RX;
            return true;
        }
        a->op = PIO_HOST_EXPECT_RX;
    } else {
        return false;
    }
    bool binary = a->op == PIO_HOST_IRQ || a->op == PIO_HOST_ENABLE;
    if (!cli_number(fields[3], binary ? 1U : UINT32_MAX, &value)) {
        return false;
    }
    a->value = (uint32_t)value;
    return true;
}

static cli_status_t parse_rows(cli_sim_t *sim, char *text, bool host, size_t *count)
{
    const cli_options_t *o = &sim->options;
    const char *path = host ? o->actions : o->stimulus;
    const char *header = host ? "cycle,action,index,value" : "cycle,pin,drive";
    if (strcmp(next_line(&text), header) != 0) {
        (void)fprintf(stderr, "%s:1: expected '%s'\n", path, header);
        return CLI_USAGE;
    }
    size_t rows = 1;
    for (const char *s = text; *s != '\0'; s++) {
        if (*s == '\n') {
            rows++;
        }
    }
    if (host) {
        sim->actions = calloc(rows, sizeof *sim->actions);
    } else {
        sim->events = calloc(rows, sizeof *sim->events);
    }
    if (host ? sim->actions == NULL : sim->events == NULL) {
        return io_error(path, "could not allocate event array");
    }
    uint64_t first = 0;
    size_t n = 0;
    while (*text != '\0') {
        if (n >= rows) {
            return io_error(path, "event array capacity exceeded");
        }
        char *line = next_line(&text);
        bool ok = host ? parse_action(o, line, first, &sim->actions[n])
                       : parse_stimulus(o, line, first, &sim->events[n]);
        if (!ok) {
            (void)fprintf(stderr, "%s:%zu: invalid, unordered or out-of-budget %s\n", path, n + 2U,
                          host ? "host action" : "pin event");
            return CLI_USAGE;
        }
        first = host ? sim->actions[n].cycle : sim->events[n].cycle;
        n++;
    }
    *count = n;
    return CLI_OK;
}

static cli_status_t load_rows(cli_sim_t *sim, bool host, size_t *count)
{
    const char *path = host ? sim->options.actions : sim->options.stimulus;
    if (path == NULL) {
        return CLI_OK;
    }
    char *text = NULL;
    cli_status_t status = cli_read(path, &text);
    if (status == CLI_OK) {
        status = parse_rows(sim, text, host, count);
    }
    free(text);
    return status;
}

static cli_status_t merge_replay(cli_sim_t *sim, pio_wire_trace_t trace, size_t *count)
{
    cli_options_t *o = &sim->options;
    o->initial_mask |= o->inputs;
    o->initial_levels |= trace.samples[0].pins & o->inputs;
    pio_wire_result_t r = pio_logic_replay(trace, o->inputs, (pio_wire_buffer_t){0});
    if (r.status != PIO_WIRE_OK || r.count > SIZE_MAX / sizeof *sim->events - *count) {
        return io_error(o->replay, "capture exceeds event capacity");
    }
    if (r.count == 0U) {
        return CLI_OK;
    }
    size_t total = r.count + *count;
    pio_stimulus_t *combined = calloc(total, sizeof *combined);
    if (combined == NULL) {
        return io_error(o->replay, "could not allocate replay events");
    }
    /* Build the replay list at the back. Merge into the free prefix so
     * order is stable without allocating another copy of a long trace. */
    pio_stimulus_t *replay = combined + *count;
    r = pio_logic_replay(trace, o->inputs, (pio_wire_buffer_t){replay, r.count, 0});
    if (r.status != PIO_WIRE_OK) {
        free(combined);
        return io_error(o->replay, "failed to convert trace");
    }
    size_t original = 0;
    size_t measured = 0;
    while (original < *count) {
        size_t i = original + measured;
        if (measured < r.count && replay[measured].cycle < sim->events[original].cycle) {
            combined[i] = replay[measured++];
        } else {
            combined[i] = sim->events[original++];
        }
    }
    free(sim->events);
    sim->events = combined;
    *count = total;
    return CLI_OK;
}

static cli_status_t load_capture(cli_sim_t *sim, size_t *count)
{
    const cli_options_t *o = &sim->options;
    char *text = NULL;
    cli_status_t status = cli_read(o->replay, &text);
    if (status != CLI_OK) {
        return status;
    }
    pio_logic_csv_t csv = pio_logic_import_csv(text, o->hz, NULL, 0);
    if (csv.status != PIO_WIRE_OK) {
        (void)fprintf(stderr, "%s:%zu: %s\n", o->replay, csv.row,
                      csv.status == PIO_WIRE_RANGE ? "conflicting samples round to the same clock"
                                                   : "invalid capture row");
        free(text);
        return CLI_USAGE;
    }
    if (((o->inputs | o->compare) & ~csv.pins) != 0U || csv.last_tick > o->cycles) {
        (void)fprintf(stderr, "%s: missing GPIO column or trace longer than --cycles\n", o->replay);
        free(text);
        return CLI_USAGE;
    }
    sim->samples = calloc(csv.count, sizeof *sim->samples);
    if (sim->samples == NULL) {
        free(text);
        return io_error(o->replay, "could not allocate sample array");
    }
    csv = pio_logic_import_csv(text, o->hz, sim->samples, csv.count);
    free(text);
    pio_wire_trace_t trace = {sim->samples, csv.count};
    if (csv.status != PIO_WIRE_OK ||
        (o->compare != 0U &&
         !pio_logic_compare_begin(&sim->comparator, trace, o->compare, o->tolerance))) {
        return io_error(o->replay, "could not initialise capture");
    }
    return o->inputs != 0U ? merge_replay(sim, trace, count) : CLI_OK;
}

cli_status_t cli_load_inputs(cli_sim_t *sim)
{
    const cli_options_t *o = &sim->options;
    size_t events = 0;
    size_t actions = 0;
    cli_status_t status = load_rows(sim, false, &events);
    if (status == CLI_OK) {
        status = load_rows(sim, true, &actions);
    }
    if (status == CLI_OK && o->replay != NULL) {
        status = load_capture(sim, &events);
    }
    if (status != CLI_OK) {
        return status;
    }
    if (!pio_sim_set_stimulus(&sim->pio, sim->events, events) ||
        !pio_host_schedule_init(&sim->schedule, &sim->pio, sim->actions, actions)) {
        (void)fprintf(stderr, "pio-sim: invalid event schedule\n");
        return CLI_USAGE;
    }
    if ((o->initial_mask | o->pull_up) != 0U) {
        for (uint8_t pin = 0; pin < PIO_SIM_NUM_PINS; pin++) {
            uint64_t bit = UINT64_C(1) << pin;
            if ((o->initial_mask & bit) != 0U) {
                pio_sim_set_pin(&sim->pio, pin, (o->initial_levels & bit) != 0U);
            }
        }
        pio_sim_sync_settle(&sim->pio);
    }
    return CLI_OK;
}
