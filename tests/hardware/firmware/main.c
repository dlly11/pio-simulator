/* SPDX-License-Identifier: MIT */
#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "pico/stdlib.h"
#include "pico/version.h"
#include "wave.h"
#include "wave.pio.h"

#include <stdio.h>

static bool capture_stall(PIO pio, bool initial, uint8_t *samples)
{
    const uint32_t stall = 1u << (PIO_FDEBUG_RXSTALL_LSB + 1u);
    pio->fdebug = stall;
    pio_sm_set_enabled(pio, 1, true);
    absolute_time_t timeout = make_timeout_time_ms(10);
    while (!(pio->fdebug & stall)) {
        if (time_reached(timeout)) {
            return false;
        }
    }

    /* The fifth IN is waiting for FIFO space. Change the input and let the
     * synchroniser settle before a single read releases the stall. */
    pio_sm_exec(pio, 0, pio_encode_set(pio_pins, !initial));
    sleep_us(10);
    samples[0] = pio_sm_get(pio, 1) & 1u;
    while (!pio_sm_is_rx_fifo_full(pio, 1)) {
        if (time_reached(timeout)) {
            return false;
        }
    }
    pio_sm_set_enabled(pio, 1, false);
    for (unsigned i = 1; i < STALL_SAMPLES; i++) {
        samples[i] = pio_sm_get(pio, 1) & 1u;
    }
    return true;
}

static bool capture(PIO pio, uint tx, uint rx, trace_mode_t mode, uint8_t *samples)
{
    bool stalled = mode >= TRACE_RISING;
    bool initial = mode == TRACE_FALLING;
    pio_sm_config sender = drive_wave_program_get_default_config(tx);
    sm_config_set_set_pins(&sender, TRACE_PIN, 1);
    if (mode == TRACE_FRACTIONAL) {
        sm_config_set_clkdiv_int_frac(&sender, 2, 128);
    }
    pio_sm_config receiver = capture_wave_program_get_default_config(rx);
    sm_config_set_in_pins(&receiver, TRACE_PIN);
    sm_config_set_in_shift(&receiver, false, true, stalled ? 1 : 32);
    if (pio_sm_init(pio, 0, tx, &sender) != PICO_OK ||
        pio_sm_init(pio, 1, rx, &receiver) != PICO_OK) {
        return false;
    }

    uint32_t mask = 1U << TRACE_PIN;
    pio_sm_exec(pio, 0, pio_encode_set(pio_pins, initial));
    if (pio_sm_set_consecutive_pindirs(pio, 0, TRACE_PIN, 1, true) != PICO_OK) {
        return false;
    }
    hw_write_masked(&pio->input_sync_bypass, mode == TRACE_BYPASS ? mask : 0, mask);
    sleep_us(10);
    if (stalled) {
        return capture_stall(pio, initial, samples);
    }

    uint32_t words[TRACE_WORDS];
    pio_enable_sm_mask_in_sync(pio, 3);
    absolute_time_t timeout = make_timeout_time_ms(10);
    while (!pio_sm_is_rx_fifo_full(pio, 1)) {
        if (time_reached(timeout)) {
            return false;
        }
    }
    pio_set_sm_mask_enabled(pio, 3, false);
    for (unsigned i = 0; i < TRACE_WORDS; i++) {
        words[i] = pio_sm_get(pio, 1);
    }
    unpack_samples(samples, words);
    return true;
}

int main(void)
{
    stdio_init_all();
    PIO pio = pio0;
    pio_sm_claim(pio, 0);
    pio_sm_claim(pio, 1);
    pio_gpio_init(pio, TRACE_PIN);
    int tx = pio_add_program(pio, &drive_wave_program);
    int rx = pio_add_program(pio, &capture_wave_program);
    uint8_t samples[TRACE_SAMPLES];
    printf("# board=%s sdk=%s clk_sys_hz=%lu\n", PICO_BOARD, PICO_SDK_VERSION_STRING,
           (unsigned long)clock_get_hz(clk_sys));
    puts(TRACE_HEADER);
    for (trace_mode_t mode = TRACE_SYNC; mode < TRACE_MODES; mode++) {
        if (tx < 0 || rx < 0 || !capture(pio, (uint)tx, (uint)rx, mode, samples)) {
            pio_set_sm_mask_enabled(pio, 3, false);
            printf("Capture failed in %s\n", trace_names[mode]);
            return 1;
        }
        for (unsigned i = 0; i < trace_length(mode); i++) {
            printf("%s,%u,%u\n", trace_names[mode], i, (unsigned)samples[i]);
        }
    }
    puts("# end");
    stdio_flush();
    return 0;
}
