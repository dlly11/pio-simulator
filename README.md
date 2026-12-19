# pio_sim

[![CI](https://github.com/dlly11/pio-simulator/actions/workflows/ci.yml/badge.svg)](https://github.com/dlly11/pio-simulator/actions/workflows/ci.yml)

Assemble and test Raspberry Pi Pico PIO programs on your computer. Run one
system clock at a time, feed a UART frame into a pin, or check a DMA transfer
and inspect its waveform. The C11 library and examples need no Pico SDK or board.

## Try it

Use CMake 3.21 or newer and a C compiler.

```sh
cmake -S . -B build -DPIO_SIM_BUILD_EXAMPLES=ON
cmake --build build
./build/examples/01_blink
```

Blink prints `11001100`. Each bit is the level of GPIO 0 after one system
clock. Each `set` instruction holds the level for two clocks.

The default target is **RP2350** (Pico 2, PIO v1). For **RP2040** (Pico,
PIO v0) add `-DPIO_SIM_PLATFORM=RP2040` when configuring. Use separate build
directories to keep both. For a direct compiler build, set `PIO_SIM_PIO_VERSION`
to `0` or `1` for every translation unit.

```sh
cc -std=c11 -DPIO_SIM_PIO_VERSION=0 -Ilib/include -Ilib/config \
  lib/src/*.c examples/01_blink.c -o blink
./blink
```

## Test a program

This test sends a word through SM0 and fails if the reply is late or wrong.
The three instructions each take one clock at the default divider.

```c
#include "pio.h"
#include <stdio.h>

int main(void)
{
    pio_sim_t pio;
    pio_sim_init(&pio);
    pio_program_t echo;
    if (!pio_asm_assemble(".program echo\npull\nmov isr, osr\npush\n", NULL, &echo)) {
        fprintf(stderr, "Line %d %s\n", echo.error_line, echo.error);
        return 1;
    }
    if (!pio_asm_load_program(&pio, 0, 0, &echo) || !pio_sim_sm_put(&pio, 0, 42)) {
        return 1;
    }
    pio_sim_sm_set_enabled(&pio, 0, true);
    uint64_t ticks = pio_sim_run_until_rx(&pio, 0, 10);
    uint32_t word;
    if (ticks != 3 || !pio_sim_sm_get(&pio, 0, &word) || word != 42) {
        return 1;
    }
    puts("Received 42 after three clocks.");
    return 0;
}
```

`pio_asm_load_program` sets the PC, wrap and side-set. For configuration
directives, RP2350 GPIO windows or shared instruction memory, see
[assembling and loading](docs/assembler.md).

## Choose a simulation

- Use `pio_sim_t` for one PIO block with four state machines, 32 instructions,
  GPIO, IRQs and FIFOs. Start with [the examples](examples/README.md).
- Use `pio_chip_t` for all the chip's blocks, shared GPIO, clock tree and DMA.
  `pio_chip_run_until_any` watches several blocks and DMA channels together.
- Use `pio_sim_run_until` for breakpoints and `pio_sim_describe_stall` to
  explain why a machine stopped. Run `./build/examples/12_waveform trace.vcd`
  to capture a stalled transfer for a waveform viewer.

The simulator models digital behaviour. It omits analogue effects, CPUs and
bus-level DMA timing. Read about [simulation timing and limits](docs/model.md)
before comparing traces with hardware.

## Use the library

Include `pio.h` from C or C++. The public headers provide C linkage.
CMake propagates the selected PIO version.

```cmake
add_subdirectory(third_party/pio-simulator)
target_link_libraries(my_tests PRIVATE pio_sim)
```

For an installed package, run `cmake --install build --prefix /path/to/prefix`,
then configure your project with `-DCMAKE_PREFIX_PATH=/path/to/prefix`.

```cmake
find_package(pio_sim 0.4 CONFIG REQUIRED)
target_link_libraries(my_tests PRIVATE pio_sim::pio_sim)
```

## Run the test suite

The tests use the Unity submodule. A standalone build enables tests by
default when Unity is present. A vendored build leaves tests off by default.

```sh
git submodule update --init third_party/unity
cmake -S . -B build -DPIO_SIM_BUILD_TESTS=ON -DPIO_SIM_BUILD_EXAMPLES=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

See the [API reference](https://dlly11.github.io/pio-simulator/),
[development guide](CONTRIBUTING.md), [hardware comparison](tests/hardware/README.md)
and [changelog](CHANGELOG.md). Licensed under MIT.
