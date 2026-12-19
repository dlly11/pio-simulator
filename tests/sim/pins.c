/* SPDX-License-Identifier: MIT */
#include "fixture.h"

static void test_set_pins_drives_pads(void)
{
    /* SET pins maps to set_base..+count. */
    sm_config_set_set_pins(&cfg, 4, 3);                      /* pins 4,5,6 */
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 4, 3, true); /* drive them as outputs */
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_PINS, 0x5)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 4));  /* bit0 = 1 */
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 5)); /* bit1 = 0 */
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 6));  /* bit2 = 1 */
}

static void test_set_pindirs(void)
{
    sm_config_set_set_pins(&cfg, 8, 2);
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_PINDIRS, 0x1)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 8));
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 9));
}

static void test_out_pins_shift_right(void)
{
    sm_config_set_out_pins(&cfg, 0, 4);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 4, true);
    sm_config_set_out_shift(&cfg, true, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_DST_PINS, 4), /* low 4 bits first */
    };
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, 0xA); /* 1010 */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 0)); /* bit0 = 0 */
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 1));  /* bit1 = 1 */
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 3));
}

/* INLINE_OUT_EN gates writes to levels, not the direction latch. */
static void test_out_sticky_deasserts_write_on_inline_disable(void)
{
    sm_config_set_out_pins(&cfg, 0, 1);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    sm_config_set_out_shift(&cfg, true, true, 2);           /* autopull 2 bits */
    sm_config_set_out_special(&cfg, true, true, 1);         /* sticky + inline en = bit 1 */
    pio_sim_set_pull_level(&pio, (uint64_t)1U << 0, false); /* pull-down on pin 0 */
    const uint16_t prog[] = {pio_sim_encode_out(PIO_DST_PINS, 2)};
    load_prog(prog, 1);
    pio_sim_sm_put(&pio, 0, 0x3U); /* 0b11: pin bit0=1, enable bit1=1 -> drive high */
    pio_sim_sm_put(&pio, 0, 0x1U); /* inline write suppressed */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 0)); /* driven high */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 0));
}

/* Inline OUT enable: bit out_en_sel of the OUT data gates the pin write. */
static void test_out_inline_enable_gates_write(void)
{
    sm_config_set_out_pins(&cfg, 0, 1);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 1, true);
    sm_config_set_out_shift(&cfg, true, true, 2);    /* autopull every 2 bits */
    sm_config_set_out_special(&cfg, false, true, 1); /* enable = data bit 1, no sticky */
    const uint16_t prog[] = {pio_sim_encode_out(PIO_DST_PINS, 2)};
    load_prog(prog, 1);
    pio_sim_sm_put(&pio, 0, 0x1U); /* 0b01: enable bit1=0 -> suppressed, pin holds 0 */
    pio_sim_sm_put(&pio, 0, 0x3U); /* 0b11: enable bit1=1 -> driven high            */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 0));          /* suppressed; held low… */
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 0)); /* …but still a PIO output */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 0)); /* driven high */
}

/* When two SMs drive one pin on the same cycle the higher-numbered SM wins; with
 * inline enable = 0 that SM yields and the lower-numbered SM's value shows. */
static void test_multi_sm_pin_priority_and_override(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_DST_PINS, 1),
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 1),
    };
    /* Priority: SM0 drives pin 4 high, SM1 drives it low, in lockstep -> SM1 wins. */
    pio_sim_load(&pio, 0, prog, 3);
    for (uint8_t s = 0; s < 2; s++) {
        pio_sm_config c = pio_get_default_sm_config();
        sm_config_set_wrap(&c, 0, 2);
        sm_config_set_out_pins(&c, 4, 1);
        sm_config_set_out_shift(&c, true, false, 32);
        pio_sim_sm_init(&pio, s, 0, &c);
        pio_sim_sm_set_consecutive_pindirs(&pio, s, 4, 1, true);
    }
    pio_sim_sm_put(&pio, 0, 0xFFFFFFFFU);
    pio_sim_sm_put(&pio, 1, 0x0U);
    pio_sim_enable_sm_mask_in_sync(&pio, 0x3U);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 4)); /* SM1 (higher) wins -> low */

    /* Override: SM1 (sticky) yields via inline enable=0, releasing pin 4, so SM0's
     * high shows (enable = bit 1 of a 1-bit OUT, which is always 0). */
    pio_sim_init(&pio);
    pio_sim_load(&pio, 0, prog, 3);
    for (uint8_t s = 0; s < 2; s++) {
        pio_sm_config c = pio_get_default_sm_config();
        sm_config_set_wrap(&c, 0, 2);
        sm_config_set_out_pins(&c, 4, 1);
        sm_config_set_out_shift(&c, true, false, 32);
        if (s == 1) { /* sticky + inline: SM1 releases pin 4 */
            sm_config_set_out_special(&c, true, true, 1);
        }
        pio_sim_sm_init(&pio, s, 0, &c);
        pio_sim_sm_set_consecutive_pindirs(&pio, s, 4, 1, true);
    }
    pio_sim_sm_put(&pio, 0, 0xFFFFFFFFU);
    pio_sim_sm_put(&pio, 1, 0xFFFFFFFFU);
    pio_sim_enable_sm_mask_in_sync(&pio, 0x3U);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 4)); /* SM1 released -> SM0 high shows */
}

/* SM_ENABLE never writes to the direction latch. */
static void test_direction_latch_independent_of_enable(void)
{
    /* A host direction write takes effect even while SM1 is disabled. */
    pio_sim_sm_set_consecutive_pindirs(&pio, 1, 6, 1, true);
    pio_sim_sm_set_enabled(&pio, 1, false);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 6));

    /* A host direction write affects the block, independent of SM priority. */
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 6, 1, false);
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 6));
    pio_sim_set_pin(&pio, 6, true); /* external drive shows through */
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 6));

    pio_sim_sm_set_enabled(&pio, 1, true);
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 6));
}

/* Both SMs write pin 5 every tick, one instruction out of phase.
 * SM1 wins simultaneous writes to the same latch (RP2040 §3.5.6.1). */
static void start_conflicting_writes(uint8_t dest)
{
    const uint16_t prog[] = {pio_sim_encode_set(dest, 0), pio_sim_encode_set(dest, 1)};
    pio_sim_load(&pio, 0, prog, 2);
    sm_config_set_set_pins(&cfg, 5, 1);
    sm_config_set_wrap(&cfg, 0, 1);
    pio_sim_sm_init(&pio, 0, 1, &cfg);
    pio_sim_sm_init(&pio, 1, 0, &cfg);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 5, 1, true);
    pio_sim_enable_sm_mask_in_sync(&pio, 0x3U);
}

static void test_pin_priority_same_cycle_higher_sm_wins(void)
{
    start_conflicting_writes(PIO_DST_PINS);
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 5));
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 5));
}

static void test_pindir_priority_higher_sm_wins(void)
{
    start_conflicting_writes(PIO_DST_PINDIRS);
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 5));
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 5));
}

/* SM1 writes low on the first tick and SM0 writes high on the second.
 * Each SM then loops on a NOP. */
static void start_staggered_writes(bool sticky)
{
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_PINS, 0), pio_sim_encode_nop(), pio_sim_encode_nop(),
        pio_sim_encode_set(PIO_DST_PINS, 1), pio_sim_encode_nop(),
    };
    pio_sim_load(&pio, 0, prog, 5);
    sm_config_set_set_pins(&cfg, 5, 1);
    sm_config_set_wrap(&cfg, 4, 4);
    pio_sim_sm_init(&pio, 0, 2, &cfg);
    sm_config_set_wrap(&cfg, 1, 1);
    sm_config_set_out_special(&cfg, sticky, false, 0);
    pio_sim_sm_init(&pio, 1, 0, &cfg);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 5, 1, true);
    pio_sim_enable_sm_mask_in_sync(&pio, 0x3U);
}

static void test_pin_no_sticky_last_writer_wins(void)
{
    start_staggered_writes(false);
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 5));
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 5));
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 5));
}

static void test_out_sticky_retains_priority_each_cycle(void)
{
    start_staggered_writes(true);
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 5));
    pio_sim_tick(&pio); /* SM1 reasserts its low against SM0's high. */
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 5));
    pio_sim_tick(&pio);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 5));
}

/* Pin-span counts clamp to 32 (the SM pin window), so an oversized count can
 * never shift a 32-bit value out of range. */
static void test_out_count_clamped_to_32(void)
{
    /* The config mutators clamp the pin span to 32 (the SM pin window). */
    sm_config_set_out_pins(&cfg, 0, 40);
    TEST_ASSERT_EQUAL_UINT8(32U, cfg.out_count);
    sm_config_set_set_pins(&cfg, 0, 33);
    TEST_ASSERT_EQUAL_UINT8(32U, cfg.set_count);
    sm_config_set_out_pin_count(&cfg, 255);
    TEST_ASSERT_EQUAL_UINT8(32U, cfg.out_count);
    sm_config_set_set_pin_count(&cfg, 64);
    TEST_ASSERT_EQUAL_UINT8(32U, cfg.set_count);
    /* And a MOV PINS across the full clamped span executes without tripping
     * undefined shifts (UBSan-guarded in CI). */
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 0, 32, true);
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_X, 21),
                             pio_sim_encode_mov(PIO_DST_PINS, PIO_MOV_NONE, PIO_SRC_X)};
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 31));
}

/* True high-impedance: a PIO output released to input (no pull) floats and reads 0,
 * not the value it last drove. */
static void test_pin_floats_when_released(void)
{
    sm_config_set_set_pins(&cfg, 7, 1);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 7, 1, true);
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_PINS, 1)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 7));               /* driven high */
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 7, 1, false); /* release to input, no pull */
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 7));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 7)); /* floats -> 0 (not the held 1) */
}

/* Host set_pin / release_pin: external drive, then float, then pull. */
static void test_host_release_pin(void)
{
    pio_sim_set_pin(&pio, 9, true);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 9));
    pio_sim_release_pin(&pio, 9);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 9)); /* floats -> 0 */
    pio_sim_set_pull_level(&pio, (uint64_t)1U << 9, true);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 9)); /* now reads the pull-up */
}

static void test_wait_gpio_high(void)
{
    const uint16_t prog[] = {
        pio_sim_encode_wait(1, PIO_WAIT_GPIO, 7),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 5); /* stalls: pin 7 low */
    TEST_ASSERT_EQUAL_INT(PIO_STALL_PIN, pio_sim_sm_get_stall_reason(&pio, 0));
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    pio_sim_set_pin(&pio, 7, true);
    pio_sim_run(&pio, 5); /* synchroniser, input register, WAIT, SET */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

static void test_sideset_drives_pin(void)
{
    /* 1 side-set bit, no opt, base pin 2. SET x,0 side 1 then SET x,0 side 0. */
    sm_config_set_sideset(&cfg, 1, false, false);
    sm_config_set_sideset_pins(&cfg, 2);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 2, 1, true); /* drive the side-set pin */
    uint16_t s1 = (uint16_t)(pio_sim_encode_set(PIO_DST_X, 0) | (1U << 12U)); /* side 1 */
    uint16_t s0 = pio_sim_encode_set(PIO_DST_X, 0);                           /* side 0 */
    const uint16_t prog[] = {s1, s0};
    load_prog(prog, 2);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
    pio_sim_run(&pio, 1);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2));
}

/* Side-set with pindirs=true drives pin DIRECTION (OE), not level. This is the
 * drive_pindirs branch, sibling of test_sideset_drives_pin. side 1 makes the
 * side-set pin an output; side 0 makes it an input again. */
static void test_sideset_pindirs_drives_direction(void)
{
    sm_config_set_sideset(&cfg, 1, false, true); /* 1 bit, no opt, pindirs */
    sm_config_set_sideset_pins(&cfg, 3);
    uint16_t s1 = (uint16_t)(pio_sim_encode_set(PIO_DST_X, 0) | (1U << 12U)); /* side 1 */
    uint16_t s0 = pio_sim_encode_set(PIO_DST_X, 0);                           /* side 0 */
    const uint16_t prog[] = {s1, s0};
    load_prog(prog, 2);
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 3)); /* input at reset */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 3)); /* side 1 -> OE set */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 3)); /* side 0 -> OE cleared */
}

static void test_sideset_applies_while_stalled(void)
{
    sm_config_set_sideset(&cfg, 1, false, false); /* 1 data bit, no opt */
    sm_config_set_sideset_pins(&cfg, 2);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 2, 1, true);
    uint16_t pull_side1 = (uint16_t)(pio_sim_encode_pull(false, true) | (1U << 12U));
    const uint16_t prog[] = {pull_side1};
    load_prog(prog, 1);

    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2));
    pio_sim_run(&pio, 1); /* TX empty → stalls on pull, but side 1 is driven */
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
    pio_sim_run(&pio, 5); /* still stalled, side-set held */
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
}

static void test_input_pipeline_delays_jmp_pin(void)
{
    /* JMP samples on every other cycle, after the input pipeline. */
    sm_config_set_jmp_pin(&cfg, 5);
    const uint16_t prog[] = {
        pio_sim_encode_jmp(PIO_COND_PIN, 2), /* if pin: jump out of the loop */
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 0),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 3);

    pio_sim_run(&pio, 4); /* spins in the loop: pin still low */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);

    pio_sim_set_pin(&pio, 5, true);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y); /* not visible yet (2-cycle lag) */
    pio_sim_run(&pio, 5);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y); /* observed after the delay */
}

static void test_sync_settle_makes_static_input_immediate(void)
{
    /* pio_sim_sync_settle fast-forwards the pipeline to a held input, so a
     * level set before the run is seen on the first sample. */
    sm_config_set_jmp_pin(&cfg, 5);
    const uint16_t prog[] = {
        pio_sim_encode_jmp(PIO_COND_PIN, 2),
        pio_sim_encode_set(PIO_DST_Y, 9),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 3);
    pio_sim_set_pin(&pio, 5, true);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2); /* jmp taken immediately → set y,1 */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

static void test_wait_gpio_low(void)
{
    /* wait 0 gpio 7: satisfied while pin 7 is low, stalls once it goes high. */
    const uint16_t prog[] = {
        pio_sim_encode_wait(0, PIO_WAIT_GPIO, 7),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    pio_sim_set_pin(&pio, 7, true); /* start high: wait-for-low must stall */
    load_prog(prog, 2);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y); /* stalled while high */
    pio_sim_set_pin(&pio, 7, false);
    pio_sim_run(&pio, 5); /* synchroniser, input register, WAIT, SET */
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

static void test_wait_pin_high_satisfied(void)
{
    /* Plain `wait 1 pin 2` (IN-pin-relative), satisfied by a high pin. */
    sm_config_set_in_pins(&cfg, 3); /* in_base 3, so pin index 2 -> GPIO 5 */
    const uint16_t prog[] = {
        pio_sim_encode_wait(1, PIO_WAIT_PIN, 2),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 4); /* stalls: GPIO 5 low */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);
    pio_sim_set_pin(&pio, 5, true);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y);
}

/* OUT PINDIRS routes to drive_pindirs like MOV PINDIRS: the low OSR bits set each
 * pin's direction (1 = output). */
static void test_out_pindirs_drives_dirs(void)
{
    sm_config_set_out_pins(&cfg, 0, 3);
    sm_config_set_out_shift(&cfg, true, false, 32); /* shift right */
    const uint16_t prog[] = {
        pio_sim_encode_pull(false, true),
        pio_sim_encode_out(PIO_OUT_DST_PINDIRS, 3),
    };
    load_prog(prog, 2);
    pio_sim_sm_put(&pio, 0, 0x5U); /* 0b101 */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 2));
}

/* `wait 0 pin N` stalls while the pin is high and proceeds when it goes low. */
static void test_wait_pin_polarity0_waits_for_low(void)
{
    sm_config_set_in_pins(&cfg, 0);
    pio_sim_set_pin(&pio, 3, true);
    const uint16_t prog[] = {
        pio_sim_encode_wait(0, PIO_WAIT_PIN, 3),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y); /* parked while high */
    pio_sim_set_pin(&pio, 3, false);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y); /* low: proceeds */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_set_pins_drives_pads);
    RUN_TEST(test_set_pindirs);
    RUN_TEST(test_out_pins_shift_right);
    RUN_TEST(test_out_sticky_deasserts_write_on_inline_disable);
    RUN_TEST(test_out_inline_enable_gates_write);
    RUN_TEST(test_multi_sm_pin_priority_and_override);
    RUN_TEST(test_direction_latch_independent_of_enable);
    RUN_TEST(test_pin_priority_same_cycle_higher_sm_wins);
    RUN_TEST(test_pindir_priority_higher_sm_wins);
    RUN_TEST(test_pin_no_sticky_last_writer_wins);
    RUN_TEST(test_out_sticky_retains_priority_each_cycle);
    RUN_TEST(test_out_count_clamped_to_32);
    RUN_TEST(test_pin_floats_when_released);
    RUN_TEST(test_host_release_pin);
    RUN_TEST(test_wait_gpio_high);
    RUN_TEST(test_wait_gpio_low);
    RUN_TEST(test_wait_pin_high_satisfied);
    RUN_TEST(test_sideset_drives_pin);
    RUN_TEST(test_sideset_pindirs_drives_direction);
    RUN_TEST(test_sideset_applies_while_stalled);
    RUN_TEST(test_input_pipeline_delays_jmp_pin);
    RUN_TEST(test_sync_settle_makes_static_input_immediate);
    RUN_TEST(test_out_pindirs_drives_dirs);
    RUN_TEST(test_wait_pin_polarity0_waits_for_low);
    return UNITY_END();
}
