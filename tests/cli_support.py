# SPDX-License-Identifier: MIT
"""Run CLI process tests with isolated input and output files."""

from pathlib import Path
import subprocess
import sys

FIXTURES = Path(__file__).resolve().parent / "pio"
CLI, TARGET = sys.argv[1:3]


class Runner:
    def __init__(self, directory):
        self.directory = directory

    def run(self, *args, status=0, stdout=subprocess.PIPE, commands=""):
        result = subprocess.run(
            [CLI, *map(str, args)], cwd=self.directory, text=True, stdout=stdout,
            stderr=subprocess.PIPE, input=commands, timeout=8, check=False,
        )
        assert result.returncode == status, (args, result)
        return result

    def write(self, name, contents):
        path = self.directory / name
        path.write_bytes(contents if isinstance(contents, bytes) else contents.encode())
        return path
