/* SPDX-License-Identifier: MIT */
#include "fixture.h"
#include "pio_asm.h"

#include <stdio.h>

#if PIO_SIM_HAS_RXFIFO_MOV
static void test_mov_rxfifo_roundtrip(void)
{
    /* PUTGET (both FJOIN bits): the SM may randomly put *and* get. */
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_PUTGET);
    const uint16_t prog[] = {
        pio_sim_encode_mov_to_rxfifo(2),
        pio_sim_encode_mov_from_rxfifo(2),
    };
    load_prog(prog, 2);
    pio.sm[0].isr = 0xDEADBEEFU;
    pio.sm[0].isr_count = 32;
    pio_sim_run(&pio, 1); /* rxfifo[2] <- ISR */
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFU, pio.sm[0].rx.buf[2]);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].isr);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].isr_count);
    pio_sim_run(&pio, 1); /* OSR <- rxfifo[2] */
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFU, pio.sm[0].osr);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].osr_count);
}

static void test_mov_rxfifo_y_indexed(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_PUT);
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_Y, 3),
        pio_sim_encode_mov_to_rxfifo_y(),
    };
    load_prog(prog, 2);
    pio.sm[0].isr = 0x12345678U;
    pio_sim_run(&pio, 2); /* set y,3 ; rxfifo[y=3] <- ISR */
    TEST_ASSERT_EQUAL_HEX32(0x12345678U, pio.sm[0].rx.buf[3]);
}

/* The host reaches the RX register file by index in PUT/GET mode: it reads what
 * the SM PUT, and the SM reads back what the host PUT (GET). */
static void test_rxfifo_host_index_access(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_PUT);
    /* PUT: SM writes rxfifo[2], host reads it by index. */
    const uint16_t put[] = {pio_sim_encode_mov_to_rxfifo(2)};
    load_prog(put, 1);
    pio.sm[0].isr = 0xCAFEF00DU;
    pio.sm[0].isr_count = 32;
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0xCAFEF00DU, pio_sim_sm_rxfifo_get(&pio, 0, 2));

    /* GET: host writes rxfifo[1], SM reads it into OSR. */
    pio_sim_init(&pio); /* fresh SM */
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_GET);
    pio_sim_sm_rxfifo_put(&pio, 0, 1, 0x0BADC0DEU);
    const uint16_t get[] = {pio_sim_encode_mov_from_rxfifo(1)};
    load_prog(get, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0x0BADC0DEU, pio.sm[0].osr);
}

/* Check the same permissions at assembly time, on raw instruction words and
 * through the checked host API. Rejected MOVs must preserve the shift counts. */
static void test_rxfifo_mode_enforced(void)
{
    static const struct {
        const char *name;
        pio_fifo_join_t join;
        bool sm_put;
        bool sm_get;
        bool host_put;
        bool host_get;
    } modes[] = {
        {"txrx", PIO_FIFO_JOIN_NONE, false, false, false, false},
        {"tx", PIO_FIFO_JOIN_TX, false, false, false, false},
        {"rx", PIO_FIFO_JOIN_RX, false, false, false, false},
        {"txput", PIO_FIFO_JOIN_RX_PUT, true, false, false, true},
        {"txget", PIO_FIFO_JOIN_RX_GET, false, true, true, false},
        {"putget", PIO_FIFO_JOIN_RX_PUTGET, true, true, false, false},
    };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        const char *name = modes[i].name;
        char source[80];
        pio_program_t program;
        (void)snprintf(source, sizeof(source), ".program p\n.fifo %s\nmov rxfifo[1], isr\n", name);
        TEST_ASSERT_EQUAL_MESSAGE(modes[i].sm_put, pio_asm_assemble(source, NULL, &program),
                                  source);
        (void)snprintf(source, sizeof(source), ".program p\n.fifo %s\nmov osr, rxfifo[2]\n", name);
        TEST_ASSERT_EQUAL_MESSAGE(modes[i].sm_get, pio_asm_assemble(source, NULL, &program),
                                  source);

        sm_config_set_fifo_join(&cfg, modes[i].join);
        TEST_ASSERT_TRUE_MESSAGE(pio_sim_sm_try_init(&pio, 0, 0, &cfg), name);
        pio_sm_t *sm = &pio.sm[0];
        sm->isr = 123;
        sm->isr_count = 13;
        sm->rx.buf[1] = 456;
        pio_sim_sm_exec(&pio, 0, pio_sim_encode_mov_to_rxfifo(1));
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(modes[i].sm_put ? 123 : 456, sm->rx.buf[1], name);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(modes[i].sm_put ? 0 : 123, sm->isr, name);
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(modes[i].sm_put ? 0 : 13, sm->isr_count, name);

        sm->osr = 789;
        sm->osr_count = 17;
        sm->rx.buf[2] = 321;
        pio_sim_sm_exec(&pio, 0, pio_sim_encode_mov_from_rxfifo(2));
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(modes[i].sm_get ? 321 : 789, sm->osr, name);
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(modes[i].sm_get ? 0 : 17, sm->osr_count, name);
        uint32_t read = 0;
        TEST_ASSERT_EQUAL_MESSAGE(modes[i].host_get, pio_sim_sm_rxfifo_try_get(&pio, 0, 2, &read),
                                  name);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(modes[i].host_get ? 321 : 0, read, name);
        TEST_ASSERT_EQUAL_MESSAGE(modes[i].host_put, pio_sim_sm_rxfifo_try_put(&pio, 0, 2, 987),
                                  name);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(modes[i].host_put ? 987 : 321, sm->rx.buf[2], name);
    }
}

/* The RX register-file modes repurpose only the RX FIFO; the TX FIFO stays a
 * normal 4-deep FIFO (regression: it was wrongly disabled, so puts always
 * overflowed and a blocking PULL stalled forever). */
static void test_rxfifo_mode_leaves_tx_fifo(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_PUTGET);
    const uint16_t prog[] = {pio_sim_encode_pull(false, true)}; /* pull block */
    load_prog(prog, 1);
    /* TX behaves as a 4-deep FIFO: four puts succeed, the fifth overflows. */
    for (uint32_t i = 0; i < 4U; i++) {
        TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 0x10U + i));
    }
    TEST_ASSERT_EQUAL_UINT8(4U, pio_sim_sm_get_tx_fifo_level(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_sm_put(&pio, 0, 99U)); /* full -> overflow, not accepted */
    /* A blocking PULL drains it instead of stalling forever. */
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_HEX32(0x10U, pio.sm[0].osr); /* first-pushed word */
    TEST_ASSERT_EQUAL_UINT8(3U, pio_sim_sm_get_tx_fifo_level(&pio, 0));
}

/* Operand bit 4 discriminates the indexed RX-FIFO MOV from PUSH/PULL: a
 * PUSH/PULL word with only reserved low bits set must still execute as a
 * PUSH/PULL, not be misrouted to the RX register file. */
static void test_mov_rxfifo_discriminator_bit4(void)
{
    sm_config_set_in_shift(&cfg, false, false, 32);
    const uint16_t prog[] = {
        pio_sim_encode_in(PIO_SRC_X, 1),
        (uint16_t)(((uint32_t)PIO_OP_PUSHPULL << 13U) | 0x20U | 0x01U), /* push block + rsvd bit0 */
    };
    load_prog(prog, 2);
    pio.sm[0].x = 1;
    pio_sim_run(&pio, 2);
    TEST_ASSERT_FALSE(pio_sim_sm_is_rx_fifo_empty(&pio, 0)); /* pushed as a normal PUSH */
    uint32_t w = 0;
    TEST_ASSERT_TRUE(pio_sim_sm_get(&pio, 0, &w));
    TEST_ASSERT_EQUAL_UINT32(1U, w);
}

/* In an RX register-file join mode the RX FIFO is not a live push target (it is
 * addressed only by MOV rxfifo[]). A blocking PUSH must stall (RXSTALL) rather
 * than drain the ISR into the register file, which would clobber a MOV slot and
 * desync rx.count (is_rx_fifo_full never fires because the MOVs don't touch it). */
static void test_push_into_rx_register_file_stalls(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_PUT);
    const uint16_t prog[] = {pio_sim_encode_push(false, true)}; /* push block */
    load_prog(prog, 1);
    pio.sm[0].rx.buf[0] = 0xA5A5A5A5U; /* sentinel in register-file slot 0 */
    pio.sm[0].isr = 0x12345678U;
    pio.sm[0].isr_count = 32;
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE((pio.sm[0].fdebug & PIO_FDEBUG_RXSTALL) != 0U); /* blocked */
    TEST_ASSERT_EQUAL_HEX32(0x12345678U, pio.sm[0].isr);             /* ISR untouched */
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5U, pio.sm[0].rx.buf[0]);       /* slot not clobbered */
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].rx.count);                 /* not desynced */
}
#endif /* PIO_SIM_HAS_RXFIFO_MOV */

#if PIO_SIM_HAS_WAIT_JMPPIN
static void test_wait_jmppin(void)
{
    /* `wait 1 jmppin 0` blocks until the JMP pin (pin 7 here) reads high. */
    sm_config_set_jmp_pin(&cfg, 7);
    const uint16_t prog[] = {
        pio_sim_encode_wait_jmppin(1, 0),
        pio_sim_encode_set(PIO_DST_X, 1),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 4); /* pin low: parked on the wait */
    TEST_ASSERT_EQUAL_HEX32(0x0U, pio.sm[0].x);
    pio_sim_set_pin(&pio, 7, true);
    pio_sim_sync_settle(&pio); /* skip the two-cycle input synchroniser */
    pio_sim_run(&pio, 2);      /* wait satisfied, then set x,1 */
    TEST_ASSERT_EQUAL_HEX32(0x1U, pio.sm[0].x);
}

static void test_wait_jmppin_index_offset(void)
{
    /* The index field offsets the JMP pin: jmp_pin=4, index 2 -> wait on pin 6. */
    sm_config_set_jmp_pin(&cfg, 4);
    const uint16_t prog[] = {
        pio_sim_encode_wait_jmppin(1, 2),
        pio_sim_encode_set(PIO_DST_X, 1),
    };
    load_prog(prog, 2);
    pio_sim_set_pin(&pio, 6, true);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0x1U, pio.sm[0].x);
}
#endif /* PIO_SIM_HAS_WAIT_JMPPIN */

#if PIO_SIM_HAS_MOV_PINDIRS
static void test_mov_pindirs_drives_dirs(void)
{
    sm_config_set_out_pins(&cfg, 0, 3); /* OUT/MOV pins map to GPIO 0..2 */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 5),               /* x = 0b101         */
        pio_sim_encode_mov(3, PIO_MOV_NONE, PIO_SRC_X), /* mov pindirs, x    */
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 2));
}
#endif

#if PIO_SIM_HAS_IN_PIN_COUNT
/* RP2350 IN pin count: IN PINS / MOV x,PINS see only the low `in_count` pins of
 * the IN group; higher pins read as 0. WAIT PIN past the count never satisfies. */
static void test_in_pin_count_masks_high_pins(void)
{
    sm_config_set_in_pins(&cfg, 0);
    sm_config_set_in_shift(&cfg, false, false, 32);
    sm_config_set_in_pin_count(&cfg, 5); /* only pins 0..4 visible */
    for (uint8_t p = 0; p < 8; p++) {
        pio_sim_set_pin(&pio, p, true); /* drive 0..7 high */
    }
    const uint16_t prog[] = {pio_sim_encode_in(PIO_SRC_PINS, 8)};
    load_prog(prog, 1);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT32(0x1FU, pio.sm[0].isr); /* bits 5..7 masked to 0 */
}

static void test_wait_pin_above_in_count_never_ready(void)
{
    sm_config_set_in_pins(&cfg, 0);
    sm_config_set_in_pin_count(&cfg, 5);
    pio_sim_set_pin(&pio, 6, true); /* pin 6 is high but masked out (>= count) */
    const uint16_t prog[] = {
        pio_sim_encode_wait(1, PIO_WAIT_PIN, 6), /* wait 1 pin 6 */
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 5);
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].pc); /* parked on the wait */
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y);

    sm_config_set_in_pin_count(&cfg, 8);  /* now pin 6 is visible */
    pio_sim_sm_set_config(&pio, 0, &cfg); /* apply the new IN count in place */
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y); /* wait satisfied, set y ran */
}
#endif /* PIO_SIM_HAS_IN_PIN_COUNT */

#if PIO_SIM_HAS_GPIO_BASE
static void test_gpio_base_offsets_output(void)
{
    /* With GPIOBASE=16, SET pins on view pin 2 drives physical GPIO 18. */
    pio_sim_set_gpio_base(&pio, 16);
    sm_config_set_set_pins(&cfg, 2, 1);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 2, 1, true); /* view pin 2 → drives GPIO 18 */
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_PINS, 1)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 18)); /* 16 + 2 */
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2)); /* the un-offset pin stays low */
}

/* Top of the GPIOBASE window: with base 16, view pin 31 maps to physical GPIO 47
 * (the last pin of the 32-pin window), the edge of the window mapping. */
static void test_gpio_base_window_top_edge(void)
{
    pio_sim_set_gpio_base(&pio, 16);
    sm_config_set_set_pins(&cfg, 31, 1);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 31, 1, true); /* view pin 31 -> GPIO 47 */
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_PINS, 1)};
    load_prog(prog, 1);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 47)); /* 16 + 31, the window's last pin */
}

static void test_gpio_base_offsets_input(void)
{
    /* A raw WAIT at window position 5 reads GPIO 21 with GPIOBASE=16. */
    pio_sim_set_gpio_base(&pio, 16);
    const uint16_t prog[] = {
        pio_sim_encode_wait(1, PIO_WAIT_GPIO, 5),
        pio_sim_encode_set(PIO_DST_X, 1),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_HEX32(0x0U, pio.sm[0].x); /* GPIO21 still low */
    pio_sim_set_pin(&pio, 21, true);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0x1U, pio.sm[0].x);
}

static void test_gpio_base_get_roundtrips(void)
{
    /* The getter mirrors the setter, including the hardware 0/16 clamp. */
    TEST_ASSERT_EQUAL_UINT8(0U, pio_sim_get_gpio_base(&pio)); /* default after init */
    pio_sim_set_gpio_base(&pio, 16);
    TEST_ASSERT_EQUAL_UINT8(16U, pio_sim_get_gpio_base(&pio));
    pio_sim_set_gpio_base(&pio, 5); /* clamps down to 0 */
    TEST_ASSERT_EQUAL_UINT8(0U, pio_sim_get_gpio_base(&pio));
    pio_sim_set_gpio_base(&pio, 40); /* clamps to 16 */
    TEST_ASSERT_EQUAL_UINT8(16U, pio_sim_get_gpio_base(&pio));
}
#endif /* PIO_SIM_HAS_GPIO_BASE */

#if PIO_SIM_HAS_IRQ_PREVNEXT
static void test_irq_next_signals_neighbour_block(void)
{
    /* Two linked blocks: `irq 5 next` on `pio` sets flag 5 on `nbr`, and a
     * `wait 1 irq 5` on `nbr` then completes and clears it. */
    pio_sim_t nbr;
    pio_sim_init(&nbr);
    pio_sim_set_irq_neighbors(&pio, NULL, &nbr);

    const uint16_t setter[] = {(uint16_t)(pio_sim_encode_irq(false, false, 5) | PIO_IRQ_NEXT)};
    pio_sim_load(&pio, 0, setter, 1);
    pio_sim_sm_set_enabled(&pio, 0, true);

    const uint16_t waiter[] = {
        pio_sim_encode_wait(1, PIO_WAIT_IRQ, 5),
        pio_sim_encode_set(PIO_DST_X, 1),
    };
    pio_sim_load(&nbr, 0, waiter, 2);
    pio_sim_sm_set_enabled(&nbr, 0, true);

    /* nbr parks on the wait until pio raises the flag. */
    pio_sim_run(&nbr, 2);
    TEST_ASSERT_EQUAL_HEX32(0x0U, nbr.sm[0].x);
    pio_sim_run(&pio, 1); /* irq 5 next -> raises flag 5 on nbr */
    TEST_ASSERT_TRUE(pio_sim_irq_get(&nbr, 5));
    pio_sim_run(&nbr, 2); /* wait satisfied (clears flag), then set x,1 */
    TEST_ASSERT_EQUAL_HEX32(0x1U, nbr.sm[0].x);
    TEST_ASSERT_FALSE(pio_sim_irq_get(&nbr, 5));
}

#if PIO_SIM_HAS_IRQ_STATUS
static void test_mov_status_irq_prev_next_blocks(void)
{
    /* STATUS_SEL=IRQ with a prev/next STATUS_N block-select (bit 3 / bit 4) reads
     * the neighbouring PIO block's flag; the local flag must not leak in, and an
     * unlinked neighbour reads as clear. */
    pio_sim_t prev;
    pio_sim_t next;
    pio_sim_init(&prev);
    pio_sim_init(&next);
    pio_sim_set_irq_neighbors(&pio, &prev, &next);

    sm_config_set_mov_status(&cfg, PIO_STATUS_IRQ_SET_NEXT, 3);
    const uint16_t prog[] = {pio_sim_encode_mov(PIO_DST_X, PIO_MOV_NONE, PIO_SRC_STATUS),
                             pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    load_prog(prog, 2);

    pio_sim_irq_force(&pio, 3, true); /* LOCAL flag: must not affect prev/next */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0x0U, pio.sm[0].x);

    pio_sim_irq_force(&next, 3, true); /* neighbour flag: selects all-ones */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, pio.sm[0].x);

    sm_config_set_mov_status(&cfg, PIO_STATUS_IRQ_SET_PREV, 3);
    pio_sim_sm_set_config(&pio, 0, &cfg);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0, pio.sm[0].x);
    pio_sim_irq_force(&prev, 3, true);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, pio.sm[0].x);

    pio_sim_set_irq_neighbors(&pio, NULL, NULL); /* unlinked: reads clear */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0x0U, pio.sm[0].x);
}
#endif
#endif /* PIO_SIM_HAS_IRQ_PREVNEXT */

#if PIO_SIM_HAS_IN_PIN_COUNT
/* A `wait 0 pin` on a masked pin (index >= in_count) reads 0, so the pol-0 wait
 * is satisfied immediately, the inverse of test_wait_pin_above_in_count_never_ready. */
static void test_wait_pin0_masked_satisfies_immediately(void)
{
    sm_config_set_in_pins(&cfg, 0);
    sm_config_set_in_pin_count(&cfg, 5);
    pio_sim_set_pin(&pio, 6, true); /* high but masked (>= count) */
    const uint16_t prog[] = {
        pio_sim_encode_wait(0, PIO_WAIT_PIN, 6),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y); /* masked → 0, pol 0 met, set ran */
}
#endif

#if PIO_SIM_HAS_IRQ_PREVNEXT
/* `wait 1 irq prev N` on block B waits on neighbour block A's flag and clears it
 * on satisfy, a cross-block WAIT clear the local-block tests never reach. */
static void test_wait_irq_neighbour_clears_and_parks(void)
{
    pio_sim_t a;
    pio_sim_init(&a);
    pio_sim_set_irq_neighbors(&pio, &a, &a); /* a is prev and next of pio */
    const uint16_t prog[] = {
        (uint16_t)(pio_sim_encode_wait(1, PIO_WAIT_IRQ, 2) | PIO_IRQ_PREV),
        pio_sim_encode_set(PIO_DST_Y, 1),
    };
    load_prog(prog, 2);
    pio_sim_run(&pio, 3);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].y); /* parked: neighbour flag clear */
    pio_sim_irq_force(&a, 2, true);            /* raise flag 2 on the neighbour */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(1U, pio.sm[0].y); /* un-parked */
    TEST_ASSERT_FALSE(pio_sim_irq_get(&a, 2)); /* WAIT 1 cleared the neighbour's flag */
}
#endif

#if PIO_SIM_HAS_RXFIFO_MOV
/* Autopush is prohibited with FJOIN_RX_PUT (RP2350 §11.5.4.1, undefined); the
 * model resolves an IN that crosses the threshold to RXSTALL without writing the
 * register file, the will_autopush register-file guard. */
static void test_autopush_into_rx_register_file_stalls(void)
{
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX_PUT);
    sm_config_set_in_shift(&cfg, false, true, 8); /* autopush, threshold 8 */
    const uint16_t prog[] = {
        pio_sim_encode_set(PIO_DST_X, 1),
        pio_sim_encode_in(PIO_SRC_X, 8), /* crosses threshold → would autopush */
    };
    load_prog(prog, 2);
    pio.sm[0].rx.buf[0] = 0xA5A5A5A5U; /* sentinel */
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE((pio.sm[0].fdebug & PIO_FDEBUG_RXSTALL) != 0U);
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5U, pio.sm[0].rx.buf[0]); /* slot not clobbered */
    TEST_ASSERT_EQUAL_UINT8(0U, pio.sm[0].rx.count);           /* not desynced */
}
#endif

int main(void)
{
    UNITY_BEGIN();
#if PIO_SIM_HAS_RXFIFO_MOV
    RUN_TEST(test_mov_rxfifo_roundtrip);
    RUN_TEST(test_mov_rxfifo_y_indexed);
    RUN_TEST(test_rxfifo_host_index_access);
    RUN_TEST(test_rxfifo_mode_enforced);
    RUN_TEST(test_rxfifo_mode_leaves_tx_fifo);
    RUN_TEST(test_mov_rxfifo_discriminator_bit4);
    RUN_TEST(test_push_into_rx_register_file_stalls);
#endif
#if PIO_SIM_HAS_WAIT_JMPPIN
    RUN_TEST(test_wait_jmppin);
    RUN_TEST(test_wait_jmppin_index_offset);
#endif
#if PIO_SIM_HAS_MOV_PINDIRS
    RUN_TEST(test_mov_pindirs_drives_dirs);
#endif
#if PIO_SIM_HAS_IN_PIN_COUNT
    RUN_TEST(test_in_pin_count_masks_high_pins);
    RUN_TEST(test_wait_pin_above_in_count_never_ready);
#endif
#if PIO_SIM_HAS_GPIO_BASE
    RUN_TEST(test_gpio_base_offsets_output);
    RUN_TEST(test_gpio_base_offsets_input);
    RUN_TEST(test_gpio_base_window_top_edge);
    RUN_TEST(test_gpio_base_get_roundtrips);
#endif
#if PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_irq_next_signals_neighbour_block);
#if PIO_SIM_HAS_IRQ_STATUS
    RUN_TEST(test_mov_status_irq_prev_next_blocks);
#endif
#endif
#if PIO_SIM_HAS_IN_PIN_COUNT
    RUN_TEST(test_wait_pin0_masked_satisfies_immediately);
#endif
#if PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_wait_irq_neighbour_clears_and_parks);
#endif
#if PIO_SIM_HAS_RXFIFO_MOV
    RUN_TEST(test_autopush_into_rx_register_file_stalls);
#endif
    return UNITY_END();
}
