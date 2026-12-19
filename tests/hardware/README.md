# Compare GPIO timing with a Pico

For an external logic analyser, see [CSV replay and comparison](../../docs/design/logic.md).
This guide covers the separate UART format emitted by the reference firmware.

The simulator and reference firmware assemble `wave.pio`. SM0 drives GPIO 2
and SM1 samples the same pad. In the first three modes the waveform
repeats every 16 sender cycles. The last two change the pin while the
receiver is stalled on a full four-word RX FIFO.

| Mode | Samples | Model prediction |
| --- | ---: | --- |
| `sync` | 128 | First high at sample 4 with input synchronisation. |
| `bypass` | 128 | First high at sample 2 with synchronisation bypassed. |
| `fractional` | 128 | First high at sample 6 with a 2.5 sender divider and synchronisation. |
| `rx-rise` | 5 | Four zeros followed by a one after releasing the stall. |
| `rx-fall` | 5 | Four ones followed by a zero after releasing the stall. |

Sample indices start at zero. Only the first three modes sample on every
system clock. The table describes the simulator's predictions. Checking them
against silicon requires a capture from the corresponding board.

## Build the host comparator

From the repository root, use `RP2040` for a Pico or `RP2350` for a Pico 2.

```sh
git submodule update --init third_party/unity
cmake -S . -B build -DPIO_SIM_PLATFORM=RP2350 -DPIO_SIM_BUILD_TESTS=ON
cmake --build build --target pio_trace
./build/tests/pio_trace > build/expected.csv
ctest --test-dir build -R '^test_hardware_' --output-on-failure
```

The offline tests check the simulated pattern and comparison errors. On
Unix with Python 3.8 or newer they also exercise the recorder through a
pseudo-terminal. All offline inputs are synthetic.

## Capture a board trace

Use a configured [Pico SDK](https://github.com/raspberrypi/pico-sdk) and Arm
toolchain. Set `PICO_BOARD` to `pico` or `pico2` to match the host build.

```sh
cmake -S tests/hardware/firmware -B build-board \
  -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico2
cmake --build build-board
```

Leave GPIO 2 unconnected. Connect UART0 TX on GPIO 0 to the RX input of
a 3.3 V UART adapter and connect a common ground. The firmware writes one
capture per boot at 115200 baud, 8N1.

On a POSIX host, start the recorder with a new output filename. Adjust
the port and supply `--trace` if the comparator is in another build tree.

```sh
python3 tests/hardware/capture.py /dev/ttyUSB0 capture.csv --trace build/tests/pio_trace
```

When the recorder prints `Ready.`, load `build-board/pio_wave_reference.uf2`
or reset the board. The recorder waits up to 60 seconds by default. It saves
a complete capture before comparing it, so a mismatch remains available for
inspection. Use `--timeout` to change the wait in seconds.

To record manually, save the metadata line starting with `# board=`, the
header `mode,sample,level`, all 394 data rows and the final `# end` line.
Omit terminal timestamps. LF and CRLF are accepted.

```sh
./build/tests/pio_trace --board capture.csv
```

A match prints `All samples matched.` A mismatch exits with status 1 and
reports the first difference. The `--board` option checks that the board
matches the selected chip and that the capture gives an SDK version and
a positive clock rate. Samples are compared by index. Omit `--board` to
compare unframed host output or an older two-mode `mode,cycle,level` capture.

## Recheck a saved capture with CTest

```sh
cmake -S . -B build -DPIO_SIM_BOARD_CAPTURE="$PWD/capture.csv"
ctest --test-dir build -L hardware --output-on-failure
```

Set `PIO_SIM_BOARD_CAPTURE` to an empty string to remove it. CMake also
discovers CSV files under `tests/hardware/captures/RP2040/` and
`tests/hardware/captures/RP2350/` for the selected platform. Reserve those
directories for measurements from actual boards.
