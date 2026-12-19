/* SPDX-License-Identifier: MIT */
#include "pio_cli.h"

#include <stdlib.h>

static FILE *create(const char *path)
{
    FILE *file = fopen(path, "wbx");
    if (file == NULL) {
        (void)fprintf(stderr, "%s: could not create output exclusively\n", path);
    }
    return file;
}

static bool start_vcd(cli_output_t *output, const cli_options_t *o)
{
    output->vcd_file = create(o->vcd);
    return output->vcd_file != NULL &&
           pio_vcd_begin(&output->vcd, output->vcd_file, o->hz, UINT64_MAX, (uint8_t)(1U << o->sm));
}

bool cli_output_begin(cli_output_t *output, const cli_options_t *o)
{
    *output = (cli_output_t){0};
    if (o->history) {
        pio_sim_snapshot_t *buffer = NULL;
        if (o->history_count != 0U) {
            buffer = calloc(o->history_count, sizeof *buffer);
            if (buffer == NULL) {
                (void)fprintf(stderr, "pio-sim: cannot allocate waveform history\n");
                return false;
            }
        }
        (void)pio_vcd_history_init(&output->history, buffer, o->history_count);
    } else if (o->vcd != NULL && !start_vcd(output, o)) {
        output->failed = true;
        return false;
    }
    if (o->profile != NULL) {
        (void)pio_profile_init(&output->profile, o->sm);
        output->profile_file = create(o->profile);
        if (output->profile_file == NULL) {
            output->failed = true;
            return false;
        }
    }
    return true;
}

bool cli_output_sample(cli_output_t *output, const cli_options_t *o,
                       const pio_sim_snapshot_t *snapshot, bool trigger)
{
    if (o->vcd == NULL) {
        return true;
    }
    if (!o->history) {
        output->failed = !pio_vcd_write(&output->vcd, snapshot);
    } else if (trigger && output->history.writer == NULL) {
        output->failed = !start_vcd(output, o) ||
                         !pio_vcd_history_trigger(&output->history, &output->vcd, snapshot);
    } else {
        output->failed = !pio_vcd_history_push(&output->history, snapshot);
    }
    return !output->failed;
}

static bool finish(FILE *stream, const char *path, bool complete)
{
    if (fflush(stream) != 0 || ferror(stream)) {
        complete = false;
    }
    if (fclose(stream) != 0) {
        complete = false;
    }
    if (!complete) {
        (void)fprintf(stderr, "%s: incomplete output\n", path);
    }
    return complete;
}

bool cli_output_end(cli_output_t *output, const cli_options_t *o)
{
    bool ok = !output->failed;
    if (output->vcd_file != NULL) {
        bool written = pio_vcd_end(&output->vcd);
        if (!finish(output->vcd_file, o->vcd, written && !output->failed)) {
            ok = false;
        }
    }
    if (output->profile_file != NULL) {
        bool written = pio_profile_write_csv(&output->profile, output->profile_file);
        if (!finish(output->profile_file, o->profile, written)) {
            ok = false;
        }
    }
    free(output->history.buffer);
    return ok;
}
