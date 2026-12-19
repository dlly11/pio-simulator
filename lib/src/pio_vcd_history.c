/* SPDX-License-Identifier: MIT */
#include "pio_vcd.h"

bool pio_vcd_history_init(pio_vcd_history_t *history, pio_sim_snapshot_t *buffer, size_t capacity)
{
    if (history == NULL || (buffer == NULL && capacity != 0U) ||
        capacity > SIZE_MAX / sizeof *buffer) {
        return false;
    }
    *history = (pio_vcd_history_t){.buffer = buffer, .capacity = capacity};
    return true;
}

static bool after_last(const pio_vcd_history_t *history, const pio_sim_snapshot_t *sample)
{
    if (history->count == 0U) {
        return true;
    }
    size_t end = history->next == 0U ? history->capacity : history->next;
    return sample->cycle > history->buffer[end - 1U].cycle;
}

bool pio_vcd_history_push(pio_vcd_history_t *history, const pio_sim_snapshot_t *sample)
{
    if (history == NULL || sample == NULL) {
        return false;
    }
    if (history->writer != NULL) {
        return pio_vcd_write(history->writer, sample);
    }
    if (!after_last(history, sample)) {
        return false;
    }
    if (history->capacity != 0U) {
        history->buffer[history->next] = *sample;
        history->next = (history->next + 1U) % history->capacity;
        if (history->count < history->capacity) {
            history->count++;
        }
    }
    return true;
}

bool pio_vcd_history_trigger(pio_vcd_history_t *history, pio_vcd_t *writer,
                             const pio_sim_snapshot_t *sample)
{
    if (history == NULL || writer == NULL || writer->stream == NULL || writer->started ||
        history->writer != NULL || sample == NULL || !after_last(history, sample)) {
        return false;
    }
    size_t index = history->count == history->capacity ? history->next : 0;
    for (size_t i = 0; i < history->count; i++) {
        if (!pio_vcd_write(writer, &history->buffer[index])) {
            return false;
        }
        index = (index + 1U) % history->capacity;
    }
    if (!pio_vcd_write(writer, sample)) {
        return false;
    }
    history->writer = writer;
    return true;
}
