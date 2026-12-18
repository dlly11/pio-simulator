# Contributing

Use a C11 compiler and CMake 3.21 or newer. `nix develop` supplies Clang 21,
Ninja, LLVM coverage tools, cppcheck and Doxygen. The tests use Unity.

## Build and test both targets

```sh
git submodule update --init third_party/unity
for chip in RP2040 RP2350; do
  cmake -S . -B "build-$chip" -G Ninja -DPIO_SIM_PLATFORM="$chip" \
    -DPIO_SIM_BUILD_TESTS=ON -DPIO_SIM_BUILD_EXAMPLES=ON \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
  cmake --build "build-$chip"
  ctest --test-dir "build-$chip" --output-on-failure
done
```

Use `-DPIO_SIM_STRICT=ON` in a separate build to test invalid hardware
indices. Add `-DCMAKE_C_COMPILER=clang` and
`-DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all"`
for sanitizers.

## Compare with Raspberry Pi's assembler

CMake looks for `pioasm` on PATH. CI uses [Pico SDK 2.1.0](https://github.com/raspberrypi/pico-sdk/tree/2.1.0)
and [matching examples](https://github.com/raspberrypi/pico-examples/tree/sdk-2.1.0).
With those checkouts in sibling directories, run the following commands.

```sh
cmake -S ../pico-sdk/tools/pioasm -B build-pioasm -DCMAKE_CXX_FLAGS="-include cstdint"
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
`pioasm`. For on-board timing checks, follow the [capture guide](tests/hardware/README.md).

## Check a change

- Add a regression test for a bug. Cite the relevant datasheet section
  where the behaviour is subtle. Use the feature gates in `pio_sim_config.h`.
- Keep the library dependency-free. Explain constraints and timing decisions
  in comments. Document public symbols in the headers.
- Record user-visible changes in the [changelog](CHANGELOG.md).

```sh
find lib tests examples -type f \( -name '*.c' -o -name '*.h' \) \
  -print0 | xargs -0 clang-format --dry-run --Werror
for chip in RP2040 RP2350; do
  jq -r '.[].file' "build-$chip/compile_commands.json" | sort -u \
    | grep -v '/third_party/' | xargs clang-tidy -p "build-$chip"
done
doxygen Doxyfile
```

The [CI workflow](https://github.com/dlly11/pio-simulator/blob/main/.github/workflows/ci.yml)
also runs cppcheck, checks the installed CMake package, and merges Clang
`-DPIO_SIM_COVERAGE=ON` runs with an 80% library line coverage minimum.

## Fuzz locally

```sh
cmake -S . -B build-fuzz -DCMAKE_C_COMPILER=clang \
  -DPIO_SIM_BUILD_TESTS=ON -DPIO_SIM_BUILD_FUZZERS=ON
cmake --build build-fuzz
mkdir -p build-fuzz/finds
./build-fuzz/tests/fuzz_pio_asm -max_total_time=60 build-fuzz/finds tests/fuzz_corpus
```

Use separate scratch directories for `fuzz_pio_sim` with `tests/fuzz_corpus_sim`
and `fuzz_pio_dma` with `tests/fuzz_corpus_dma`. Keep the seed corpora read-only.
