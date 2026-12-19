/* SPDX-License-Identifier: MIT */
#include "example.h"

enum { SDA = 0, SCL = 1 };

/* Both output latches stay low. A direction bit of zero releases the line. */
static const char source[] = ".program write_address\n"
                             ".side_set 1 pindirs\n"
                             ".out 1 left\n"
                             ".in 32 left\n"
                             ".set 1\n"
                             "pull             side 0\n"
                             "mov osr, ~osr    side 0\n"
                             "set pindirs, 1   side 0 [3]\n" /* START */
                             "set x, 7         side 1 [2]\n"
                             "bitloop: out pindirs, 1 side 1 [2]\n"
                             "nop              side 0 [4]\n"
                             "jmp x-- bitloop  side 1 [2]\n"
                             "set pindirs, 0   side 1 [3]\n"
                             "nop              side 0 [4]\n"
                             "in pins, 1       side 0 [1]\n" /* ACK */
                             "set pindirs, 1   side 1 [3]\n"
                             "nop              side 0 [4]\n"
                             "set pindirs, 0   side 0 [3]\n" /* STOP */
                             "push             side 0\n";

typedef struct {
    bool scl, sda, started, stopped;
    unsigned edges;
    uint8_t address;
} target_t;

/* The target at 0x50 pulls SDA low for the ninth clock of a write. */
static void target_tick(pio_sim_t *pio, void *ctx)
{
    target_t *t = ctx;
    bool scl = pio_sim_get_pin(pio, SCL);
    bool sda = pio_sim_get_pin(pio, SDA);
    if (scl && t->scl && t->sda != sda) {
        if (sda) {
            t->stopped = true;
        } else {
            t->started = true;
        }
    }
    if (!t->scl && scl && t->started && t->edges < 9U) {
        if (t->edges < 8U) {
            t->address = (uint8_t)(((unsigned)t->address << 1U) | (sda ? 1U : 0U));
        }
        t->edges++;
    }
    if (t->scl && !scl) {
        if (t->edges == 8U && t->address == 0xA0U) {
            pio_sim_set_pin(pio, SDA, false);
        } else if (t->edges == 9U) {
            pio_sim_release_pin(pio, SDA);
        }
    }
    t->scl = scl;
    t->sda = sda;
}

static int send_address(uint8_t address, bool expect_ack)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    CHECK(example_load(&pio, 0, source));
    pio_sm_config c = pio_sim_sm_get_config(&pio, 0);
    sm_config_set_sideset_pins(&c, SCL);
    pio_sim_sm_set_config(&pio, 0, &c);
    pio_sim_pad_set_pulls(&pio, SDA, true, false);
    pio_sim_pad_set_pulls(&pio, SCL, true, false);
    target_t target = {.scl = true, .sda = true};
    pio_sim_set_device(&pio, target_tick, &target);
    pio_wire_capture_t capture;
    pio_wire_sample_t samples[40];
    CHECK(pio_wire_capture_begin(&capture, &pio, samples, 40, (1U << SCL) | (1U << SDA)));
    pio_sim_set_cycle_trace(&pio, pio_wire_capture_sample, &capture);
    CHECK(pio_sim_sm_put(&pio, 0, (uint32_t)address << 25U));
    pio_sim_sm_set_enabled(&pio, 0, true);
    (void)pio_sim_run_until_rx(&pio, 0, 160);
    uint32_t ack;
    CHECK(pio_sim_sm_get(&pio, 0, &ack) && (ack == 0) == expect_ack);
    CHECK(target.started && target.stopped && target.edges == 9);
    CHECK(target.address == ((unsigned)address << 1U));
    CHECK(pio_sim_get_pin(&pio, SDA) && pio_sim_get_pin(&pio, SCL));
    const pio_i2c_format_t format = {SCL, SDA, 6, 5, 2};
    pio_i2c_byte_t data;
    pio_wire_result_t result = pio_i2c_decode(&format, pio_wire_capture_trace(&capture), &data, 1);
    CHECK(result.status == PIO_WIRE_OK && result.count == 1);
    CHECK(data.value == target.address && data.ack == expect_ack);
    return 0;
}

int main(void)
{
    CHECK(send_address(0x50, true) == 0);
    CHECK(send_address(0x51, false) == 0);
    puts("I2C address 0x50 was acknowledged. Address 0x51 was not.");
    return 0;
}
