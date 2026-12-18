# Compare GPIO timing with a Pico

The host and firmware both assemble `wave.pio`. SM0 drives an asymmetric
16-clock pattern on GPIO 2. SM1 captures 128 samples at one sample per
system clock, first with synchronisation and then with bypass. The model
expects the first high sample at index 4 and index 2 respectively.

## Generate a host trace

Run from the repository root. Use `RP2040` for a Pico or `RP2350` for a Pico 2.

```sh
git submodule update --init third_party/unity
cmake -S . -B build -DPIO_SIM_PLATFORM=RP2350 -DPIO_SIM_BUILD_TESTS=ON
cmake --build build --target pio_trace
./build/tests/pio_trace > expected.csv
```

The offline test checks the pattern and verifies that the comparison
rejects a changed bit, a truncated capture, a malformed header and extra rows.

## Capture a board trace

Use a configured [Pico SDK](https://github.com/raspberrypi/pico-sdk) and Arm
toolchain. Select `pico` or `pico2` as appropriate.

```sh
cmake -S tests/hardware/firmware -B build-board \
  -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico2
cmake --build build-board
```

Leave GPIO 2 unconnected. The two machines share the pad internally.
Capture UART0 TX on GPIO 0 with a 3.3 V UART adapter and common ground at
115200 baud, 8N1. Start recording before loading `pio_wave_reference.uf2`
or resetting the board. The firmware writes one capture per boot.

Save the header `mode,cycle,level` and the following 256 rows as
`capture.csv`, without terminal timestamps. LF and CRLF are accepted.

```sh
./build/tests/pio_trace capture.csv
```

A match prints `Both modes matched all 128 samples.` A mismatch exits with
status 1 and shows the first differing row. Record the board, SDK revision
and clock settings with any capture used as a reference. An offline test
alone provides no measurement of hardware timing.
