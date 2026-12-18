/* SPDX-License-Identifier: MIT */
/* Compare assembled words and metadata with the SDK tool on both targets. */
#include "unity.h"

#include "pio_asm.h"

#include "config.pio.h"
#include "corpus_list.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TESTS_PIO_DIR
#error "TESTS_PIO_DIR must be defined (path to the .pio corpus)"
#endif
#ifndef PIOASM_JSON_DIR
#error "PIOASM_JSON_DIR must be defined (path to the generated golden JSON)"
#endif

void setUp(void) { (void)0; }
void tearDown(void) { (void)0; }

/* Read a source file or generated JSON. The caller frees the buffer. */
static char *read_file(const char *dir, const char *base, const char *ext)
{
    char path[1024];
    int length = snprintf(path, sizeof(path), "%s/%s%s", dir, base, ext);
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

/* One program parsed out of a pioasm JSON document. */
typedef struct {
    char name[64];
    uint16_t insns[PIO_ASM_MAX_INSNS];
    int count;
    int origin;
    const char *labels, *labels_end;
    int wrap_target;
    int wrap;
    int sideset_size;
    bool sideset_opt;
    bool sideset_pindirs;
    const char *next; /* scan cursor just past this program's name */
} json_program_t;

/* Read an integer that follows `"<key>":` starting at or after `from`, bounded
 * by `end`. Returns the value, or `dflt` if the key is absent before `end`. */
static int json_int_after(const char *from, const char *end, const char *key, int dflt)
{
    char pat[64];
    (void)snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (p == NULL || p >= end) {
        return dflt;
    }
    p = strchr(p, ':');
    if (p == NULL || p >= end) {
        return dflt;
    }
    return (int)strtol(p + 1, NULL, 10);
}

/* True if `"<key>": true` appears between `from` and `end`. */
static bool json_bool_after(const char *from, const char *end, const char *key)
{
    char pat[64];
    (void)snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (p == NULL || p >= end) {
        return false;
    }
    const char *t = strstr(p, "true");
    const char *f = strstr(p, "false");
    /* Whichever literal comes first after the colon wins (and must precede end). */
    if (t != NULL && t < end && (f == NULL || t < f)) {
        return true;
    }
    return false;
}

/* Find the next program object after `cursor` in a pioasm JSON document and fill
 * `out`. Returns false when no further program is present. */
static bool next_json_program(const char *cursor, json_program_t *out)
{
    const char *name = strstr(cursor, "\"name\"");
    if (name == NULL) {
        return false;
    }
    const char *q1 = strchr(name + 6, '"');
    if (q1 == NULL) {
        return false;
    }
    const char *q2 = strchr(q1 + 1, '"');
    if (q2 == NULL) {
        return false;
    }
    size_t len = (size_t)(q2 - (q1 + 1));
    if (len >= sizeof(out->name)) {
        len = sizeof(out->name) - 1U;
    }
    memcpy(out->name, q1 + 1, len);
    out->name[len] = '\0';
    out->next = q2 + 1;

    /* This program's fields live before the next program's "name" (or EOF). */
    const char *next_name = strstr(q2 + 1, "\"name\"");
    const char *end = (next_name != NULL) ? next_name : (cursor + strlen(cursor));

    out->origin = json_int_after(q2, end, "origin", -1);
    out->labels = strstr(q2, "\"publicLabels\"");
    out->labels_end = out->labels == NULL ? NULL : strchr(out->labels, '}');
    out->wrap_target = json_int_after(q2, end, "wrapTarget", 0);
    out->wrap = json_int_after(q2, end, "wrap", 0);
    out->sideset_size = json_int_after(q2, end, "size", 0); /* inside "sideset" */
    out->sideset_opt = json_bool_after(q2, end, "optional");
    out->sideset_pindirs = json_bool_after(q2, end, "pindirs");

    /* Instruction words: every `"hex": "XXXX"` up to the next program. */
    out->count = 0;
    const char *p = strstr(q2, "\"instructions\"");
    if (p != NULL && p < end) {
        while (out->count < (int)PIO_ASM_MAX_INSNS) {
            const char *h = strstr(p, "\"hex\"");
            if (h == NULL || h >= end) {
                break;
            }
            const char *hq = strchr(h + 5, '"'); /* opening quote of the value */
            if (hq == NULL) {
                break;
            }
            out->insns[out->count] = (uint16_t)strtol(hq + 1, NULL, 16);
            out->count++;
            p = hq + 1;
        }
    }
    return true;
}

/* Cross-check one corpus basename: every program pioasm emitted must assemble to
 * the identical instruction words (and wrap/side-set) under pio_asm. */
static void check_corpus_file(const char *base)
{
    char *src = read_file(TESTS_PIO_DIR, base, ".pio");
    TEST_ASSERT_NOT_NULL_MESSAGE(src, base);
    char *json = read_file(PIOASM_JSON_DIR, base, ".json");
    TEST_ASSERT_NOT_NULL_MESSAGE(json, base);

    int programs = 0;
    const char *cursor = strstr(json, "\"programs\"");
    TEST_ASSERT_NOT_NULL_MESSAGE(cursor, base);

    json_program_t jp;
    while (next_json_program(cursor, &jp)) {
        cursor = jp.next;
        programs++;

        char msg[256];
        pio_program_t p;
        (void)snprintf(msg, sizeof(msg), "%s.pio: pio_asm rejected program '%s'", base, jp.name);
        if (!pio_asm_assemble(src, jp.name, &p)) {
            (void)snprintf(msg, sizeof(msg), "%.50s.pio:%d %.40s: %.120s", base, p.error_line,
                           jp.name, p.error);
            TEST_FAIL_MESSAGE(msg);
        }
        TEST_ASSERT_EQUAL_STRING_MESSAGE(jp.name, p.name, base);
        TEST_ASSERT_EQUAL_INT_MESSAGE(jp.origin, p.has_origin ? (int)p.origin : -1, base);
        TEST_ASSERT_NOT_NULL_MESSAGE(jp.labels, base);
        TEST_ASSERT_NOT_NULL_MESSAGE(jp.labels_end, base);
        const char *key = strchr(jp.labels, '{');
        TEST_ASSERT_NOT_NULL_MESSAGE(key, base);
        unsigned label_count = 0;
        while (key < jp.labels_end) {
            if (*key++ == ':') {
                label_count++;
            }
        }
        TEST_ASSERT_EQUAL_UINT_MESSAGE(label_count, p.public_count, base);
        for (uint8_t i = 0; i < p.public_count; i++) {
            const pio_public_label_t *label = &p.public_labels[i];
            int index = json_int_after(jp.labels, jp.labels_end, label->name, -1);
            TEST_ASSERT_EQUAL_INT_MESSAGE(index, label->index, label->name);
        }

        (void)snprintf(msg, sizeof(msg), "%s.pio:%s instruction count (pio_asm=%u pioasm=%d)", base,
                       jp.name, p.count, jp.count);
        TEST_ASSERT_EQUAL_INT_MESSAGE(jp.count, (int)p.count, msg);

        for (int i = 0; i < jp.count; i++) {
            (void)snprintf(msg, sizeof(msg), "%s.pio:%s[%d] pio_asm=0x%04X pioasm=0x%04X", base,
                           jp.name, i, p.insns[i], jp.insns[i]);
            TEST_ASSERT_EQUAL_HEX16_MESSAGE(jp.insns[i], p.insns[i], msg);
        }

        /* Wrap targets are program-relative instruction indices in both. */
        (void)snprintf(msg, sizeof(msg), "%s.pio:%s wrap_target", base, jp.name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(jp.wrap_target, (int)p.wrap_bottom, msg);
        (void)snprintf(msg, sizeof(msg), "%s.pio:%s wrap", base, jp.name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(jp.wrap, (int)p.wrap_top, msg);

        /* pioasm's side-set "size" already folds in the optional bit, matching
         * pio_asm's sideset_bits (data bits + opt). */
        (void)snprintf(msg, sizeof(msg), "%s.pio:%s sideset_bits", base, jp.name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(jp.sideset_size, (int)p.sideset_bits, msg);
        (void)snprintf(msg, sizeof(msg), "%s.pio:%s sideset_opt", base, jp.name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(jp.sideset_opt ? 1 : 0, p.sideset_opt ? 1 : 0, msg);
        (void)snprintf(msg, sizeof(msg), "%s.pio:%s sideset_pindirs", base, jp.name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(jp.sideset_pindirs ? 1 : 0, p.sideset_pindirs ? 1 : 0, msg);
    }

    char msg[128];
    (void)snprintf(msg, sizeof(msg), "%s.pio: no programs found in golden JSON", base);
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(0, programs, msg);

    free(src);
    free(json);
}

static void test_corpus_encodings_match_pioasm(void)
{
    for (size_t i = 0; i < sizeof(CORPUS) / sizeof(CORPUS[0]); i++) {
        check_corpus_file(CORPUS[i]);
    }
}

static void test_c_sdk_configuration(void)
{
    char *src = read_file(TESTS_PIO_DIR, "config", ".pio");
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
