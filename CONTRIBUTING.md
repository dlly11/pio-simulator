# Contributing

Use a C11 compiler and CMake 3.21 or newer. `nix develop` supplies Clang 21,
Ninja, LLVM coverage tools, cppcheck and Doxygen. The tests use Unity.

## Build and test both targets

```sh
git submodule update --init third_party/unity
for chip in RP2040 RP2350; do
  cmake -S . -B "build-$chip" -G Ninja -DPIO_SIM_PLATFORM="$chip" \
    -DPIO_SIM_BUILD_TESTS=ON -DPIO_SIM_BUILD_EXAMPLES=ON -DPIO_SIM_BUILD_CLI=ON \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
  cmake --build "build-$chip"
  ctest --test-dir "build-$chip" --output-on-failure
done
```

Use `-DPIO_SIM_STRICT=ON` in a separate build to test invalid hardware
indices. Add `-DCMAKE_C_COMPILER=clang` and
`-DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all"`
for sanitizers.

The simulator, assembler and DMA tests live in `tests/sim`, `tests/asm`
and `tests/dma`. Each directory has a shared fixture and separate test
executables by topic. For example, `ctest --test-dir build-RP2350 -R '^test_pio_asm'`
runs the assembler suites. Register new suites in `tests/CMakeLists.txt`.

The default suite round-trips all 65,536 instruction words with side-set
disabled and with each of the ten mandatory and optional layouts. It also
checks both WAIT polarities for every GPIO window, including out-of-range pins.

## Compare simulator builds

Use Python 3.8 or newer and a C11 compiler with GCC-style options. Pass the
root of a second checkout as the reference. Both trees need the DMA
completion and multi-block breakpoint APIs introduced in 0.4. CI also
compares two compilers on the same source tree.

```sh
python3 tests/differential/compare.py ../pio-simulator-reference
python3 tests/differential/compare.py . --reference-cc gcc --cc clang
```

The script builds each tree with its own headers, then streams observations
between the two executables. It checks register and FIFO state after each
instruction, DMA transfers and callbacks, and the results of bounded runs.
Both chips run by default. Add `--platform RP2350` to select one.

On a mismatch, the case identifies the instruction word, DMA run or breakpoint
run. For instructions, divide the step by three to get the configuration
index. The remainder selects the tick. Field indices follow the order in the
corresponding `OBSERVE` call in `tests/differential`.

## Compare with Raspberry Pi's assembler

CMake looks for `pioasm` on PATH. CI tests Pico SDK 2.1.0 and 2.3.1 with
the corresponding `sdk-<version>` tags of pico-examples. For example, check out
[SDK 2.3.1](https://github.com/raspberrypi/pico-sdk/tree/2.3.1)
and [its examples](https://github.com/raspberrypi/pico-examples/tree/sdk-2.3.1)
in sibling directories and run the following commands.

```sh
cmake -S ../pico-sdk/tools/pioasm -B build-pioasm \
  -DPIOASM_VERSION_STRING=2.3.1 -DCMAKE_CXX_FLAGS="-include cstdint"
cmake --build build-pioasm
cmake -S . -B build-diff -DPIO_SIM_BUILD_TESTS=ON \
  -DPIOASM_EXECUTABLE="$PWD/build-pioasm/pioasm" \
  -DPIO_SIM_PICO_EXAMPLES_DIR="$PWD/../pico-examples" \
  -DPIO_SIM_PICO_SDK_DIR="$PWD/../pico-sdk"
cmake --build build-diff
ctest --test-dir build-diff -R pioasm --output-on-failure
```

Add positive sources to `tests/pio` and rejections to `tests/pio_invalid`.
Prefix v1-only files with `v1_`. The local rejection tests also run without
`pioasm`. When Python 3.8 or newer and `pioasm` are available, the same
CTest command also compares the acceptance and encoding of generated
instructions, directives and expressions. For on-board timing checks,
follow the [capture guide](tests/hardware/README.md).

## Check the installed package

The consumer tests exercise C11 and C++17 independently. Each build checks
package version compatibility as well as compiling and linking the public API.

```sh
cmake --install build-RP2350 --prefix "$PWD/build-RP2350/prefix"
for lang in C CXX; do
  cmake -S tests/consumer -B "build-consumer-$lang" \
    -DCMAKE_PREFIX_PATH="$PWD/build-RP2350/prefix" -DCONSUMER_LANGUAGES="$lang"
  cmake --build "build-consumer-$lang"
done
./build-consumer-C/consumer
./build-consumer-CXX/consumer_cpp
```

## Check a change

- Add a regression test for a bug. Cite the relevant datasheet section
  where the behaviour is subtle. Use the feature gates in `pio_sim_config.h`.
- Keep the library dependency-free. Explain constraints and timing decisions
  in comments. Document public symbols in the headers.
- Record user-visible changes in the [changelog](CHANGELOG.md).

```sh
find lib tests examples tools -type f \( -name '*.c' -o -name '*.cpp' -o -name '*.h' \) \
  -print0 | xargs -0 clang-format --dry-run --Werror
for chip in RP2040 RP2350; do
  jq -r '.[].file' "build-$chip/compile_commands.json" | sort -u \
    | grep -v '/third_party/' | xargs clang-tidy -p "build-$chip"
done
doxygen Doxyfile
```

The [CI workflow](https://github.com/dlly11/pio-simulator/blob/main/.github/workflows/ci.yml)
also runs cppcheck and checks the installed CMake package. It collects Clang
coverage (`-DPIO_SIM_COVERAGE=ON`) separately for each chip because their
feature gates change the compiled code. The combined count of covered
library and CLI lines must reach 80% of all instrumented lines across the two builds.

## Fuzz locally

```sh
cmake -S . -B build-fuzz -DCMAKE_C_COMPILER=clang \
  -DPIO_SIM_BUILD_TESTS=ON -DPIO_SIM_BUILD_FUZZERS=ON
cmake --build build-fuzz
mkdir -p build-fuzz/finds
./build-fuzz/tests/fuzz_pio_asm -max_total_time=60 build-fuzz/finds tests/fuzz_corpus
```

Use separate scratch directories for `fuzz_pio_sim` with `tests/fuzz_corpus_sim`,
`fuzz_pio_dma` with `tests/fuzz_corpus_dma` and `fuzz_pio_wire` with
`tests/fuzz_corpus_wire`. The last harness checks protocol round trips,
malformed traces and CSV replay. Keep the seed corpora read-only.
