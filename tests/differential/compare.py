# SPDX-License-Identifier: MIT
"""Compare two simulator source trees using identical deterministic workloads."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PLATFORMS = {"RP2040": 0, "RP2350": 1}


def build(cc, tree, version, output):
    lib = tree / "lib"
    if not (lib / "include" / "pio.h").is_file():
        raise SystemExit(f"Missing {lib / 'include/pio.h'}")
    subprocess.run(
        [
            cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Wpedantic",
            f"-DPIO_SIM_PIO_VERSION={version}",
            "-I", lib / "include", "-I", lib / "config", "-I", lib / "src",
            *sorted((lib / "src").glob("*.c")), *sorted(HERE.glob("*.c")),
            "-o", output,
        ],
        check=True,
    )


def compare(reference, candidate):
    # Stream the observations. No trace files, ABI sharing or fixed checksums.
    with subprocess.Popen([reference, "record"], stdout=subprocess.PIPE) as producer:
        try:
            result = subprocess.run([candidate, "check"], stdin=producer.stdout)
        finally:
            producer.stdout.close()
        if result.returncode:
            raise SystemExit(f"Comparison failed with status {result.returncode}")
        if producer.wait():
            raise SystemExit("Reference failed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, help="Compatible checkout with a lib/ directory")
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--reference-cc", help="Defaults to the candidate compiler")
    parser.add_argument("--platform", choices=PLATFORMS, help="Defaults to both chips")
    args = parser.parse_args()
    platforms = [args.platform] if args.platform else PLATFORMS
    with tempfile.TemporaryDirectory() as temp:
        reference = Path(temp) / "reference"
        candidate = Path(temp) / "candidate"
        for platform in platforms:
            version = PLATFORMS[platform]
            build(args.reference_cc or args.cc, args.reference, version, reference)
            build(args.cc, ROOT, version, candidate)
            compare(reference, candidate)


if __name__ == "__main__":
    main()
