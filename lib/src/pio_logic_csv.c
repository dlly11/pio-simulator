/* SPDX-License-Identifier: MIT */
#include "pio_clk_internal.h"
#include "pio_logic.h"

#include <string.h>

enum { FIELD_SIZE = 64 };

typedef struct {
    uint64_t magnitude;
    bool negative;
} timestamp_t;

typedef struct {
    uint8_t pins[PIO_SIM_NUM_PINS];
    unsigned columns;
    unsigned decimals;
    timestamp_t origin;
    uint64_t previous;
    uint64_t levels;
} csv_state_t;

static bool field(const char **cursor, char *text, bool *more)
{
    const char *start = *cursor;
    const char *end = start + strcspn(start, ",\r\n");
    *more = *end == ',';
    *cursor = end;
    if (**cursor == '\r') {
        (*cursor)++;
        if (**cursor != '\n') {
            return false;
        }
    }
    if (**cursor != '\0') {
        (*cursor)++;
    }
    while (start < end && (*start == ' ' || *start == '\t')) {
        start++;
    }
    while (start < end && (end[-1] == ' ' || end[-1] == '\t')) {
        end--;
    }
    if (end - start >= 2 && *start == '"' && end[-1] == '"') {
        start++;
        end--;
    }
    size_t length = (size_t)(end - start);
    if (length == 0U || length >= FIELD_SIZE) {
        return false;
    }
    (void)memcpy(text, start, length);
    text[length] = '\0';
    return true;
}

static bool digit(char c) { return c >= '0' && c <= '9'; }

static bool decimal(const char *s, uint64_t *value)
{
    uint64_t v = 0;
    if (*s == '\0') {
        return false;
    }
    for (; *s != '\0'; s++) {
        if (!digit(*s) || v > (UINT64_MAX - (unsigned)(*s - '0')) / 10U) {
            return false;
        }
        v = (v * 10U) + (unsigned)(*s - '0');
    }
    *value = v;
    return true;
}

static bool pin_name(const char *s, uint8_t *pin)
{
    if (strncmp(s, "Channel ", 8) == 0) {
        s += 8;
    } else if (strncmp(s, "gpio", 4) == 0 || strncmp(s, "GPIO", 4) == 0) {
        s += 4;
        if (*s == ' ') {
            s++;
        }
    } else if (*s == 'D') {
        s++;
    } else {
        return false;
    }
    uint64_t value;
    if (!decimal(s, &value) || value >= PIO_SIM_NUM_PINS) {
        return false;
    }
    *pin = (uint8_t)value;
    return true;
}

static bool header(const char **cursor, csv_state_t *state, pio_logic_csv_t *result)
{
    char name[FIELD_SIZE];
    bool more;
    if (!field(cursor, name, &more) || !more) {
        return false;
    }
    if (strcmp(name, "Time [s]") == 0) {
        state->decimals = 12;
    } else if (strcmp(name, "Time [ms]") == 0) {
        state->decimals = 9;
    } else if (strcmp(name, "Time [us]") == 0) {
        state->decimals = 6;
    } else if (strcmp(name, "Time [ns]") == 0) {
        state->decimals = 3;
    } else if (strcmp(name, "cycle") != 0) {
        return false;
    }
    while (more) {
        uint8_t pin;
        if (!field(cursor, name, &more) || !pin_name(name, &pin) ||
            (result->pins & (UINT64_C(1) << pin)) != 0U) {
            return false;
        }
        state->pins[state->columns++] = pin;
        result->pins |= UINT64_C(1) << pin;
    }
    return true;
}

/* Use picoseconds for the absolute timestamps. No floating point or locale
 * dependence. A negative pre-trigger time is relative to the first row. */
static bool timestamp(const char *s, unsigned decimals, timestamp_t *out)
{
    *out = (timestamp_t){0};
    if (decimals == 0U) {
        return decimal(s, &out->magnitude);
    }
    if (*s == '-' || *s == '+') {
        out->negative = *s == '-';
        s++;
    }
    char digits[FIELD_SIZE];
    size_t count = 0;
    int power = (int)decimals;
    bool point = false;
    while (digit(*s) || (!point && *s == '.')) {
        if (*s == '.') {
            point = true;
        } else {
            digits[count++] = *s;
            if (point) {
                power--;
            }
        }
        s++;
    }
    if (*s == 'e' || *s == 'E') {
        s++;
        bool negative = *s == '-';
        if (negative || *s == '+') {
            s++;
        }
        uint64_t exponent;
        if (!decimal(s, &exponent) || exponent > FIELD_SIZE) {
            return false;
        }
        power += negative ? -(int)exponent : (int)exponent;
    } else if (*s != '\0') {
        return false;
    }
    /* Remove redundant decimal places before the integer conversion.
     * A padded coefficient can overflow even for a valid time in ps. */
    while (power < 0 && count > 1U && digits[count - 1U] == '0') {
        count--;
        power++;
    }
    digits[count] = '\0';
    uint64_t value;
    if (!decimal(digits, &value)) {
        return false;
    }
    while (power > 0 && value <= UINT64_MAX / 10U) {
        value *= 10U;
        power--;
    }
    out->magnitude = value;
    out->negative = out->negative && value != 0U;
    return value == 0U || power == 0;
}

static bool elapsed(timestamp_t first, timestamp_t now, uint64_t *delta)
{
    if (first.negative != now.negative) {
        if (now.negative || now.magnitude > UINT64_MAX - first.magnitude) {
            return false;
        }
        *delta = first.magnitude + now.magnitude;
        return true;
    }
    uint64_t larger = first.negative ? first.magnitude : now.magnitude;
    uint64_t smaller = first.negative ? now.magnitude : first.magnitude;
    if (larger < smaller) {
        return false;
    }
    *delta = larger - smaller;
    return true;
}

static bool row_data(const char **cursor, csv_state_t *state, size_t index, uint64_t *delta,
                     uint64_t *levels)
{
    char cell[FIELD_SIZE];
    bool more;
    timestamp_t now;
    if (!field(cursor, cell, &more) || !timestamp(cell, state->decimals, &now)) {
        return false;
    }
    if (index == 0U) {
        state->origin = now;
    }
    if (!elapsed(state->origin, now, delta) || (index != 0U && *delta <= state->previous)) {
        return false;
    }
    state->previous = *delta;
    *levels = 0;
    for (unsigned i = 0; i < state->columns; i++) {
        if (!more || !field(cursor, cell, &more) || cell[1] != '\0' ||
            (cell[0] != '0' && cell[0] != '1')) {
            return false;
        }
        if (cell[0] == '1') {
            *levels |= UINT64_C(1) << state->pins[i];
        }
    }
    return !more;
}

static pio_logic_csv_t parse(const char *text, uint32_t hz, pio_wire_sample_t *out)
{
    csv_state_t state = {0};
    pio_logic_csv_t result = {.row = 1};
    if (text == NULL || !header(&text, &state, &result) || (state.decimals != 0U && hz == 0U)) {
        return (pio_logic_csv_t){.status = PIO_WIRE_INVALID, .row = 1};
    }
    while (*text != '\0') {
        result.row++;
        uint64_t delta;
        uint64_t levels;
        if (!row_data(&text, &state, result.count, &delta, &levels)) {
            return (pio_logic_csv_t){.status = PIO_WIRE_INVALID, .row = result.row};
        }
        uint64_t tick = state.decimals == 0U ? delta : pio_clk_ps_to_ticks(delta, hz);
        if (result.count != 0U && tick == result.last_tick) {
            if (levels != state.levels) {
                return (pio_logic_csv_t){.status = PIO_WIRE_RANGE, .row = result.row};
            }
            continue;
        }
        if (out != NULL) {
            out[result.count] = (pio_wire_sample_t){tick, levels};
        }
        result.count++;
        result.last_tick = tick;
        state.levels = levels;
    }
    if (result.count == 0U) {
        return (pio_logic_csv_t){.status = PIO_WIRE_INVALID, .row = 2};
    }
    result.row = 0;
    return result;
}

pio_logic_csv_t pio_logic_import_csv(const char *text, uint32_t hz, pio_wire_sample_t *samples,
                                     size_t capacity)
{
    if (samples == NULL && capacity != 0U) {
        return (pio_logic_csv_t){.status = PIO_WIRE_INVALID};
    }
    pio_logic_csv_t result = parse(text, hz, NULL);
    if (samples == NULL || result.status != PIO_WIRE_OK) {
        return result;
    }
    if (capacity < result.count) {
        result.status = PIO_WIRE_NO_SPACE;
        return result;
    }
    return parse(text, hz, samples);
}
