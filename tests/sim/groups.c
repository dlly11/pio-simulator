/* SPDX-License-Identifier: MIT */
#include "fixture.h"
#include "pio_gpio.h"

static void test_group_runs_blocks_in_lockstep(void)
{
    pio_sim_t a;
    pio_sim_t b;
    pio_sim_init(&a);
    pio_sim_init(&b);
    pio_sim_t *blocks[] = {&a, &b};
    pio_sim_group_t g;
    pio_sim_group_init(&g, blocks, 2);
    pio_sim_group_run(&g, 5);
    TEST_ASSERT_EQUAL_UINT64(5U, a.cycle);
    TEST_ASSERT_EQUAL_UINT64(5U, b.cycle);
}

static void drive_pin(pio_sim_t *block, uint8_t pin, bool high)
{
    pio_sm_config config = pio_get_default_sm_config();
    sm_config_set_set_pins(&config, pin, 1);
    pio_sim_sm_init(block, 0, 0, &config);
    pio_sim_sm_set_consecutive_pindirs(block, 0, pin, 1, true);
    pio_sim_sm_exec(block, 0, pio_sim_encode_set(PIO_DST_PINS, high ? 1 : 0));
}

static void test_moved_block_stops_driving_previous_mux_and_ticking_there(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_t *blocks[] = {&other, &pio};
    pio_sim_group_t original, moved;
    pio_sim_group_init_shared(&original, blocks, 2);
    TEST_ASSERT_TRUE(pio_sim_gpio_init(&other, 2));
    drive_pin(&other, 2, false);
    pio_sim_set_pin(&pio, 3, true);

    pio_sim_group_init(&moved, blocks, 1);
    drive_pin(&other, 2, true);
    pio_sim_group_tick(&original);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&other, 2));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 3));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&other, 3));
    TEST_ASSERT_TRUE(pio_sim_gpio_init(&pio, 4));
    TEST_ASSERT_EQUAL_INT(PIO_GPIO_FUNC_PIO1, pio_sim_gpio_get_function(&pio, 4));
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(&other));
    const uint8_t masks[] = {1, 2};
    pio_sim_group_enable_sm_mask_in_sync(&original, masks);
    TEST_ASSERT_TRUE(pio_sim_sm_is_enabled(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_sm_is_enabled(&other, 1));
    pio_sim_group_tick(&moved);
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&other));
}

static void test_moving_between_shared_groups_restores_legacy_latches(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_t *blocks[] = {&pio, &other};
    pio_sim_group_t original, moved;
    pio_sim_group_init_shared(&original, blocks, 2);
    drive_pin(&pio, 2, false);
    drive_pin(&other, 2, true);
    drive_pin(&other, 3, true);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 3));

    pio_sim_group_init_shared(&moved, &blocks[1], 1);
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&pio, 2));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 3));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&other, 2));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&other, 3));
}

static void test_rebuilding_group_with_its_own_list_releases_omitted_members(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_t *blocks[] = {&pio, &other};
    pio_sim_group_t g;
    pio_sim_group_init_shared(&g, blocks, 2);
    drive_pin(&pio, 0, true);
    pio_sim_group_init_shared(&g, &g.blk[1], 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&other, 0));
    pio_sim_set_pin(&other, 4, true);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 4));
    pio_sim_group_tick(&g);
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&other));
#if PIO_SIM_HAS_IRQ_PREVNEXT
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_irq(false, false, PIO_IRQ_NEXT | 3U));
    TEST_ASSERT_FALSE(pio_sim_irq_get(&other, 3));
#endif
}

static void test_group_deinit_restores_private_pads_and_frees_group_storage(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_group_t g;
    pio_sim_t *blocks[] = {&pio, &other};
    pio_sim_set_pin(&pio, 1, true);
    pio_sim_group_init_shared(&g, blocks, 1);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 1));
    drive_pin(&pio, 2, true);
    pio_sim_group_deinit(&g);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
    pio_sim_group_init_shared(&g, &blocks[1], 1);
    pio_sim_group_tick(&g);
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&other));
    TEST_ASSERT_FALSE(pio_sim_get_pin(&other, 2));
}

static void test_moving_all_members_leaves_empty_group_idle(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_group_t original, moved;
    pio_sim_t *blocks[] = {&pio, &other};
    pio_sim_group_init_shared(&original, blocks, 2);
    pio_sim_group_init(&moved, original.blk, original.count);
    pio_sim_group_tick(&original);
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(&other));
    pio_sim_group_tick(&moved);
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&pio));
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&other));
}

static void test_repeated_member_ticks_once(void)
{
    pio_sim_t *blocks[] = {&pio, &pio};
    pio_sim_group_t g;
    pio_sim_group_init_shared(&g, blocks, 2);
    pio_sim_group_tick(&g);
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&pio));
    pio_sim_group_deinit(&g);
    pio_sim_group_tick(&g);
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&pio));
}

#if PIO_SIM_HAS_IRQ_PREVNEXT
static void test_removal_preserves_latest_surviving_level_and_direction(void)
{
    pio_sim_t first, last;
    pio_sim_init(&first);
    pio_sim_init(&last);
    pio_sim_t *blocks[] = {&first, &pio, &last};
    pio_sim_group_t original, moved;
    /* Initial latches apply in group order, before the first tick. */
    drive_pin(&first, 4, false);
    drive_pin(&pio, 4, true);
    pio_sim_group_init_shared(&original, blocks, 3);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&last, 4));
    drive_pin(&first, 4, false);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&last, 4));
    drive_pin(&last, 5, false);
    pio_sim_sm_set_consecutive_pindirs(&last, 0, 5, 1, false);
    drive_pin(&pio, 5, true);
    drive_pin(&first, 5, false);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&last, 5));
    pio_sim_group_init(&moved, blocks, 1);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&last, 4));
    TEST_ASSERT_TRUE(pio_sim_pin_is_pio_output(&last, 5));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&last, 5));
}

static void test_irq_ring_closes_when_one_private_block_moves(void)
{
    pio_sim_t other;
    pio_sim_init(&other);
    pio_sim_t *blocks[] = {&pio, &other};
    pio_sim_group_t original, moved;
    pio_sim_group_init(&original, blocks, 2);
    pio_sim_group_init(&moved, &blocks[1], 1);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_irq(false, false, PIO_IRQ_NEXT | 2U));
    TEST_ASSERT_FALSE(pio_sim_irq_get(&other, 2));
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 2));
}

static void test_moving_middle_block_preserves_gpio_slots_and_repairs_irq_ring(void)
{
    pio_sim_t middle, last;
    pio_sim_init(&middle);
    pio_sim_init(&last);
    pio_sim_t *blocks[] = {&pio, &middle, &last};
    pio_sim_group_t original, moved;
    pio_sim_group_init_shared(&original, blocks, 3);
    TEST_ASSERT_TRUE(pio_sim_gpio_init(&middle, 1));
    TEST_ASSERT_TRUE(pio_sim_gpio_init(&last, 2));
    drive_pin(&middle, 1, true);
    drive_pin(&last, 2, true);
    /* A legacy pin that the departing member never drove keeps the most
     * recent writer, even when it came first in the group. */
    drive_pin(&last, 4, false);
    drive_pin(&pio, 4, true);
    pio_sim_group_init(&moved, &blocks[1], 1);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 1));
    TEST_ASSERT_FALSE(pio_sim_pin_is_pio_output(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 2));
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 4));
    TEST_ASSERT_TRUE(pio_sim_gpio_init(&last, 3));
    TEST_ASSERT_EQUAL_INT(PIO_GPIO_FUNC_PIO2, pio_sim_gpio_get_function(&pio, 3));

    pio_sim_sm_exec(&pio, 0, pio_sim_encode_irq(false, false, PIO_IRQ_NEXT | 2U));
    pio_sim_sm_exec(&last, 0, pio_sim_encode_irq(false, false, PIO_IRQ_PREV | 3U));
    TEST_ASSERT_TRUE(pio_sim_irq_get(&last, 2));
    TEST_ASSERT_TRUE(pio_sim_irq_get(&pio, 3));
    TEST_ASSERT_FALSE(pio_sim_irq_get(&middle, 2));
    TEST_ASSERT_FALSE(pio_sim_irq_get(&middle, 3));
    const uint8_t masks[] = {0, 2};
    pio_sim_group_enable_sm_mask_in_sync(&original, masks);
    TEST_ASSERT_TRUE(pio_sim_sm_is_enabled(&last, 1));
    TEST_ASSERT_FALSE(pio_sim_sm_is_enabled(&middle, 1));
    pio_sim_group_tick(&original);
    TEST_ASSERT_EQUAL_UINT64(1, pio_sim_get_cycle(&last));
    TEST_ASSERT_EQUAL_UINT64(0, pio_sim_get_cycle(&middle));
}

static void test_group_wires_irq_ring(void)
{
    /* group_init must wire prev/next so block 0's `irq next` reaches block 1. */
    pio_sim_t a;
    pio_sim_t b;
    pio_sim_t c;
    pio_sim_init(&a);
    pio_sim_init(&b);
    pio_sim_init(&c);
    pio_sim_t *blocks[] = {&a, &b, &c};
    pio_sim_group_t g;
    pio_sim_group_init(&g, blocks, 3);

    const uint16_t prog[] = {(uint16_t)(pio_sim_encode_irq(false, false, 6) | PIO_IRQ_NEXT)};
    pio_sim_load(&a, 0, prog, 1);
    pio_sim_sm_set_enabled(&a, 0, true);
    pio_sim_group_run(&g, 1);
    TEST_ASSERT_TRUE(pio_sim_irq_get(&b, 6));  /* a's next is b */
    TEST_ASSERT_FALSE(pio_sim_irq_get(&a, 6)); /* not raised locally */
    TEST_ASSERT_FALSE(pio_sim_irq_get(&c, 6));
}
#endif /* PIO_SIM_HAS_IRQ_PREVNEXT */

static void test_group_shared_pads(void)
{
    /* Block A drives GPIO 0; block B (sharing pads) samples it via MOV X, PINS. */
    pio_sim_t a;
    pio_sim_t b;
    pio_sim_init(&a);
    pio_sim_init(&b);
    pio_sim_t *blocks[] = {&a, &b};
    pio_sim_group_t g;
    pio_sim_group_init_shared(&g, blocks, 2);

    pio_sm_config ca = pio_get_default_sm_config();
    sm_config_set_set_pins(&ca, 0, 1);
    sm_config_set_wrap(&ca, 0, 1);
    const uint16_t aprog[] = {pio_sim_encode_set(PIO_DST_PINS, 1),
                              pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    pio_sim_load(&a, 0, aprog, 2);
    pio_sim_sm_init(&a, 0, 0, &ca);
    pio_sim_sm_set_consecutive_pindirs(&a, 0, 0, 1, true); /* A drives GPIO 0 as output */
    pio_sim_sm_set_enabled(&a, 0, true);

    pio_sm_config cb = pio_get_default_sm_config();
    sm_config_set_in_pins(&cb, 0);
    sm_config_set_wrap(&cb, 0, 1);
    const uint16_t bprog[] = {pio_sim_encode_mov(PIO_DST_X, PIO_MOV_NONE, PIO_SRC_PINS),
                              pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    pio_sim_load(&b, 0, bprog, 2);
    pio_sim_sm_init(&b, 0, 0, &cb);
    pio_sim_sm_set_enabled(&b, 0, true);

    pio_sim_group_run(&g, 6); /* A drives, shared synchroniser settles, B samples */
    TEST_ASSERT_TRUE(pio_sim_get_pin(&a, 0));
    TEST_ASSERT_TRUE((b.sm[0].x & 1U) != 0U);
}

/* Device hooks observe the fully resolved group on each tick. */
static uint8_t group_seen_levels[8];
static uint8_t group_seen_count;

static void group_record_pin0(pio_sim_t *p, void *ctx)
{
    (void)ctx;
    if (group_seen_count < 8U) {
        group_seen_levels[group_seen_count] = pio_sim_get_pin(p, 0) ? 1U : 0U;
    }
    group_seen_count++;
}

static void test_group_stale_write_does_not_win_priority(void)
{
    pio_sim_t a;
    pio_sim_t b;
    pio_sim_init(&a);
    pio_sim_init(&b);
    pio_sim_t *blocks[] = {&a, &b};
    pio_sim_group_t g;
    pio_sim_group_init_shared(&g, blocks, 2);

    const uint16_t nop = pio_sim_encode_mov(PIO_DST_Y, PIO_MOV_NONE, PIO_SRC_Y);

    /* B: tick 1 sets GPIO 0 high, then parks on a nop self-loop. */
    pio_sm_config cb = pio_get_default_sm_config();
    sm_config_set_set_pins(&cb, 0, 1);
    sm_config_set_wrap(&cb, 0, 2);
    const uint16_t bprog[] = {pio_sim_encode_set(PIO_DST_PINS, 1), nop,
                              pio_sim_encode_jmp(PIO_COND_ALWAYS, 1)};
    pio_sim_load(&b, 0, bprog, 3);
    pio_sim_sm_init(&b, 0, 0, &cb);
    pio_sim_sm_set_consecutive_pindirs(&b, 0, 0, 1, true);
    pio_sim_sm_set_enabled(&b, 0, true);

    /* A: tick 1 is a nop, tick 2 drives GPIO 0 low, then parks. */
    pio_sm_config ca = pio_get_default_sm_config();
    sm_config_set_set_pins(&ca, 0, 1);
    sm_config_set_wrap(&ca, 0, 2);
    const uint16_t aprog[] = {nop, pio_sim_encode_set(PIO_DST_PINS, 0),
                              pio_sim_encode_jmp(PIO_COND_ALWAYS, 2)};
    pio_sim_load(&a, 0, aprog, 3);
    pio_sim_sm_init(&a, 0, 0, &ca);
    pio_sim_sm_set_consecutive_pindirs(&a, 0, 0, 1, true);
    pio_sim_sm_set_enabled(&a, 0, true);

    group_seen_count = 0;
    pio_sim_set_device(&a, group_record_pin0, NULL);

    pio_sim_group_run(&g, 3);
    TEST_ASSERT_EQUAL_UINT8(3, group_seen_count);
    TEST_ASSERT_EQUAL_UINT8(1, group_seen_levels[0]); /* B drives high. */
    /* Tick 2: only A wrote this cycle, so its low write must win even though
     * B is the higher-priority owner (B's tick-1 write is stale). */
    TEST_ASSERT_EQUAL_UINT8(0, group_seen_levels[1]);
    /* Tick 3: nobody writes; the pad holds A's latched level. */
    TEST_ASSERT_EQUAL_UINT8(0, group_seen_levels[2]);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&a, 0));
}

static void test_pull_open_drain(void)
{
    /* GPIO 3 pulled high: reads high while released, low while a SM drives it. */
    pio_sim_set_pull_level(&pio, (uint64_t)1U << 3U, true);
    TEST_ASSERT_TRUE(pio_sim_get_pin(&pio, 3)); /* undriven -> pull high */

    sm_config_set_set_pins(&cfg, 3, 1);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, 3, 1, true); /* drive as output */
    const uint16_t prog[] = {pio_sim_encode_set(PIO_DST_PINS, 0), pio_sim_encode_jmp(0, 1)};
    load_prog(prog, 2);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_FALSE(pio_sim_get_pin(&pio, 3)); /* driven low */
}

static void test_input_sync_bypass(void)
{
    /* Bypass removes the synchroniser, leaving the input mapping register. */
    sm_config_set_jmp_pin(&cfg, 6);
    pio_sim_set_input_sync_bypass(&pio, (uint64_t)1U << 6U);
    const uint16_t prog[] = {
        pio_sim_encode_jmp(PIO_COND_PIN, 2), /* if pin high -> addr 2 */
        pio_sim_encode_jmp(PIO_COND_ALWAYS, 0),
        pio_sim_encode_set(PIO_DST_X, 1),
    };
    load_prog(prog, 3);
    pio_sim_set_pin(&pio, 6, true);
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_UINT32(0, pio_sim_sm_get_x(&pio, 0));
    pio_sim_run(&pio, 2);
    TEST_ASSERT_EQUAL_HEX32(0x1U, pio.sm[0].x);
}

static void test_sm_mask_enabled(void)
{
    const uint16_t prog[] = {pio_sim_encode_jmp(PIO_COND_ALWAYS, 0)};
    pio_sim_load(&pio, 0, prog, 1);
    /* Pure set/clear: toggles the enable flags without touching the dividers. */
    pio.sm[0].clk_accum = 7U;
    pio_sim_set_sm_mask_enabled(&pio, 0x3U, true);
    TEST_ASSERT_TRUE(pio.sm[0].enabled);
    TEST_ASSERT_TRUE(pio.sm[1].enabled);
    TEST_ASSERT_FALSE(pio.sm[2].enabled);
    TEST_ASSERT_EQUAL_UINT32(7U, pio.sm[0].clk_accum); /* dividers untouched */
    pio_sim_set_sm_mask_enabled(&pio, 0x1U, false);
    TEST_ASSERT_FALSE(pio.sm[0].enabled);

    /* The in_sync form enables and restarts the dividers in phase. */
    pio.sm[0].clk_accum = 7U;
    pio_sim_enable_sm_mask_in_sync(&pio, 0x3U);
    TEST_ASSERT_TRUE(pio.sm[0].enabled);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[0].clk_accum);
    TEST_ASSERT_EQUAL_UINT32(0U, pio.sm[1].clk_accum);
}

static void test_group_enable_sm_mask_in_sync(void)
{
    pio_sim_t a, b;
    pio_sim_init(&a);
    pio_sim_init(&b);
    const uint16_t prog[] = {pio_sim_encode_nop(), pio_sim_encode_nop(), pio_sim_encode_nop()};
    pio_sm_config c3 = pio_get_default_sm_config();
    sm_config_set_wrap(&c3, 0, 2);
    pio_sim_load(&a, 0, prog, 3);
    pio_sim_load(&b, 0, prog, 3);
    pio_sim_sm_init(&a, 0, 0, &c3);
    pio_sim_sm_init(&b, 0, 0, &c3);
    pio_sim_t *blocks[] = {&a, &b};
    pio_sim_group_t g;
    pio_sim_group_init(&g, blocks, 2);
    const uint8_t masks[] = {0x1U, 0x1U};
    pio_sim_group_enable_sm_mask_in_sync(&g, masks);
    pio_sim_group_run(&g, 5);
    TEST_ASSERT_TRUE(pio_sim_sm_is_enabled(&a, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_enabled(&b, 0));
    /* Started cycle-aligned with equal dividers → identical, advanced PCs. */
    TEST_ASSERT_NOT_EQUAL(0U, pio_sim_sm_get_pc(&a, 0));
    TEST_ASSERT_EQUAL_UINT8(pio_sim_sm_get_pc(&a, 0), pio_sim_sm_get_pc(&b, 0));
}

/* The library is reentrant. All state lives in the caller-passed pio_sim_t, with
 * no module globals or heap. Two independent instances running different programs
 * must not interfere; a future accidental global would break this. */
static void test_two_instances_are_independent(void)
{
    pio_sim_t a;
    pio_sim_t b;
    pio_sim_init(&a);
    pio_sim_init(&b);
    pio_sm_config ca = pio_get_default_sm_config();
    pio_sm_config cb = pio_get_default_sm_config();
    sm_config_set_wrap(&ca, 0, 0); /* each SM just re-runs its single SET */
    sm_config_set_wrap(&cb, 0, 0);
    const uint16_t pa[] = {pio_sim_encode_set(PIO_DST_X, 5)};
    const uint16_t pb[] = {pio_sim_encode_set(PIO_DST_X, 20)};
    pio_sim_load(&a, 0, pa, 1);
    pio_sim_load(&b, 0, pb, 1);
    pio_sim_sm_init(&a, 0, 0, &ca);
    pio_sim_sm_init(&b, 0, 0, &cb);
    pio_sim_sm_set_enabled(&a, 0, true);
    pio_sim_sm_set_enabled(&b, 0, true);
    /* Interleave the two; neither sees the other's state. */
    pio_sim_run(&a, 1);
    pio_sim_run(&b, 3);
    pio_sim_run(&a, 2);
    TEST_ASSERT_EQUAL_UINT32(5U, a.sm[0].x);
    TEST_ASSERT_EQUAL_UINT32(20U, b.sm[0].x);
    TEST_ASSERT_EQUAL_UINT64(3U, b.cycle);
    TEST_ASSERT_EQUAL_UINT64(3U, a.cycle);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_group_runs_blocks_in_lockstep);
    RUN_TEST(test_moved_block_stops_driving_previous_mux_and_ticking_there);
    RUN_TEST(test_moving_between_shared_groups_restores_legacy_latches);
    RUN_TEST(test_rebuilding_group_with_its_own_list_releases_omitted_members);
    RUN_TEST(test_group_deinit_restores_private_pads_and_frees_group_storage);
    RUN_TEST(test_moving_all_members_leaves_empty_group_idle);
    RUN_TEST(test_repeated_member_ticks_once);
#if PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_removal_preserves_latest_surviving_level_and_direction);
    RUN_TEST(test_irq_ring_closes_when_one_private_block_moves);
    RUN_TEST(test_moving_middle_block_preserves_gpio_slots_and_repairs_irq_ring);
    RUN_TEST(test_group_wires_irq_ring);
#endif
    RUN_TEST(test_group_shared_pads);
    RUN_TEST(test_group_stale_write_does_not_win_priority);
    RUN_TEST(test_pull_open_drain);
    RUN_TEST(test_input_sync_bypass);
    RUN_TEST(test_sm_mask_enabled);
    RUN_TEST(test_group_enable_sm_mask_in_sync);
    RUN_TEST(test_two_instances_are_independent);
    return UNITY_END();
}
