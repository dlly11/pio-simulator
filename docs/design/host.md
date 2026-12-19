# Scheduled host actions and GPIO debugging

[Tool overview](../design.md) · [CLI options](cli.md) · [Whole-chip tracing](dma-trace.md)

## Simulate firmware without a callback

Each action is due immediately before the local tick with the specified
zero-based cycle number. A write at cycle 0 can satisfy a `pull` on the
first tick. An RX read at cycle 3 sees three completed clocks.

This example takes a fresh block with `pull / mov isr, osr / push` loaded
and configured on SM0. It enables the machine, supplies the word, checks
the reply, then disables the machine. Each row takes effect
before the next tick.

```c
static bool echo_reply(pio_sim_t *pio)
{
    uint32_t reply = 0;
    const pio_host_action_t actions[] = {
        {0, PIO_HOST_ENABLE, 0, 1, NULL},
        {0, PIO_HOST_TX, 0, 42, NULL},
        {3, PIO_HOST_EXPECT_RX, 0, 42, &reply},
        {3, PIO_HOST_ENABLE, 0, 0, NULL},
    };
    pio_host_schedule_t schedule;
    if (!pio_host_schedule_init(&schedule, pio, actions, 4)) {
        return false;
    }
    while (schedule.next < schedule.count) {
        if (pio_host_tick(&schedule, NULL) != PIO_HOST_OK) {
            return false;
        }
    }
    return reply == 42;
}
```

Use `PIO_HOST_RX` to read without comparing. An optional readback pointer
receives the word for either kind of read. `PIO_HOST_IRQ` sets or clears an
IRQ flag by number. `PIO_HOST_ENABLE` changes the machine's enable bit
without restarting its clock divider.

Initialisation validates all indices, binary values, ordering and past
cycles before replacing the old schedule. Keep the block, action array
and readback storage alive. Tied actions run in array order. A failed
operation leaves earlier effects in place, including a mismatched read.
Inspect `schedule.status`, `schedule.next` and `schedule.last_read`.
Reinitialise to start again.

Pass a `pio_block_tick_t` pointer to `pio_host_tick` for a clock record.
For groups or chips call `pio_host_apply` once per active block, then use
one group or chip tick. A missed event reports `PIO_HOST_MISSED`. Schedule
application belongs at a clock boundary outside instruction and device hooks.

## Capture a trigger

Keep a caller-sized ring of previous snapshots without writing a trace on
every clock. On the triggering boundary, begin a VCD writer and call
`pio_vcd_history_trigger` in place of `pio_vcd_history_push`. This writes
the ring in chronological order followed by the trigger. Further pushes
stream directly to the same writer. The caller chooses how many additional
clocks to run and calls `pio_vcd_end` before closing the file.

```c
static bool trace_first_stall(pio_sim_t *pio, FILE *stream, uint64_t hz)
{
    pio_sim_snapshot_t previous[32];
    pio_vcd_history_t history;
    pio_vcd_t writer;
    if (!pio_vcd_history_init(&history, previous, 32)) {
        return false;
    }
    for (unsigned i = 0; i < 1000; i++) {
        pio_block_tick_t tick;
        if (!pio_sim_tick_capture(pio, &tick)) {
            return false;
        }
        if (tick.action[0].step == PIO_STEP_STALL) {
            if (!pio_vcd_begin(&writer, stream, hz, UINT64_MAX, 1)) {
                return false;
            }
            bool ok = pio_vcd_history_trigger(&history, &writer, &tick.end);
            return pio_vcd_end(&writer) && ok;
        }
        if (!pio_vcd_history_push(&history, &tick.end)) {
            return false;
        }
    }
    return false;
}
```

Use `pio_sim_breakpoint_matches` with a recorded tick to trigger on a
breakpoint without advancing twice. A failed custom assertion can use
the same trigger. With the CLI, this command keeps up to 16 clocks before
the first stall and continues through clock 100.

```sh
./build/pio-sim tests/pio/uart_tx.pio --out 0,1 --side 0 --drive 0 \
  --tx 65 --cycles 100 --vcd stall.vcd --history 16 --trigger-stall
```

## Identify opposing drivers

`tick.conflicts.pins` contains one bit per absolute GPIO. For a flagged
pin, `pio_gpio_conflict(&tick, pin, &info)` returns its clock and the masks
of local state machines writing low and high. Read the records for each
block sharing those pads to identify writers across blocks. The chip VCD
also includes `gpioN_conflict` for each selected pin.

A conflict can mean opposite PIO writes on an enabled output or an external
driver opposing the chip's resolved drive. `info.external` identifies the
latter. `info.chip_high` is the chip's selected level. Mux routing, output
overrides, disabled outputs and isolation affect the result. Pulls and
released external pins do not count as drivers. Writer masks describe this
clock's writes, including sticky outputs. A retained latch or peripheral
can oppose an external driver with no current SM writer.

The diagnostic leaves the digital priority rules intact. For example, a
high chip drive wins over an external low. The CLI reports the clock,
GPIO, chip and external levels and active SM writers with
`--warn-contention`. Use `--fail-contention` to make the first conflict
a test failure and optionally trigger a waveform.
