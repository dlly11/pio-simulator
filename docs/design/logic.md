# Logic analyser replay and comparison

[Tool overview](../design.md) · [CLI options](cli.md) · [Protocol decoding](protocols.md)

Use a capture from an external logic analyser to drive simulated inputs
and compare outputs. The separate [Pico reference firmware](../../tests/hardware/README.md)
uses its own multi-mode UART format and `pio_trace` comparison tool.

## Try a capture

Save this synthetic trace as `capture.csv`. GPIO 7 is an input. GPIO 2 is
the expected output. Times are relative to the first row.

```csv
Time [ns],Channel 7,Channel 2
0,1,0
10,0,1
20,1,0
30,0,1
40,1,0
```

Save this program as `toggle.pio`.

```text
.program toggle
set pins, 1
set pins, 0
```

Run at 100 MHz so each row is one clock apart.

```sh
./build/pio-sim toggle.pio --cycles 4 --hz 100000000 --set 2,1 --drive 2 \
  --replay capture.csv --input 7 --compare 2 --expect-pin 1,7,0
```

Select as many columns as needed by repeating `--input` and `--compare`.
Either role can be used alone. A pin has one role per run. The CLI settles
the initial inputs before enabling the machine. Output checks use the
resolved pad levels, including any changes made by the program to output
directions. The clock budget must cover the last row.

## File format

- The first column is `cycle` for decimal clock counts, or `Time [s]`,
  `Time [ms]`, `Time [us]` or `Time [ns]` for decimal times. The first
  timestamp becomes elapsed clock zero. Time columns accept negative
  pre-trigger timestamps and scientific notation.
- Use `gpio2`, `GPIO 2`, `D2` or `Channel 2` for absolute GPIO 2.
  Rename columns to map analyser channels to board pins. Each pin must
  exist on the compiled target and appear once at most.
- Supply a full row of `0` or `1` values at each timestamp. Include
  the initial state, every change, and a final sample marking the end
  of the interval. Repeated unchanged levels are allowed. Use LF or CRLF.
- Timestamps must increase. Absolute times and their difference must
  fit in unsigned 64-bit picoseconds in magnitude. Conversion rounds
  each offset to the nearest clock, with half clocks rounded up.
  Equal levels within one clock are combined. Conflicting samples that
  map to the same clock are rejected with the row number.
- The CSV reader accepts simple quoted cells and surrounding spaces.
  Keep each field below 64 characters. Embedded commas and multiline
  fields are unsupported.

## C and C++ workflow

Call `pio_logic_import_csv(text, hz, NULL, 0)` to validate and obtain
the required sample count. Repeat with a caller-owned array. The result
gives the pin mask and last tick. For `cycle` input, `hz` is unused.
A successful trace can feed [protocol decoders](protocols.md) directly.

To replay, set the selected pins from the first sample with
`pio_sim_set_pin` and call `pio_sim_sync_settle`. Use `pio_logic_replay`
to measure and then fill a `pio_wire_buffer_t`. Give the buffer the
block's starting cycle and install the events with `pio_sim_set_stimulus`.
Each transition at elapsed clock `t` is scheduled at `start + t - 1`.
Only the selected input pins are driven. Registered inputs still have
the normal synchroniser latency. A recording cannot tell whether a high
level was driven or pulled up.

Compare two captured traces directly with `pio_logic_compare`. For a long
run, the following function checks a fresh block as it runs. Only the
reference samples need to remain in memory.

```c
static pio_logic_result_t check_outputs(pio_sim_t *pio, pio_wire_trace_t ref,
                                        uint64_t pins, uint64_t tolerance)
{
    pio_logic_comparator_t compare;
    if (!pio_logic_compare_begin(&compare, ref, pins, tolerance)) {
        pio_logic_result_t invalid = {PIO_LOGIC_INVALID, UINT8_MAX, 0, 0, false, false};
        return invalid;
    }
    for (;;) {
        pio_sim_snapshot_t s;
        pio_sim_capture(pio, &s);
        pio_wire_sample_t level = {s.cycle, s.pins};
        pio_logic_result_t result = pio_logic_compare_sample(&compare, level);
        if (result.status != PIO_LOGIC_MATCH) {
            return result;
        }
        if (s.cycle == ref.samples[ref.count - 1].tick) {
            return pio_logic_compare_end(&compare);
        }
        pio_sim_tick(pio);
    }
}
```

The comparator requires both traces to start at zero and initial levels
to match exactly. It pairs transitions in order on each pin. A tolerance
of one permits an edge one clock early or late, even when two GPIOs change
in different orders. Extra pulses still fail. Capture enough trailing
idle time to include late edges. The observation must cover the reference
interval. Later transitions are ignored.

On failure inspect `status`, `pin`, `expected_tick`, `actual_tick` and
the two levels. A missing edge reports the detection clock. The CLI
returns status 1 and can save the lead-up with `--history N --vcd FILE`.
