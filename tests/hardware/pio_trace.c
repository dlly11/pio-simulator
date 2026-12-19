/* SPDX-License-Identifier: MIT */
/* Emit host samples or compare a capture from the reference firmware. */
#include "pio.h"
#include "wave.h"

#include <stdio.h>
#include <string.h>

#if PIO_SIM_PIO_VERSION == 0
#define BOARD_NAME "pico"
#else
#define BOARD_NAME "pico2"
#endif

static bool capture_stall(pio_sim_t *pio, bool initial, uint8_t *samples)
{
    pio_sim_sm_set_enabled(pio, 1, true);
    pio_sim_run(pio, STALL_SAMPLES);
    if (pio_sim_sm_get_stall_reason(pio, 1) != PIO_STALL_RX) {
        return false;
    }
    pio_sim_sm_exec(pio, 0, pio_sim_encode_set(PIO_DST_PINS, (uint8_t)!initial));
    pio_sim_run(pio, 8);
    for (unsigned i = 0; i < STALL_SAMPLES; i++) {
        uint32_t word;
        if (!pio_sim_sm_get(pio, 1, &word)) {
            return false;
        }
        samples[i] = (uint8_t)(word & 1U);
        if (i == 0U) {
            pio_sim_tick(pio);
            pio_sim_sm_set_enabled(pio, 1, false);
        }
    }
    return true;
}

static bool capture(const char *source, trace_mode_t mode, uint8_t *samples)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    pio_program_t tx, rx;
    if (!pio_asm_assemble(source, "drive_wave", &tx) ||
        !pio_asm_assemble(source, "capture_wave", &rx)) {
        return false;
    }
    int tx_offset = pio_sim_add_program(&pio, &tx);
    int rx_offset = pio_sim_add_program(&pio, &rx);
    pio_sm_config sender, receiver;
    if (tx_offset < 0 || rx_offset < 0 ||
        !pio_asm_get_program_config(&tx, (uint8_t)tx_offset, &sender) ||
        !pio_asm_get_program_config(&rx, (uint8_t)rx_offset, &receiver)) {
        return false;
    }
    bool stalled = mode >= TRACE_RISING;
    bool initial = mode == TRACE_FALLING;
    sm_config_set_set_pins(&sender, TRACE_PIN, 1);
    if (mode == TRACE_FRACTIONAL) {
        sm_config_set_clkdiv_int_frac(&sender, 2, 128);
    }
    sm_config_set_in_pins(&receiver, TRACE_PIN);
    sm_config_set_in_shift(&receiver, false, true, stalled ? 1 : 32);
    pio_sim_sm_init(&pio, 0, (uint8_t)tx_offset, &sender);
    pio_sim_sm_init(&pio, 1, (uint8_t)rx_offset, &receiver);
    pio_sim_pads_reset_hw(&pio);
    if (!pio_sim_gpio_init(&pio, TRACE_PIN)) {
        return false;
    }
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_set(PIO_DST_PINS, (uint8_t)initial));
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, TRACE_PIN, 1, true);
    pio_sim_set_input_sync_bypass(&pio, mode == TRACE_BYPASS ? 1U << TRACE_PIN : 0U);
    pio_sim_sync_settle(&pio);
    if (stalled) {
        return capture_stall(&pio, initial, samples);
    }
    pio_sim_enable_sm_mask_in_sync(&pio, 3);
    pio_sim_run(&pio, TRACE_SAMPLES);
    uint32_t words[TRACE_WORDS];
    for (unsigned i = 0; i < TRACE_WORDS; i++) {
        if (!pio_sim_sm_get(&pio, 1, &words[i])) {
            return false;
        }
    }
    unpack_samples(samples, words);
    return true;
}

/* Independent expectations for the offline test. */
static bool expected_level(trace_mode_t mode, unsigned sample)
{
    if (mode >= TRACE_RISING) {
        return (mode == TRACE_FALLING) != (sample == STALL_SAMPLES - 1U);
    }
    unsigned latency = mode == TRACE_BYPASS ? 2U : 4U;
    if (sample < latency) {
        return false;
    }
    unsigned clocks = sample - latency + 1U;
    unsigned steps = mode == TRACE_FRACTIONAL ? (clocks * 2U) / 5U : clocks;
    if (steps == 0U) {
        return false;
    }
    unsigned phase = (steps - 1U) % 16U;
    return phase < 3U || (phase >= 7U && phase < 9U);
}

#define LINE_SIZE 128U

static bool read_line(FILE *file, char *line)
{
    size_t n = 0;
    int c = fgetc(file);
    while (c != EOF && c != '\n' && c != '\r') {
        /* A stray NUL on the UART must not hide the rest of a damaged row. */
        if (c == '\0' || n == LINE_SIZE - 1U) {
            return false;
        }
        line[n++] = (char)c;
        c = fgetc(file);
    }
    line[n] = '\0';
    if (c == '\r') {
        return fgetc(file) == '\n';
    }
    return c == '\n' || (n != 0U && !ferror(file));
}

static bool check_line(FILE *file, const char *expected)
{
    if (file == NULL) {
        return puts(expected) >= 0;
    }
    char line[LINE_SIZE];
    if (!read_line(file, line)) {
        (void)fprintf(stderr, "Trace ended or invalid line before %s\n", expected);
        return false;
    }
    if (strcmp(line, expected) != 0) {
        (void)fprintf(stderr, "Expected %s, received %s\n", expected, line);
        return false;
    }
    return true;
}

static bool valid_metadata(const char *line)
{
    const char prefix[] = "# board=" BOARD_NAME " sdk=";
    if (strncmp(line, prefix, sizeof(prefix) - 1U) != 0) {
        return false;
    }
    const char *version = line + sizeof(prefix) - 1U;
    size_t length =
        strspn(version, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-_");
    const char clock[] = " clk_sys_hz=";
    if (length == 0U || strncmp(version + length, clock, sizeof(clock) - 1U) != 0) {
        return false;
    }
    const char *hz = version + length + sizeof(clock) - 1U;
    return *hz >= '1' && *hz <= '9' && hz[strspn(hz, "0123456789")] == '\0';
}

static bool run_trace(FILE *file, const char *source, bool require_board)
{
    bool board = false;
    trace_mode_t end = TRACE_MODES;
    if (file == NULL) {
        if (puts(TRACE_HEADER) < 0) {
            return false;
        }
    } else {
        char line[LINE_SIZE];
        if (!read_line(file, line)) {
            (void)fprintf(stderr, "Missing trace header\n");
            return false;
        }
        board = valid_metadata(line);
        if (board) {
            if (!check_line(file, TRACE_HEADER)) {
                return false;
            }
        } else if (require_board || line[0] == '#') {
            (void)fprintf(stderr, "Expected board, SDK and clock metadata for " BOARD_NAME "\n");
            return false;
        } else if (strcmp(line, "mode,cycle,level") == 0) {
            end = TRACE_FRACTIONAL; /* Original two-mode captures. */
        } else if (strcmp(line, TRACE_HEADER) != 0) {
            (void)fprintf(stderr, "Invalid trace header\n");
            return false;
        }
    }
    for (trace_mode_t mode = TRACE_SYNC; mode < end; mode++) {
        uint8_t samples[TRACE_SAMPLES];
        if (!capture(source, mode, samples)) {
            (void)fprintf(stderr, "Could not simulate %s\n", trace_names[mode]);
            return false;
        }
        for (unsigned i = 0; i < trace_length(mode); i++) {
            unsigned level = samples[i];
            if (level != (unsigned)expected_level(mode, i)) {
                (void)fprintf(stderr, "Unexpected simulated level at %s sample %u\n",
                              trace_names[mode], i);
                return false;
            }
            char row[64];
            (void)snprintf(row, sizeof(row), "%s,%u,%u", trace_names[mode], i, level);
            if (!check_line(file, row)) {
                return false;
            }
        }
    }
    if (board && !check_line(file, "# end")) {
        return false;
    }
    if (file != NULL && (fgetc(file) != EOF || ferror(file))) {
        (void)fprintf(stderr, "Unexpected data after final sample\n");
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    bool require_board = argc > 1 && strcmp(argv[1], "--board") == 0;
    if ((require_board && argc != 3) || (!require_board && argc > 2)) {
        (void)fprintf(stderr, "Usage %s [--board] [capture.csv]\n", argv[0]);
        return 1;
    }
    FILE *program = fopen(WAVE_SOURCE, "rb");
    if (program == NULL) {
        perror(WAVE_SOURCE);
        return 1;
    }
    char source[1024];
    size_t n = fread(source, 1, sizeof(source) - 1U, program);
    bool complete = feof(program) && !ferror(program);
    (void)fclose(program);
    if (!complete) {
        (void)fprintf(stderr, "Expected wave.pio shorter than 1023 bytes\n");
        return 1;
    }
    source[n] = '\0';
    FILE *file = argc > 1 ? fopen(argv[argc - 1], "rb") : NULL;
    if (argc > 1 && file == NULL) {
        perror(argv[argc - 1]);
        return 1;
    }
    bool success = run_trace(file, source, require_board);
    if (file != NULL) {
        (void)fclose(file);
        if (success) {
            puts("All samples matched.");
        }
    }
    return success ? 0 : 1;
}
