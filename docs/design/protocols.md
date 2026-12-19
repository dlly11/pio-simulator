# Protocol assertions, generators and decoders

[Tool overview](../design.md) · [Existing protocol examples](../../examples/README.md)

Generate pin events for a receiver or decode a transmitter's resolved pins.
The helpers use system clocks and absolute GPIOs. They operate on
[logic analyser captures](logic.md) as well as simulated wires.

## Check a complete transmission from the CLI

Build [pio-sim](cli.md) and run these commands from the repository root.
All timings are in system clocks. The CLI uses the library decoders on a
single capture of changes to the selected GPIOs. Each assertion checks the
number of items, their order, the data and the protocol timing. It leaves
the state machine configuration and pin levels alone.

### UART

```sh
./build/pio-sim tests/pio/uart_tx.pio --cycles 170 --out 0,1 --side 0 \
  --drive 0 --tx 0x41 --tx 0x42 --expect-uart 0,8,0x41,0x42
```

The two 8N1 frames carry `A` and `B`. To see a failure, change `--out 0,1`
to `--out 1,1`. Side-set still drives a start bit on GPIO 0. The data goes
to the wrong pin, and the check reports `UART byte 0 expected 0x41, got 0x00`.

### SPI

```sh
./build/pio-sim tests/pio/spi_tx.pio --cycles 80 --out 0,1 --side 1 \
  --drive 0,2 --out-shift left,8 --tx 0xb3000000 --tx 0x5a000000 \
  --expect-spi 1,0,0,2,0xb3,0x5a
```

This uses SCK 1, data 0, mode 0 and two clocks per half-period. Left
shifting takes each byte from the top of its TX word. To send LSB first,
use `--out-shift right,8` and right-aligned TX bytes, then append `,lsb`
to the assertion. Append `,cs=2` to require active-low chip select on
GPIO 2. With two data lines, use a separate assertion on each.

### I²C

```sh
./build/pio-sim tests/pio/i2c_address.pio --cycles 150 --side 1 \
  --pull-up 0 --pull-up 1 --tx 0xa0000000 --stimulus tests/pio/i2c_ack.csv \
  --expect-i2c 1,0,6,5,0xa0:ack,tol=2 --expect-rx 0 --fail-contention
```

GPIO 1 is SCL and GPIO 0 is SDA. The first byte includes the address
`0x50` and the write bit. The simulated target holds SDA low for the
ninth clock. The transfer uses six clocks low and five high, with up to
two extra clocks for the ACK phase. To check an absent target, omit
`--stimulus tests/pio/i2c_ack.csv`, use `0xa0:nack` and expect RX word 1.
Each subsequent byte needs its own `:ack` or `:nack` suffix. A check covers
one transaction from START through STOP.

### WS2812

```sh
./build/pio-sim tests/pio/ws2812.pio --cycles 520 --side 4 --drive 4 \
  --out-shift left,24 --tx 0x00ff0000 --tx 0xb3279d00 \
  --expect-ws2812 4,2,7,10,30,0x00ff00,0xb3279d
```

Check two 24-bit pixels in wire order. The fixture runs at divider one
for this test. It holds GPIO 4 high for two or seven clocks in each
ten-clock period, then low for at least 30 clocks. These short timings
exercise the decoder. [Example 04](../../examples/README.md) sets up
800 kbit/s and a 300 µs reset interval.

### Reading a failure

Append `,tol=N` after the data and other options to set the tolerance for
one check. The default is zero. The WS2812 reset minimum always applies.
Invalid specifications exit with status 2 before output files are created.
A wrong value, count, ACK, timing, framing or partial message exits with
status 1. Each failed check identifies its signal pins. Item and bit
indices start at zero. Timing errors include the observed clock, interval
and allowed range. During a [debugging session](debugging.md), enter
`protocols` to see decoded values and check each signal so far.

## Generate a frame

This function prepares one UART byte for an already configured, disabled
receiver on a fresh block. The caller provides space for twelve events
and keeps the array alive through the final tick.

```c
static bool drive_uart(pio_sim_t *pio, pio_stimulus_t events[12], uint8_t byte)
{
    const pio_uart_format_t format = {0, 8, 0};
    pio_wire_buffer_t buffer = {events, 12, 0};
    pio_wire_result_t frame = pio_uart_encode(&format, &byte, 1, buffer);
    if (frame.status != PIO_WIRE_OK || !pio_sim_set_stimulus(pio, events, frame.count)) {
        return false;
    }
    pio_sim_set_pin(pio, 0, true);
    pio_sim_sync_settle(pio);
    pio_sim_sm_set_enabled(pio, 0, true);
    pio_sim_run(pio, frame.tick + 1);
    return true;
}
```

Every encoder takes a format pointer, a typed data array, its element
count and a `pio_wire_buffer_t` with the event array, capacity and start
cycle. Every decoder takes a format pointer, a `pio_wire_trace_t`,
a typed destination array and its capacity. Include `pio_protocol.h`
or `pio.h`.

Check a format independently with `pio_uart_format_is_valid`,
`pio_spi_format_is_valid`, `pio_i2c_format_is_valid` or
`pio_ws2812_format_is_valid`. These functions apply the same rules as
the encoders and decoders.

| Functions | Format | Element |
| --- | --- | --- |
| `pio_uart_encode`, `pio_uart_decode` | `pio_uart_format_t` | `uint8_t` |
| `pio_spi_encode`, `pio_spi_decode` | `pio_spi_format_t` | `uint8_t` |
| `pio_i2c_encode`, `pio_i2c_decode` | `pio_i2c_format_t` | `pio_i2c_byte_t` |
| `pio_ws2812_encode`, `pio_ws2812_decode` | `pio_ws2812_format_t` | `uint32_t` with 24 significant bits |

## Capture output

A wire trace is an array of `pio_wire_sample_t` values with `tick` and
`pins` fields. `pio_wire_capture_begin` saves initial levels. Attach
`pio_wire_capture_sample` as a cycle callback to keep the changes and
final observation. Detach the callback before its storage expires.

```c
static bool read_uart(pio_sim_t *pio, uint8_t *value)
{
    pio_wire_capture_t capture;
    pio_wire_sample_t samples[16];
    if (!pio_wire_capture_begin(&capture, pio, samples, 16, 1)) {
        return false;
    }
    pio_sim_set_cycle_trace(pio, pio_wire_capture_sample, &capture);
    pio_sim_run(pio, 100);
    pio_sim_set_cycle_trace(pio, NULL, NULL);
    const pio_uart_format_t format = {0, 8, 0};
    pio_wire_trace_t trace = pio_wire_capture_trace(&capture);
    pio_wire_result_t result = pio_uart_decode(&format, trace, value, 1);
    return result.status == PIO_WIRE_OK && result.count == 1;
}
```

The example expects one 8N1 byte on GPIO 0. If the buffer fills,
`capture.failed` is set and `pio_wire_capture_trace` returns an empty
trace. A block with an existing cycle callback can forward samples itself.

## Buffer and time rules

- Pass a null output array with zero capacity to measure the required
  event or element count. Validate and count before filling. Too little
  space returns `NO_SPACE` with the required count. Other failures return
  count zero. Leave output arrays unchanged on failure. Require disjoint
  inputs and outputs.
- Reject empty generator input, out-of-range or overlapping signal pins,
  invalid formats, and malformed sample ordering. Check additions,
  multiplications and counts for overflow before producing events.
  Reserve `UINT64_MAX` as an invalid event cycle because one more clock
  is needed to observe the event. Reject a tolerance that allows a
  zero-length phase.
- `start` is an absolute stimulus cycle. Generate idle setup first and use
  stable ordering for simultaneous pin writes. On success `tick` is the
  last scheduled cycle for an encoder or last sample examined for a
  decoder. Run through at least `tick + 1` elapsed clocks for generated
  events on a new block. The caller owns scheduling and buffer lifetime.
- Capture the initial resolved `pins` and each completed tick through the
  final observation. Keep just changes plus the first and last samples
  if desired. Require strictly increasing times. Each value holds until
  the next sample. Signal changes at one time are simultaneous. An external
  event at cycle `n` first appears in an end-of-tick trace at `n + 1`.
- Prime a receiver's idle inputs before enabling it. Set a UART line
  high or release I²C lines with pull-ups enabled, then call
  `pio_sim_sync_settle` once. The [CLI](cli.md) offers `--initial`
  for a stable driven level. A generator never changes the simulator.
- Accept a measured duration if its absolute difference from the nominal
  value is at most `tolerance`. Use integer differences with checked
  bounds. Report the first error with its tick, zero-based item and bit,
  and the measured and allowed values for timing failures. Use `SIZE_MAX`
  and `UINT8_MAX` when item and bit do not apply. A missing final edge or
  sample is `INCOMPLETE`. Tests compare returned data with expected values.

## Protocol rules

**UART.** Start with 8N1, idle high, one low start bit, eight data bits
least significant first and one high stop bit. Require at least two
clocks per bit and tolerance below half a bit. Generate one idle bit
before the first frame and an explicit event per bit, even when its
level repeats. Restore high after the last stop bit. Decode from a
falling start edge. Sample each bit at its centre, rounding half ticks
down. Check observed in-frame edges against the nearest bit boundary.
A low stop sample or high start sample is a framing error. Allow idle
gaps between bytes. At `start = 0` and eight clocks per bit, schedule
the first falling edge at cycle 8, data at 16 through 72, the stop bit
at 80 and the final idle level at 88. With primed inputs the receiver
in `07_uart_rx` returns `0xA5` or flags a bad stop at elapsed clock 89.

**SPI.** Support modes 0–3 and either bit order, eight bits per word.
Trace one data line per decoder. The high mode bit sets the idle clock
polarity. The low bit selects sampling on the leading (0) or trailing (1)
edge. For phase 0 present data before the leading edge. For phase 1
change it on the leading edge. Require data stability on the sample edge.
Check successive half-periods inside a transaction. Use active-low select
or `UINT8_MAX` when the capture has no select signal. For generation,
hold idle for one half-period, assert select, then wait a half-period
before the first leading edge. Release select one half-period after
the last trailing edge. Keep that timing when select is absent. Ignore
initial and trailing idle time when decoding. Require whole bytes and
a return to idle clock polarity.

**I²C.** Generate one START, address byte including the direction bit,
optional data bytes, and STOP. Send bytes most significant bit first.
The ninth clock samples ACK low or NACK high. Return the acknowledgement
with each byte so tests can expect either outcome. Drive low or release
with pull-ups on both lines. Use one combined external driver for a
recorded exchange. For a reactive target use the existing device callback.
Detect START and STOP by SDA changing while SCL stays high. Sample SDA
on rising SCL and allow the final SCL rise used to set up STOP. Check low
and high durations on data and ACK clocks. Reject a second START in this
first single-transaction format and report a missing STOP as incomplete.
For generation, hold idle for one high period. Pull SDA low for START
and wait a high period before lowering SCL. Set each bit at the start
of its low period. After ACK or NACK drive SDA low with SCL low, raise
SCL after a low period and release SDA after a high period for STOP.

**WS2812.** Send 24 bits per pixel, most significant first, in the caller's
wire order. Reject high bits outside the low 24. Begin low, raise the line
once per period, then fall after the selected high duration. Require
positive, disjoint high-time ranges that fit within a period. Check
successive rising edges and classify each pulse by high time. Finish
with a continuous low of at least `reset_min` measured from the last fall.
Schedule the first rise one period after `start` and a final low event
to mark the end of the reset. A partial pixel or a capture ending before
the required reset is incomplete.

## Tests with independent expectations

The C examples retain their independent checks on transmitted data,
timings and receiver state. Edit the generated event array before attaching it to
inject deliberate faults. Never mutate a live stimulus list.

| Existing fixture | Positive case | Negative case |
| --- | --- | --- |
| `03_uart_tx`, `07_uart_rx` | Decode `0x4B` at 16 clocks per bit. Generate `0xA5` at 8 clocks per bit. | Drive the stop bit low and check both the decoder error and receiver IRQ. |
| `05_spi_dma` | Recover `B3 5A C7 01 A5 FF` in mode 0, two clocks per half-period. Add independent patterns for modes 1–3. | Move one sampling edge a clock late at zero tolerance. |
| `08_i2c` | Decode `0xA0` with ACK and `0xA2` with NACK. Use six clocks low and five high with tolerance two. | Drop STOP or truncate the ninth clock. |
| `04_ws2812` | Recover `00FF00 B3279D` with the timings below. | Put one high pulse between the allowed ranges. Shorten the final reset by one clock. |

The WS2812 fixture uses a fractional divider. Allow one clock of
tolerance on each high time and bit period. The reset is a hard minimum.

| Target | Zero high | One high | Period | Reset minimum |
| --- | ---: | ---: | ---: | ---: |
| RP2040 | 47 | 109 | 156 | 37500 |
| RP2350 | 56 | 131 | 188 | 45000 |

Also check capacity queries, unchanged outputs after failure, maximum
timestamps, coincident edges, inverted SPI polarity, back-to-back UART
frames, absent pull-ups and identical decoding of full and compressed
captures. All timings above describe test configurations.
