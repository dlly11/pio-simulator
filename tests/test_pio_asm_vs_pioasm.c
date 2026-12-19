/* SPDX-License-Identifier: MIT */
/* Compare assembled words and metadata with the SDK tool on both targets. */
#include "unity.h"

#include "pio_asm.h"

#include "config.pio.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TESTS_PIO_DIR
#error "TESTS_PIO_DIR must be defined (path to the .pio corpus)"
#endif
void setUp(void) { (void)0; }
void tearDown(void) { (void)0; }

static char *read_source(const char *base)
{
    char path[1024];
    int length = snprintf(path, sizeof(path), "%s/%s.pio", TESTS_PIO_DIR, base);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        (void)fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n < 0 || (uintmax_t)n >= SIZE_MAX || fseek(f, 0, SEEK_SET) != 0) {
        (void)fclose(f);
        return NULL;
    }
    char *buf = calloc((size_t)n + 1U, 1);
    if (buf == NULL) {
        (void)fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)n, f);
    if (got != (size_t)n) {
        free(buf);
        (void)fclose(f);
        return NULL;
    }
    (void)fclose(f);
    return buf;
}

typedef struct {
    const char *base;
    const char *name;
    int origin;
    int version;
    int gpio_ranges;
    uint8_t wrap_target;
    uint8_t wrap;
    uint8_t sideset_size;
    bool sideset_opt;
    bool sideset_pindirs;
    uint8_t count;
    uint16_t insns[PIO_ASM_MAX_INSNS];
    uint8_t public_count;
    pio_public_label_t labels[PIO_ASM_MAX_PUBLIC];
} golden_program_t;

static const golden_program_t CORPUS[] = {
#include "corpus.inc"
};

static void check_labels(const golden_program_t *ref, const pio_program_t *actual)
{
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(ref->public_count, actual->public_count, ref->name);
    for (uint8_t i = 0; i < ref->public_count; i++) {
        const pio_public_label_t *expected = &ref->labels[i];
        int index = -1;
        for (uint8_t j = 0; j < actual->public_count; j++) {
            if (strcmp(expected->name, actual->public_labels[j].name) == 0) {
                index = actual->public_labels[j].index;
                break;
            }
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(expected->index, index, expected->name);
    }
}

static void check_program(const golden_program_t *ref)
{
    char *src = read_source(ref->base);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, ref->base);
    pio_program_t p;
    bool ok = pio_asm_assemble(src, ref->name, &p);
    free(src);
    if (!ok) {
        char msg[256];
        (void)snprintf(msg, sizeof(msg), "%.50s.pio:%d %.40s: %.120s", ref->base, p.error_line,
                       ref->name, p.error);
        TEST_FAIL_MESSAGE(msg);
    }
    const char *name = ref->name;
    TEST_ASSERT_EQUAL_STRING_MESSAGE(name, p.name, ref->base);
    TEST_ASSERT_EQUAL_INT_MESSAGE(ref->origin, p.has_origin ? (int)p.origin : -1, name);
    if (ref->version >= 0) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            ref->version, p.pio_version < 0 ? PIO_SIM_PIO_VERSION : p.pio_version, name);
    }
    if (ref->gpio_ranges >= 0) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(ref->gpio_ranges, p.used_gpio_ranges, name);
    }
    check_labels(ref, &p);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(ref->count, p.count, name);
    TEST_ASSERT_EQUAL_HEX16_ARRAY_MESSAGE(ref->insns, p.insns, p.count, name);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(ref->wrap_target, p.wrap_bottom, name);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(ref->wrap, p.wrap_top, name);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(ref->sideset_size, p.sideset_bits, name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(ref->sideset_opt, p.sideset_opt, name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(ref->sideset_pindirs, p.sideset_pindirs, name);
}

static void test_corpus_encodings_match_pioasm(void)
{
    for (size_t i = 0; i < sizeof(CORPUS) / sizeof(CORPUS[0]); i++) {
        check_program(&CORPUS[i]);
    }
}

static void test_c_sdk_configuration(void)
{
    char *src = read_source("config");
    TEST_ASSERT_NOT_NULL(src);
    pio_program_t program;
    bool ok = pio_asm_assemble(src, NULL, &program);
    free(src);
    TEST_ASSERT_TRUE_MESSAGE(ok, program.error);
    pio_sim_t pio;
    pio_sim_init(&pio);
    TEST_ASSERT_TRUE(pio_asm_load_program_at_origin(&pio, 0, &program));
    pio_asm_apply_program_config(&pio, 0, &program);
    pio_sm_config actual = pio_sim_sm_get_config(&pio, 0);
    pio_sm_config sdk = configtest_program_get_default_config((uint)configtest_program.origin);
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.wrap_top, actual.wrap_top, "wrap_top");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.wrap_bottom, actual.wrap_bottom, "wrap_bottom");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.sideset_total_bits, actual.sideset_total_bits,
                                  "sideset_total_bits");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.sideset_opt, actual.sideset_opt, "sideset_opt");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.sideset_pindirs, actual.sideset_pindirs, "sideset_pindirs");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.in_count, actual.in_count, "in_count");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.in_dir, actual.in_dir, "in_dir");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.autopush, actual.autopush, "autopush");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.push_thresh, actual.push_thresh, "push_thresh");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.out_count, actual.out_count, "out_count");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.out_dir, actual.out_dir, "out_dir");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.autopull, actual.autopull, "autopull");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.pull_thresh, actual.pull_thresh, "pull_thresh");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.set_count, actual.set_count, "set_count");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.fifo_join, actual.fifo_join, "fifo_join");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.status_sel, actual.status_sel, "status_sel");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.status_n, actual.status_n, "status_n");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.clkdiv_int, actual.clkdiv_int, "clkdiv_int");
    TEST_ASSERT_EQUAL_INT_MESSAGE(sdk.clkdiv_frac, actual.clkdiv_frac, "clkdiv_frac");
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_corpus_encodings_match_pioasm);
    RUN_TEST(test_c_sdk_configuration);
    return UNITY_END();
}
