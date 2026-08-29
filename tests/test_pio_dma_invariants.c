/* test_pio_dma_invariants.c — datasheet property invariants for the DMA model.
 *
 * test_pio_dma.c checks concrete scenarios (a specific ring, a specific chain,
 * a specific abort). This file checks the *invariants* those scenarios are
 * instances of, swept over element size, ring size, transfer count and
 * stop point, so a regression that only shows up at an untested combination is
 * still caught. Three properties, each straight from the RP2040/RP2350
 * datasheet's account of a channel:
 *
 *  P1  A chain of channels, between them, moves every source byte exactly once
 *      and in order — no byte dropped or duplicated at a chain boundary.
 *  P2  A ring-wrapped address never leaves its naturally aligned 2^ring_size
 *      window: bytes outside the window are never written.
 *  P3  Aborting mid-run is exact accounting: the elements the channel reports
 *      as still pending (trans_count) plus the bytes actually written back the
 *      full programmed count — a channel neither loses a completed element nor
 *      claims one it did not move.
 *
 * All three use unpaced (TREQ_FORCE) mem-to-mem transfers, which move exactly
 * one element per pio_dma_tick for a single ready channel, so "ticks" and
 * "elements moved" are the same quantity and the accounting is observable.
 */

#include "unity.h"

#include "pio_chip.h"
#include "pio_dma.h"
#include "pio_sim.h"

#include <string.h>

static pio_sim_t pio;
static pio_dma_t dma;

void setUp(void)
{
    pio_sim_init(&pio);
    pio_sim_t *blocks[] = {&pio};
    pio_dma_init(&dma, blocks, 1);
}

void tearDown(void) { (void)0; }

static uint8_t elem_bytes_of(pio_dma_size_t s) { return (uint8_t)(1U << (unsigned)s); }

/* Run the controller until no channel is busy, or a tick budget is spent (a
 * stuck channel must not hang the suite). Returns the ticks consumed. */
static uint32_t run_to_idle(uint32_t budget)
{
    for (uint32_t t = 0; t < budget; t++) {
        bool any = false;
        for (uint8_t c = 0; c < PIO_SIM_DMA_NUM_CHANNELS; c++) {
            if (pio_dma_channel_is_busy(&dma, c)) {
                any = true;
                break;
            }
        }
        if (!any) {
            return t;
        }
        (void)pio_dma_tick(&dma);
    }
    return budget;
}

/* ── P1: a chain preserves the byte stream ──────────────────────────────────── */

/* Split a contiguous source buffer into `nseg` segments, one per DMA channel,
 * chained 0->1->...->(nseg-1). Trigger only channel 0; the completion of each
 * channel chain-triggers the next. The reassembled destination must equal the
 * source byte-for-byte, which can only hold if every chain boundary handed off
 * without dropping or repeating an element. Swept over element size and split. */
static void chain_preserves_stream(pio_dma_size_t size, uint8_t nseg, const uint32_t *seg_elems)
{
    const uint8_t eb = elem_bytes_of(size);
    uint32_t total_elems = 0;
    for (uint8_t s = 0; s < nseg; s++) {
        total_elems += seg_elems[s];
    }
    const uint32_t total_bytes = total_elems * eb;
    TEST_ASSERT_TRUE(total_bytes <= 256U);

    static _Alignas(4) unsigned char src[256];
    static _Alignas(4) unsigned char dst[256];
    memset(dst, 0xA5U, sizeof(dst)); /* sentinel across the whole buffer */
    for (uint32_t i = 0; i < total_bytes; i++) {
        src[i] = (unsigned char)(0x80U ^ (i * 7U + 3U)); /* non-trivial, position-dependent */
    }

    uint32_t off = 0;
    for (uint8_t s = 0; s < nseg; s++) {
        dma_channel_config c = pio_dma_channel_get_default_config(s);
        channel_config_set_transfer_data_size(&c, size);
        channel_config_set_read_increment(&c, true);
        channel_config_set_write_increment(&c, true);
        channel_config_set_dreq(&c, PIO_DMA_TREQ_FORCE);
        /* Last segment chains to itself (no chain); others chain to the next. */
        channel_config_set_chain_to(&c, (uint8_t)((s + 1U < nseg) ? (s + 1U) : s));
        const bool trigger = (s == 0U); /* only the head starts; the rest are chained in */
        pio_dma_channel_configure(&dma, s, &c, pio_dma_addr_mem(&dst[off]),
                                  pio_dma_addr_mem(&src[off]), seg_elems[s], trigger);
        off += seg_elems[s] * eb;
    }

    const uint32_t ticks = run_to_idle(total_elems + 16U);
    TEST_ASSERT_EQUAL_UINT32(total_elems, ticks); /* one element per tick, no stall */
    TEST_ASSERT_EQUAL_HEX8_ARRAY(src, dst, total_bytes);
    /* And nothing spilled past the reassembled stream. */
    for (uint32_t i = total_bytes; i < 256U; i++) {
        TEST_ASSERT_EQUAL_HEX8(0xA5U, dst[i]);
    }
}

static void test_chain_preserves_byte_stream(void)
{
    const uint32_t split3[3] = {5U, 1U, 7U}; /* a 1-element middle segment is the tricky one */
    const uint32_t split2[2] = {8U, 8U};
    const uint32_t split4[4] = {3U, 4U, 2U, 6U};
    chain_preserves_stream(DMA_SIZE_32, 3, split3);
    chain_preserves_stream(DMA_SIZE_8, 3, split3);
    chain_preserves_stream(DMA_SIZE_16, 2, split2);
    chain_preserves_stream(DMA_SIZE_32, 4, split4);
    chain_preserves_stream(DMA_SIZE_8, 4, split4);
}

/* ── P2: a ring wrap never leaves its window ─────────────────────────────────── */

/* A write-side ring of 2^ring_size bytes, fed more elements than the window
 * holds, must confine every write to [base, base + 2^ring_size): bytes outside
 * that window keep their sentinel. (The window is the naturally aligned block
 * containing the initial write cursor; we align the destination so the window
 * is the front of the buffer.) The read side increments freely over a longer
 * source, so the channel genuinely wraps several times. */
static void ring_confines_writes(pio_dma_size_t size, uint8_t ring_size)
{
    const uint8_t eb = elem_bytes_of(size);
    const uint32_t window = 1U << ring_size;
    TEST_ASSERT_TRUE(window <= 16U);
    TEST_ASSERT_TRUE(window >= eb); /* a window smaller than one element is degenerate */

    /* Overrun the window ~3x so a leak past it would land somewhere in the tail. */
    const uint32_t count = (window / eb) * 3U + 1U;
    static _Alignas(4) unsigned char src[256];
    for (uint32_t i = 0; i < sizeof(src); i++) {
        src[i] = (unsigned char)(i + 1U);
    }
    /* 16-byte alignment covers every ring_size we sweep (<=4). */
    static _Alignas(16) unsigned char dst[64];
    memset(dst, 0xC3U, sizeof(dst)); /* sentinel everywhere */

    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, size);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, true);
    channel_config_set_ring(&c, true, ring_size); /* wrap the WRITE address */
    channel_config_set_dreq(&c, PIO_DMA_TREQ_FORCE);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), count,
                              true);

    const uint32_t ticks = run_to_idle(count + 16U);
    TEST_ASSERT_EQUAL_UINT32(count, ticks);

    /* The invariant: every byte at or beyond the window is untouched. */
    for (uint32_t i = window; i < sizeof(dst); i++) {
        TEST_ASSERT_EQUAL_HEX8(0xC3U, dst[i]);
    }
    /* And the window did receive data (guard against a vacuous pass). */
    bool changed = false;
    for (uint32_t i = 0; i < window; i++) {
        if (dst[i] != 0xC3U) {
            changed = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(changed);
}

static void test_ring_confines_writes_to_window(void)
{
    for (uint8_t rs = 2U; rs <= 4U; rs++) { /* 4, 8, 16-byte windows */
        ring_confines_writes(DMA_SIZE_32, rs);
        ring_confines_writes(DMA_SIZE_16, rs);
        ring_confines_writes(DMA_SIZE_8, rs);
    }
}

/* ── P3: abort accounting is exact ───────────────────────────────────────────── */

/* Program N elements, tick exactly K (< N) so K elements move, then abort. The
 * channel must report N-K still pending, and exactly K*elem_bytes must have been
 * written to the destination (the rest keeps its sentinel). Swept over element
 * size and stop point, including the boundaries K=0 and K=N-1. */
static void abort_accounts_exactly(pio_dma_size_t size, uint32_t n, uint32_t k)
{
    const uint8_t eb = elem_bytes_of(size);
    TEST_ASSERT_TRUE(k < n);
    const uint32_t nbytes = n * eb;
    TEST_ASSERT_TRUE(nbytes <= 128U);

    static _Alignas(4) unsigned char src[128];
    static _Alignas(4) unsigned char dst[128];
    for (uint32_t i = 0; i < nbytes; i++) {
        src[i] = (unsigned char)(i * 5U + 1U);
        dst[i] = 0x5AU; /* sentinel */
    }

    dma_channel_config c = pio_dma_channel_get_default_config(0);
    channel_config_set_transfer_data_size(&c, size);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, PIO_DMA_TREQ_FORCE);
    pio_dma_channel_configure(&dma, 0, &c, pio_dma_addr_mem(dst), pio_dma_addr_mem(src), n, true);

    for (uint32_t t = 0; t < k; t++) {
        TEST_ASSERT_TRUE(pio_dma_channel_is_busy(&dma, 0));
        TEST_ASSERT_TRUE(pio_dma_tick(&dma)); /* one element moved */
    }
    pio_dma_channel_abort(&dma, 0);
    TEST_ASSERT_FALSE(pio_dma_channel_is_busy(&dma, 0));

    /* Reported pending count reflects exactly the k that moved. */
    TEST_ASSERT_EQUAL_UINT32(n - k, pio_dma_channel_get_trans_count(&dma, 0));

    /* And exactly k*eb bytes were written: the prefix matches the source, the
     * tail keeps its sentinel. That is elements-moved == bytes-moved / eb. */
    const uint32_t moved = k * eb;
    for (uint32_t i = 0; i < nbytes; i++) {
        if (i < moved) {
            TEST_ASSERT_EQUAL_HEX8(src[i], dst[i]);
        } else {
            TEST_ASSERT_EQUAL_HEX8(0x5AU, dst[i]);
        }
    }
}

static void test_abort_accounting_is_exact(void)
{
    const pio_dma_size_t sizes[3] = {DMA_SIZE_8, DMA_SIZE_16, DMA_SIZE_32};
    for (uint8_t si = 0; si < 3U; si++) {
        const uint32_t n = 12U;
        for (uint32_t k = 0; k < n; k++) { /* every stop point incl. 0 and n-1 */
            abort_accounts_exactly(sizes[si], n, k);
        }
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_chain_preserves_byte_stream);
    RUN_TEST(test_ring_confines_writes_to_window);
    RUN_TEST(test_abort_accounting_is_exact);
    return UNITY_END();
}
