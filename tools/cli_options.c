/* SPDX-License-Identifier: MIT */
#include "pio_cli.h"

#include <stdlib.h>
#include <string.h>

typedef enum {
    OPT_PROGRAM,
    OPT_LIST_CONSTANTS,
    OPT_DEBUG,
    OPT_CYCLES,
    OPT_SM,
    OPT_GPIO_BASE,
    OPT_IN,
    OPT_JMP,
    OPT_SIDE,
    OPT_OUT,
    OPT_OUT_SHIFT,
    OPT_SET,
    OPT_DRIVE,
    OPT_PULL_UP,
    OPT_INITIAL,
    OPT_TX,
    OPT_STIMULUS,
    OPT_ACTIONS,
    OPT_BREAK_LABEL,
    OPT_BREAK_LINE,
    OPT_EXECUTE_LABEL,
    OPT_EXECUTE_LINE,
    OPT_COMMIT_LABEL,
    OPT_COMMIT_LINE,
    OPT_EXPECT_PIN,
    OPT_EXPECT_RX,
    OPT_EXPECT_UART,
    OPT_EXPECT_SPI,
    OPT_EXPECT_I2C,
    OPT_EXPECT_WS2812,
    OPT_REPLAY,
    OPT_INPUT,
    OPT_COMPARE,
    OPT_TOLERANCE,
    OPT_HZ,
    OPT_WARN_CONTENTION,
    OPT_FAIL_CONTENTION,
    OPT_VCD,
    OPT_HISTORY,
    OPT_TRIGGER_STALL,
    OPT_PROFILE,
    OPT_COUNT
} option_t;

static const struct {
    const char *name;
    const char *parameter;
    const char *description;
    bool repeat;
} flags[OPT_COUNT] = {
    [OPT_PROGRAM] = {"--program", "NAME", "Select a named program (default first)", false},
    [OPT_LIST_CONSTANTS] = {"--list-constants", "", "List public constants as CSV and exit", false},
    [OPT_DEBUG] = {"--debug", "", "Interactive debugger on stdin. Type help for commands", false},
    [OPT_CYCLES] = {"--cycles", "N", "Clock budget (required in batch, default 1000000 in debug)",
                    false},
    [OPT_SM] = {"--sm", "S", "State machine index (default 0)", false},
    [OPT_GPIO_BASE] = {"--gpio-base", "B", "GPIO window base (0, or 16 on RP2350)", false},
    [OPT_IN] = {"--in", "G", "IN base GPIO", false},
    [OPT_JMP] = {"--jmp", "G", "JMP PIN GPIO", false},
    [OPT_SIDE] = {"--side", "G", "Side-set base GPIO", false},
    [OPT_OUT] = {"--out", "G,N", "OUT base and width (1..32)", false},
    [OPT_OUT_SHIFT] = {"--out-shift", "DIR[,N]", "left or right, optionally autopull every N bits",
                       false},
    [OPT_SET] = {"--set", "G,N", "SET base and width (1..5)", false},
    [OPT_DRIVE] = {"--drive", "G[,N]", "Enable GPIO outputs at startup", true},
    [OPT_PULL_UP] = {"--pull-up", "G", "Enable a weak pull-up, e.g. on an I2C line", true},
    [OPT_INITIAL] = {"--initial", "G,V", "Prime an external GPIO level before enabling the SM",
                     true},
    [OPT_TX] = {"--tx", "WORD", "Preload a TX word", true},
    [OPT_STIMULUS] = {"--stimulus", "FILE", "Read cycle,pin,drive CSV", false},
    [OPT_ACTIONS] = {"--actions", "FILE", "Read cycle,action,index,value CSV", false},
    [OPT_BREAK_LABEL] = {"--break-label", "NAME", "Stop when the PC reaches a label", true},
    [OPT_BREAK_LINE] = {"--break-line", "L", "Stop when the PC reaches an instruction line", true},
    [OPT_EXECUTE_LABEL] = {"--execute-label", "NAME", "Stop on a fetched attempt, including stalls",
                           true},
    [OPT_EXECUTE_LINE] = {"--execute-line", "L", "Stop on a fetched attempt at a line", true},
    [OPT_COMMIT_LABEL] = {"--commit-label", "NAME", "Stop on a fetched commit at a label", true},
    [OPT_COMMIT_LINE] = {"--commit-line", "L", "Stop on a fetched commit at a line", true},
    [OPT_EXPECT_PIN] = {"--expect-pin", "T,G,V", "Require a level after T clocks", true},
    [OPT_EXPECT_RX] = {"--expect-rx", "WORD", "Require the exact final RX queue in order", true},
    [OPT_EXPECT_UART] = {"--expect-uart", "SPEC", "GPIO,BIT_TICKS,BYTE[,BYTE...] (8N1)", true},
    [OPT_EXPECT_SPI] = {"--expect-spi", "SPEC",
                        "SCK,DATA,MODE,HALF_TICKS,BYTE[,BYTE...][,cs=G][,lsb]", true},
    [OPT_EXPECT_I2C] = {"--expect-i2c", "SPEC", "SCL,SDA,LOW,HIGH,BYTE:ack[,BYTE:ack...]", true},
    [OPT_EXPECT_WS2812] = {"--expect-ws2812", "SPEC", "GPIO,T0H,T1H,PERIOD,RESET,PIXEL[,PIXEL...]",
                           true},
    [OPT_REPLAY] = {"--replay", "FILE", "Import logic analyser CSV with cycle or Time [s] column",
                    false},
    [OPT_INPUT] = {"--input", "G", "Replay a measured GPIO input", true},
    [OPT_COMPARE] = {"--compare", "G", "Compare a GPIO output to the capture", true},
    [OPT_TOLERANCE] = {"--tolerance", "N", "Allow output edges to differ by N clocks", false},
    [OPT_HZ] = {"--hz", "HZ", "System clock rate for timestamps and VCD", false},
    [OPT_WARN_CONTENTION] = {"--warn-contention", "", "Report opposing GPIO drivers", false},
    [OPT_FAIL_CONTENTION] = {"--fail-contention", "", "Fail on GPIO contention", false},
    [OPT_VCD] = {"--vcd", "FILE", "Write a new waveform file", false},
    [OPT_HISTORY] = {"--history", "N", "Keep N clocks before a breakpoint or failure for --vcd",
                     false},
    [OPT_TRIGGER_STALL] = {"--trigger-stall", "",
                           "Also trigger --history on the first stalled attempt", false},
    [OPT_PROFILE] = {"--profile", "FILE", "Write a new execution profile CSV", false},
};

void cli_help(void)
{
    (void)puts(
        "Usage\n  pio-sim FILE [--program NAME] --cycles N [OPTIONS]\n"
        "  pio-sim FILE [--program NAME] --debug [--cycles N] [OPTIONS]\n"
        "  pio-sim FILE [--program NAME] --list-constants\n"
        "  pio-sim --help | --version\n\n"
        "Use absolute GPIOs and unsigned decimal or 0x hexadecimal numbers.\n"
        "Events use zero-based cycles. Checks use elapsed clocks. * marks repeatable options.\n");
    for (unsigned i = 0; i < OPT_COUNT; i++) {
        (void)printf("  %-19s %-8s %c %s\n", flags[i].name, flags[i].parameter,
                     flags[i].repeat ? '*' : ' ', flags[i].description);
    }
    (void)puts("\nProtocol checks decode the whole run. Times are system clocks. Append ,tol=N\n"
               "to a SPEC to allow timing error. Use :ack or :nack on each I2C byte.\n"
               "Example  --expect-uart 0,8,0x41,0x42");
}

static bool number_part(const char **cursor, uint64_t *out)
{
    const char *s = *cursor;
    unsigned base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    const char *first = s;
    uint64_t value = 0;
    while (*s != '\0' && *s != ',') {
        unsigned digit;
        if (*s >= '0' && *s <= '9') {
            digit = (unsigned)(*s - '0');
        } else if (*s >= 'A' && *s <= 'F') {
            digit = (unsigned)(*s - 'A') + 10U;
        } else if (*s >= 'a' && *s <= 'f') {
            digit = (unsigned)(*s - 'a') + 10U;
        } else {
            return false;
        }
        if (digit >= base || value > (UINT64_MAX - digit) / base) {
            return false;
        }
        value = (value * base) + digit;
        s++;
    }
    *out = value;
    *cursor = s;
    return s != first;
}

bool cli_number(const char *text, uint64_t maximum, uint64_t *out)
{
    return number_part(&text, out) && *text == '\0' && *out <= maximum;
}

static bool prefix_number(const char **cursor, uint64_t maximum, uint64_t *out)
{
    if (!number_part(cursor, out) || **cursor != ',' || *out > maximum) {
        return false;
    }
    (*cursor)++;
    return true;
}

static bool span(const char *s, uint8_t max_count, bool optional, cli_span_t *out)
{
    uint64_t pin;
    uint64_t count = 1;
    if (!number_part(&s, &pin) || pin >= PIO_SIM_NUM_PINS) {
        return false;
    }
    if (*s == ',') {
        if (!cli_number(s + 1, max_count, &count) || count == 0U ||
            pin + count > PIO_SIM_NUM_PINS) {
            return false;
        }
    } else if (!optional) {
        return false;
    }
    *out = (cli_span_t){(uint8_t)pin, (uint8_t)count};
    return true;
}

static bool add_point(cli_options_t *o, option_t option, const char *arg)
{
    cli_point_t *point = &o->points[o->point_count++];
    point->id = o->point_count;
    if (option == OPT_EXECUTE_LINE || option == OPT_EXECUTE_LABEL) {
        point->resolved.kind = PIO_BREAK_EXECUTE;
    } else if (option == OPT_COMMIT_LINE || option == OPT_COMMIT_LABEL) {
        point->resolved.kind = PIO_BREAK_COMMIT;
    } else {
        point->resolved.kind = PIO_BREAK_PC;
    }
    if (option == OPT_BREAK_LABEL || option == OPT_EXECUTE_LABEL || option == OPT_COMMIT_LABEL) {
        point->label = arg;
        return true;
    }
    uint64_t line;
    if (!cli_number(arg, UINT32_MAX, &line) || line == 0U) {
        return false;
    }
    point->line = (uint32_t)line;
    return true;
}

static bool add_check(cli_options_t *o, const char *arg)
{
    uint64_t time;
    uint64_t pin;
    uint64_t level;
    if (!prefix_number(&arg, UINT64_MAX, &time) ||
        !prefix_number(&arg, PIO_SIM_NUM_PINS - 1U, &pin) || !cli_number(arg, 1, &level)) {
        return false;
    }
    o->checks[o->check_count] =
        (cli_expectation_t){time, o->check_count, (uint8_t)pin, level != 0U};
    o->check_count++;
    return true;
}

static int by_time(const void *left, const void *right)
{
    const cli_expectation_t *a = left;
    const cli_expectation_t *b = right;
    if (a->tick != b->tick) {
        return a->tick < b->tick ? -1 : 1;
    }
    return (a->order > b->order) - (a->order < b->order);
}

static bool add_repeated(cli_options_t *o, option_t option, const char *arg)
{
    uint64_t value;
    if (option == OPT_TX || option == OPT_EXPECT_RX) {
        uint8_t *n = option == OPT_TX ? &o->tx_count : &o->rx_count;
        uint32_t *queue = option == OPT_TX ? o->tx : o->rx;
        if (*n == PIO_SIM_FIFO_MAX || !cli_number(arg, UINT32_MAX, &value)) {
            return false;
        }
        queue[(*n)++] = (uint32_t)value;
    } else if (option == OPT_INITIAL) {
        uint64_t pin;
        if (!prefix_number(&arg, PIO_SIM_NUM_PINS - 1U, &pin) || !cli_number(arg, 1, &value) ||
            (o->initial_mask & (UINT64_C(1) << pin)) != 0U) {
            return false;
        }
        o->initial_mask |= UINT64_C(1) << pin;
        o->initial_levels |= value << pin;
    } else if (option == OPT_DRIVE) {
        cli_span_t pins;
        if (!span(arg, PIO_SIM_PIN_WINDOW, true, &pins)) {
            return false;
        }
        o->drive |= ((UINT64_C(1) << pins.count) - 1U) << pins.pin;
    } else if (option == OPT_INPUT || option == OPT_COMPARE || option == OPT_PULL_UP) {
        uint64_t *mask =
            option == OPT_PULL_UP ? &o->pull_up : (option == OPT_INPUT ? &o->inputs : &o->compare);
        if (!cli_number(arg, PIO_SIM_NUM_PINS - 1U, &value) ||
            (*mask & (UINT64_C(1) << value)) != 0U) {
            return false;
        }
        *mask |= UINT64_C(1) << value;
    } else if (option == OPT_EXPECT_PIN) {
        return add_check(o, arg);
    } else {
        return add_point(o, option, arg);
    }
    return true;
}

static bool numeric_options(cli_options_t *o, const char *const *args)
{
    const struct {
        uint8_t *out;
        option_t key;
        uint8_t max;
    } small[] = {
        {&o->sm, OPT_SM, PIO_SIM_NUM_SM - 1U},       {&o->base, OPT_GPIO_BASE, 16},
        {&o->in, OPT_IN, PIO_SIM_NUM_PINS - 1U},     {&o->jmp, OPT_JMP, PIO_SIM_NUM_PINS - 1U},
        {&o->side, OPT_SIDE, PIO_SIM_NUM_PINS - 1U},
    };
    uint64_t value;
    for (size_t i = 0; i < sizeof small / sizeof small[0]; i++) {
        const char *arg = args[small[i].key];
        if (arg != NULL) {
            if (!cli_number(arg, small[i].max, &value)) {
                return false;
            }
            *small[i].out = (uint8_t)value;
        }
    }
    if (args[OPT_HZ] != NULL) {
        if (!cli_number(args[OPT_HZ], UINT32_MAX, &value) || value == 0U) {
            return false;
        }
        o->hz = (uint32_t)value;
    }
    if (args[OPT_HISTORY] != NULL) {
        if (!cli_number(args[OPT_HISTORY], SIZE_MAX / sizeof(pio_sim_snapshot_t), &value)) {
            return false;
        }
        o->history = true;
        o->history_count = (size_t)value;
    }
    return (args[OPT_OUT] == NULL || span(args[OPT_OUT], 32, false, &o->out)) &&
           (args[OPT_SET] == NULL || span(args[OPT_SET], 5, false, &o->set)) &&
           (args[OPT_TOLERANCE] == NULL ||
            cli_number(args[OPT_TOLERANCE], UINT64_MAX, &o->tolerance));
}

static cli_status_t usage(const char *message)
{
    (void)fprintf(stderr, "pio-sim: %s\n", message);
    return CLI_USAGE;
}

static bool out_shift(cli_options_t *o, const char *arg)
{
    size_t n = strcspn(arg, ",");
    if (n == 5U && strncmp(arg, "right", n) == 0) {
        o->shift_right = true;
    } else if (n != 4U || strncmp(arg, "left", n) != 0) {
        return false;
    }
    if (arg[n] == ',') {
        uint64_t bits;
        if (!cli_number(arg + n + 1U, 32, &bits) || bits == 0U) {
            return false;
        }
        o->pull_threshold = (uint8_t)bits;
    }
    o->has_out_shift = true;
    return true;
}

static cli_status_t check_options(cli_options_t *o, const char *const *args)
{
    o->program = args[OPT_PROGRAM];
    o->list = args[OPT_LIST_CONSTANTS] != NULL;
    if (o->list) {
        for (unsigned i = 0; i < OPT_COUNT; i++) {
            if (args[i] != NULL && i != OPT_PROGRAM && i != OPT_LIST_CONSTANTS) {
                return usage("--list-constants accepts only FILE and --program");
            }
        }
        return CLI_OK;
    }
    o->debug = args[OPT_DEBUG] != NULL;
    if (o->debug && args[OPT_CYCLES] == NULL) {
        o->cycles = 1000000;
    } else if (args[OPT_CYCLES] == NULL || !cli_number(args[OPT_CYCLES], UINT64_MAX, &o->cycles)) {
        return usage("a run requires --cycles N with an unsigned clock limit");
    }
    if (!numeric_options(o, args)) {
        return usage("invalid number, GPIO span or index");
    }
    if (args[OPT_OUT_SHIFT] != NULL && !out_shift(o, args[OPT_OUT_SHIFT])) {
        return usage("--out-shift needs left or right and an optional bit count from 1 to 32");
    }
    o->stimulus = args[OPT_STIMULUS];
    o->actions = args[OPT_ACTIONS];
    o->replay = args[OPT_REPLAY];
    o->vcd = args[OPT_VCD];
    o->profile = args[OPT_PROFILE];
    o->trigger_stall = args[OPT_TRIGGER_STALL] != NULL;
    o->warn_contention = args[OPT_WARN_CONTENTION] != NULL;
    o->fail_contention = args[OPT_FAIL_CONTENTION] != NULL;
    if ((o->replay == NULL) != ((o->compare | o->inputs) == 0U) ||
        (o->inputs & (o->compare | o->initial_mask)) != 0U ||
        (args[OPT_TOLERANCE] != NULL && o->compare == 0U)) {
        return usage(
            "--replay needs distinct --input or --compare GPIOs. Use --tolerance with --compare");
    }
    if (o->vcd != NULL && o->profile != NULL && strcmp(o->vcd, o->profile) == 0) {
        return usage("--profile and --vcd require distinct files");
    }
    if ((o->history && o->vcd == NULL) || (o->trigger_stall && !o->history)) {
        return usage("--trigger-stall requires --history, and --history requires --vcd");
    }
    qsort(o->checks, o->check_count, sizeof *o->checks, by_time);
    if (o->check_count != 0U && o->checks[o->check_count - 1U].tick > o->cycles) {
        return usage("--expect-pin clock exceeds --cycles");
    }
    return CLI_OK;
}

cli_status_t cli_parse(int argc, char **argv, cli_options_t *o)
{
    if (argc < 2 || strncmp(argv[1], "--", 2) == 0 || argv[1][0] == '\0') {
        return usage("expected a .pio file. Run pio-sim --help for usage");
    }
    pio_clk_tree_t clock;
    pio_clk_init_default(&clock);
    *o = (cli_options_t){.source = argv[1],
                         .in = UINT8_MAX,
                         .jmp = UINT8_MAX,
                         .side = UINT8_MAX,
                         .hz = (uint32_t)pio_clk_sys_hz(&clock)};
    o->checks = calloc((size_t)argc, sizeof *o->checks);
    o->points = calloc((size_t)argc, sizeof *o->points);
    if (o->checks == NULL || o->points == NULL) {
        (void)fprintf(stderr, "pio-sim: allocation failed\n");
        return CLI_IO;
    }
    const char *args[OPT_COUNT] = {0};
    for (int i = 2; i < argc; i++) {
        unsigned key = 0;
        while (key < OPT_COUNT && strcmp(flags[key].name, argv[i]) != 0) {
            key++;
        }
        if (key == OPT_COUNT || (args[key] != NULL && !flags[key].repeat)) {
            (void)fprintf(stderr, "pio-sim: unknown or duplicate option '%s'\n", argv[i]);
            return CLI_USAGE;
        }
        if (flags[key].parameter[0] == '\0') {
            args[key] = argv[i];
            continue;
        }
        i++;
        if (i == argc || argv[i][0] == '\0' || strncmp(argv[i], "--", 2) == 0) {
            (void)fprintf(stderr, "pio-sim: missing or invalid argument for %s\n", flags[key].name);
            return CLI_USAGE;
        }
        if (key >= OPT_EXPECT_UART && key <= OPT_EXPECT_WS2812) {
            static const cli_protocol_kind_t kinds[] = {CLI_UART, CLI_SPI, CLI_I2C, CLI_WS2812};
            cli_status_t status =
                cli_protocol_add(&o->protocols, kinds[key - OPT_EXPECT_UART], argv[i]);
            if (status == CLI_IO) {
                (void)fprintf(stderr, "pio-sim: could not allocate protocol assertion\n");
                return status;
            }
            if (status != CLI_OK) {
                (void)fprintf(stderr, "pio-sim: invalid %s. Expected %s\n", flags[key].name,
                              flags[key].description);
                return status;
            }
        } else if (flags[key].repeat && !add_repeated(o, (option_t)key, argv[i])) {
            (void)fprintf(stderr, "pio-sim: invalid argument for %s\n", flags[key].name);
            return CLI_USAGE;
        }
        args[key] = argv[i];
    }
    return check_options(o, args);
}
