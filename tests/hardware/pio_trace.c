/* SPDX-License-Identifier: MIT */
/* Generate a simulator trace or check a UART capture against it. */
#include "pio.h"
#include "wave.h"

#include <stdio.h>
#include <string.h>

static bool capture(const char *source, bool bypass, uint32_t *words)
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
    sm_config_set_set_pins(&sender, TRACE_PIN, 1);
    sm_config_set_in_pins(&receiver, TRACE_PIN);
    sm_config_set_in_shift(&receiver, false, true, 32);
    pio_sim_sm_init(&pio, 0, (uint8_t)tx_offset, &sender);
    pio_sim_sm_init(&pio, 1, (uint8_t)rx_offset, &receiver);
    pio_sim_pads_reset_hw(&pio);
    if (!pio_sim_gpio_init(&pio, TRACE_PIN)) {
        return false;
    }
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, TRACE_PIN, 1, true);
    pio_sim_set_input_sync_bypass(&pio, bypass ? 1U << TRACE_PIN : 0U);
    pio_sim_sync_settle(&pio);
    pio_sim_enable_sm_mask_in_sync(&pio, 3);
    pio_sim_run(&pio, TRACE_SAMPLES);
    for (unsigned i = 0; i < TRACE_WORDS; i++) {
        if (!pio_sim_sm_get(&pio, 1, &words[i])) {
            return false;
        }
    }
    return true;
}

static bool check_line(FILE *file, const char *expected)
{
    if (file == NULL) {
        return puts(expected) >= 0;
    }
    char line[96];
    if (fgets(line, sizeof(line), file) == NULL) {
        (void)fprintf(stderr, "Trace ended before %s\n", expected);
        return false;
    }
    char *newline = strpbrk(line, "\r\n");
    if (newline != NULL) {
        *newline = '\0';
    }
    if (strcmp(line, expected) != 0) {
        (void)fprintf(stderr, "Expected %s, received %s\n", expected, line);
        return false;
    }
    return true;
}

static bool run_trace(FILE *file, const char *source)
{
    if (!check_line(file, "mode,cycle,level")) {
        return false;
    }
    for (unsigned mode = 0; mode < 2; mode++) {
        uint32_t words[TRACE_WORDS];
        if (!capture(source, mode != 0, words)) {
            (void)fprintf(stderr, "Could not simulate wave.pio\n");
            return false;
        }
        unsigned latency = mode ? 2U : 4U;
        for (unsigned i = 0; i < TRACE_SAMPLES; i++) {
            unsigned level = trace_bit(words, i);
            unsigned phase = (i - latency) % 16U;
            bool expected = i >= latency && (phase < 3U || (phase >= 7U && phase < 9U));
            if (level != (unsigned)expected) {
                (void)fprintf(stderr, "Unexpected simulated level at sample %u in mode %u\n", i,
                              mode);
                return false;
            }
            char row[64];
            (void)snprintf(row, sizeof(row), "%s,%u,%u", mode ? "bypass" : "sync", i, level);
            if (!check_line(file, row)) {
                return false;
            }
        }
    }
    if (file != NULL && (fgetc(file) != EOF || ferror(file))) {
        (void)fprintf(stderr, "Unexpected data after final sample\n");
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        (void)fprintf(stderr, "Usage %s [capture.csv]\n", argv[0]);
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
    FILE *file = argc == 2 ? fopen(argv[1], "r") : NULL;
    if (argc == 2 && file == NULL) {
        perror(argv[1]);
        return 1;
    }
    bool success = run_trace(file, source);
    if (file != NULL) {
        (void)fclose(file);
        if (success) {
            puts("Both modes matched all 128 samples.");
        }
    }
    return success ? 0 : 1;
}
