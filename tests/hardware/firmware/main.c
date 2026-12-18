/* SPDX-License-Identifier: MIT */
#include "hardware/pio.h"
#include "pico/stdlib.h"
#include "wave.h"
#include "wave.pio.h"

#include <stdio.h>

static bool capture(PIO pio, uint tx, uint rx, bool bypass, uint32_t *words)
{
    pio_set_sm_mask_enabled(pio, 3, false);
    pio_sm_config sender = drive_wave_program_get_default_config(tx);
    sm_config_set_set_pins(&sender, TRACE_PIN, 1);
    pio_sm_config receiver = capture_wave_program_get_default_config(rx);
    sm_config_set_in_pins(&receiver, TRACE_PIN);
    sm_config_set_in_shift(&receiver, false, true, 32);
    if (pio_sm_init(pio, 0, tx, &sender) != PICO_OK ||
        pio_sm_init(pio, 1, rx, &receiver) != PICO_OK) {
        return false;
    }

    uint32_t mask = 1U << TRACE_PIN;
    pio_sm_set_pins_with_mask(pio, 0, 0, mask);
    if (pio_sm_set_consecutive_pindirs(pio, 0, TRACE_PIN, 1, true) != PICO_OK) {
        return false;
    }
    hw_write_masked(&pio->input_sync_bypass, bypass ? mask : 0, mask);
    sleep_us(10);
    pio_enable_sm_mask_in_sync(pio, 3);
    absolute_time_t timeout = make_timeout_time_ms(10);
    for (unsigned i = 0; i < TRACE_WORDS; i++) {
        while (pio_sm_is_rx_fifo_empty(pio, 1)) {
            if (time_reached(timeout)) {
                pio_set_sm_mask_enabled(pio, 3, false);
                return false;
            }
        }
        words[i] = pio_sm_get(pio, 1);
    }
    pio_set_sm_mask_enabled(pio, 3, false);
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
    uint32_t words[2][TRACE_WORDS];
    if (tx < 0 || rx < 0 || !capture(pio, (uint)tx, (uint)rx, false, words[0]) ||
        !capture(pio, (uint)tx, (uint)rx, true, words[1])) {
        puts("Capture failed");
        return 1;
    }
    puts("mode,cycle,level");
    for (unsigned mode = 0; mode < 2; mode++) {
        for (unsigned i = 0; i < TRACE_SAMPLES; i++) {
            printf("%s,%u,%u\n", mode ? "bypass" : "sync", i, trace_bit(words[mode], i));
        }
    }
    stdio_flush();
    return 0;
}
