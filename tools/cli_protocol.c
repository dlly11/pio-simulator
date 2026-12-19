/* SPDX-License-Identifier: MIT */
#include "pio_cli.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t value;
    bool ack;
} item_t;

typedef struct cli_protocol_check {
    cli_protocol_kind_t kind;
    union {
        pio_uart_format_t uart;
        pio_spi_format_t spi;
        pio_i2c_format_t i2c;
        pio_ws2812_format_t ws;
    } format;
    size_t count;
    item_t *expected;
    void *decoded;
} check_t;

static const char *const names[] = {"UART", "SPI", "I2C", "WS2812"};

/* Split a private copy, preserving empty fields for validation. */
static char *field(char **cursor)
{
    char *part = *cursor;
    char *comma = strchr(part, ',');
    if (comma == NULL) {
        *cursor = NULL;
    } else {
        *comma = '\0';
        *cursor = comma + 1;
    }
    return part;
}

static bool parse_header(check_t *check, char **cursor)
{
    static const unsigned lengths[] = {2, 4, 4, 5};
    uint64_t v[5] = {0};
    for (unsigned i = 0; i < lengths[check->kind]; i++) {
        if (!cli_number(field(cursor), UINT32_MAX, &v[i]) || *cursor == NULL) {
            return false;
        }
    }
    if (v[0] >= PIO_SIM_NUM_PINS) {
        return false;
    }
    uint8_t first = (uint8_t)v[0];
    switch (check->kind) {
    case CLI_UART:
        check->format.uart = (pio_uart_format_t){first, (uint32_t)v[1], 0};
        break;
    case CLI_SPI:
        if (v[1] >= PIO_SIM_NUM_PINS || v[2] > 3U) {
            return false;
        }
        check->format.spi = (pio_spi_format_t){first, (uint8_t)v[1],  UINT8_MAX, (uint8_t)v[2],
                                               false, (uint32_t)v[3], 0};
        break;
    case CLI_I2C:
        if (v[1] >= PIO_SIM_NUM_PINS) {
            return false;
        }
        check->format.i2c =
            (pio_i2c_format_t){first, (uint8_t)v[1], (uint32_t)v[2], (uint32_t)v[3], 0};
        break;
    case CLI_WS2812:
        check->format.ws = (pio_ws2812_format_t){first,          (uint32_t)v[1], (uint32_t)v[2],
                                                 (uint32_t)v[3], (uint32_t)v[4], 0};
        break;
    }
    return true;
}

static bool parse_item(cli_protocol_kind_t kind, char *part, item_t *item)
{
    if (kind == CLI_I2C) {
        char *ack = strchr(part, ':');
        if (ack == NULL) {
            return false;
        }
        *ack++ = '\0';
        if (strcmp(ack, "ack") == 0 || strcmp(ack, "ACK") == 0) {
            item->ack = true;
        } else if (strcmp(ack, "nack") != 0 && strcmp(ack, "NACK") != 0) {
            return false;
        }
    }
    uint64_t value;
    if (!cli_number(part, kind == CLI_WS2812 ? 0xFFFFFFU : UINT8_MAX, &value)) {
        return false;
    }
    item->value = (uint32_t)value;
    return true;
}

static bool parse_data(check_t *check, char *cursor, size_t capacity)
{
    bool options = false;
    uint64_t tolerance = 0;
    bool have_tolerance = false;
    while (cursor != NULL) {
        char *part = field(&cursor);
        if (strncmp(part, "tol=", 4) == 0) {
            if (have_tolerance || !cli_number(part + 4, UINT32_MAX, &tolerance)) {
                return false;
            }
            have_tolerance = true;
        } else if (check->kind == CLI_SPI && strncmp(part, "cs=", 3) == 0) {
            uint64_t pin;
            if (check->format.spi.select_pin != UINT8_MAX ||
                !cli_number(part + 3, PIO_SIM_NUM_PINS - 1U, &pin)) {
                return false;
            }
            check->format.spi.select_pin = (uint8_t)pin;
        } else if (check->kind == CLI_SPI && strcmp(part, "lsb") == 0) {
            if (check->format.spi.lsb_first) {
                return false;
            }
            check->format.spi.lsb_first = true;
        } else {
            if (options || check->count >= capacity ||
                !parse_item(check->kind, part, &check->expected[check->count])) {
                return false;
            }
            check->count++;
            continue;
        }
        options = true;
    }
    if (check->count == 0U) {
        return false;
    }
    switch (check->kind) {
    case CLI_UART:
        check->format.uart.tolerance = (uint32_t)tolerance;
        return pio_uart_format_is_valid(&check->format.uart);
    case CLI_SPI:
        check->format.spi.tolerance = (uint32_t)tolerance;
        return pio_spi_format_is_valid(&check->format.spi);
    case CLI_I2C:
        check->format.i2c.tolerance = (uint32_t)tolerance;
        return pio_i2c_format_is_valid(&check->format.i2c);
    case CLI_WS2812:
        check->format.ws.tolerance = (uint32_t)tolerance;
        return pio_ws2812_format_is_valid(&check->format.ws);
    }
    return false;
}

static cli_status_t parse(check_t *check, char *text)
{
    if (!parse_header(check, &text)) {
        return CLI_USAGE;
    }
    size_t fields = 1;
    for (const char *s = text; *s != '\0'; s++) {
        if (*s == ',') {
            fields++;
        }
    }
    check->expected = calloc(fields, sizeof *check->expected);
    if (check->expected == NULL) {
        return CLI_IO;
    }
    if (!parse_data(check, text, fields)) {
        return CLI_USAGE;
    }
    static const size_t sizes[] = {sizeof(uint8_t), sizeof(uint8_t), sizeof(pio_i2c_byte_t),
                                   sizeof(uint32_t)};
    check->decoded = calloc(check->count, sizes[check->kind]);
    return check->decoded == NULL ? CLI_IO : CLI_OK;
}

cli_status_t cli_protocol_add(cli_protocols_t *p, cli_protocol_kind_t kind, const char *arg)
{
    if (p->count >= SIZE_MAX / sizeof *p->checks) {
        return CLI_IO;
    }
    size_t bytes = strlen(arg) + 1U;
    char *copy = malloc(bytes);
    if (copy == NULL) {
        return CLI_IO;
    }
    (void)memcpy(copy, arg, bytes);
    check_t check = {.kind = kind};
    cli_status_t status = parse(&check, copy);
    free(copy);
    if (status == CLI_OK) {
        check_t *checks = realloc(p->checks, (p->count + 1U) * sizeof *checks);
        if (checks != NULL) {
            p->checks = checks;
            checks[p->count++] = check;
            return CLI_OK;
        }
        status = CLI_IO;
    }
    free(check.expected);
    free(check.decoded);
    return status;
}

void cli_protocol_free(cli_protocols_t *p)
{
    for (size_t i = 0; i < p->count; i++) {
        free(p->checks[i].expected);
        free(p->checks[i].decoded);
    }
    free(p->checks);
    free(p->capture.samples);
}

static uint64_t pin_bit(uint8_t pin) { return UINT64_C(1) << pin; }

static uint64_t pins(const check_t *c)
{
    switch (c->kind) {
    case CLI_UART:
        return pin_bit(c->format.uart.pin);
    case CLI_SPI: {
        const pio_spi_format_t *s = &c->format.spi;
        return pin_bit(s->clock_pin) | pin_bit(s->data_pin) |
               (s->select_pin == UINT8_MAX ? 0U : pin_bit(s->select_pin));
    }
    case CLI_I2C:
        return pin_bit(c->format.i2c.clock_pin) | pin_bit(c->format.i2c.data_pin);
    case CLI_WS2812:
        return pin_bit(c->format.ws.pin);
    }
    return 0;
}

/* All decoders can share one change-only trace. Exclude unrelated GPIOs
 * and grow with the number of transitions, independently of --cycles. */
bool cli_protocol_begin(cli_protocols_t *p, const pio_sim_t *pio)
{
    if (p->count == 0U) {
        return true;
    }
    uint64_t mask = 0;
    for (size_t i = 0; i < p->count; i++) {
        mask |= pins(&p->checks[i]);
    }
    size_t initial = 64;
    pio_wire_sample_t *samples = calloc(initial, sizeof *samples);
    if (!pio_wire_capture_begin(&p->capture, pio, samples, initial, mask)) {
        free(samples);
        return false;
    }
    return true;
}

bool cli_protocol_sample(cli_protocols_t *p, const pio_sim_snapshot_t *sample)
{
    pio_wire_capture_t *c = &p->capture;
    if (c->count == c->capacity) {
        if (c->capacity > SIZE_MAX / sizeof *c->samples / 2U) {
            return false;
        }
        size_t capacity = c->capacity * 2U;
        pio_wire_sample_t *larger = realloc(c->samples, capacity * sizeof *larger);
        if (larger == NULL) {
            return false;
        }
        c->samples = larger;
        c->capacity = capacity;
    }
    pio_wire_capture_sample(sample, c);
    return !c->failed;
}

static pio_wire_result_t decode(const check_t *c, pio_wire_trace_t trace)
{
    switch (c->kind) {
    case CLI_UART:
        return pio_uart_decode(&c->format.uart, trace, c->decoded, c->count);
    case CLI_SPI:
        return pio_spi_decode(&c->format.spi, trace, c->decoded, c->count);
    case CLI_I2C:
        return pio_i2c_decode(&c->format.i2c, trace, c->decoded, c->count);
    case CLI_WS2812:
        return pio_ws2812_decode(&c->format.ws, trace, c->decoded, c->count);
    }
    return (pio_wire_result_t){.status = PIO_WIRE_INVALID};
}

static item_t decoded_item(const check_t *c, size_t i)
{
    if (c->kind == CLI_I2C) {
        const pio_i2c_byte_t *data = c->decoded;
        return (item_t){data[i].value, data[i].ack};
    }
    if (c->kind == CLI_WS2812) {
        const uint32_t *data = c->decoded;
        return (item_t){data[i], false};
    }
    const uint8_t *data = c->decoded;
    return (item_t){data[i], false};
}

static void print_item(FILE *stream, cli_protocol_kind_t kind, item_t item)
{
    (void)fprintf(stream, "0x%0*" PRIX32, kind == CLI_WS2812 ? 6 : 2, item.value);
    if (kind == CLI_I2C) {
        (void)fputs(item.ack ? " ACK" : " NACK", stream);
    }
}

static void print_signal(FILE *stream, const check_t *c)
{
    switch (c->kind) {
    case CLI_UART:
        (void)fprintf(stream, "GPIO %u", c->format.uart.pin);
        break;
    case CLI_SPI:
        (void)fprintf(stream, "SCK %u DATA %u", c->format.spi.clock_pin, c->format.spi.data_pin);
        if (c->format.spi.select_pin != UINT8_MAX) {
            (void)fprintf(stream, " CS %u", c->format.spi.select_pin);
        }
        break;
    case CLI_I2C:
        (void)fprintf(stream, "SCL %u SDA %u", c->format.i2c.clock_pin, c->format.i2c.data_pin);
        break;
    case CLI_WS2812:
        (void)fprintf(stream, "GPIO %u", c->format.ws.pin);
        break;
    }
    (void)fprintf(stream, "  %s", names[c->kind]);
}

static void report_decode_error(FILE *stream, pio_wire_result_t r)
{
    const char *reason = "invalid trace";
    if (r.status == PIO_WIRE_INCOMPLETE) {
        reason = "incomplete frame";
    } else if (r.status == PIO_WIRE_TIMING) {
        reason = "timing error";
    } else if (r.status == PIO_WIRE_FRAMING) {
        reason = "framing error";
    }
    (void)fprintf(stream, " %s at clock %" PRIu64, reason, r.tick);
    if (r.item != SIZE_MAX) {
        (void)fprintf(stream, ", item %zu", r.item);
    }
    if (r.bit != UINT8_MAX) {
        (void)fprintf(stream, ", bit %u", r.bit);
    }
    if (r.status == PIO_WIRE_TIMING) {
        (void)fprintf(stream, ", expected %" PRIu64 "..%" PRIu64 " clocks, got %" PRIu64, r.minimum,
                      r.maximum, r.measured);
    }
    (void)fputc('\n', stream);
}

static bool check_signal(const check_t *c, pio_wire_trace_t trace, bool preview)
{
    FILE *stream = preview ? stdout : stderr;
    pio_wire_result_t r = decode(c, trace);
    if (r.status != PIO_WIRE_OK && r.status != PIO_WIRE_NO_SPACE) {
        print_signal(stream, c);
        report_decode_error(stream, r);
        return false;
    }
    if (preview && r.status == PIO_WIRE_OK) {
        print_signal(stream, c);
        for (size_t i = 0; i < r.count; i++) {
            (void)fputc(' ', stream);
            print_item(stream, c->kind, decoded_item(c, i));
        }
        (void)fputc('\n', stream);
    }
    const char *unit = c->kind == CLI_WS2812 ? "pixel" : "byte";
    if (r.count != c->count) {
        print_signal(stream, c);
        (void)fprintf(stream, " expected %zu %s%s, got %zu\n", c->count, unit,
                      c->count == 1U ? "" : "s", r.count);
        return false;
    }
    for (size_t i = 0; i < c->count; i++) {
        item_t actual = decoded_item(c, i);
        item_t expected = c->expected[i];
        if (actual.value != expected.value || actual.ack != expected.ack) {
            print_signal(stream, c);
            (void)fprintf(stream, " %s %zu expected ", unit, i);
            print_item(stream, c->kind, expected);
            (void)fputs(", got ", stream);
            print_item(stream, c->kind, actual);
            (void)fputc('\n', stream);
            return false;
        }
    }
    return true;
}

bool cli_protocol_check(const cli_protocols_t *p, bool preview)
{
    pio_wire_trace_t trace = pio_wire_capture_trace(&p->capture);
    bool match = true;
    for (size_t i = 0; i < p->count; i++) {
        if (!check_signal(&p->checks[i], trace, preview)) {
            match = false;
        }
    }
    return match;
}
