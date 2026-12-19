# SPDX-License-Identifier: MIT
"""Run capture.py on a pseudo-terminal with synthetic reference firmware output."""

import os
from pathlib import Path
import pty
import subprocess
import sys
import tempfile
import termios
import unittest


class CaptureTest(unittest.TestCase):
    trace = None
    platform = None

    @classmethod
    def setUpClass(cls):
        if cls.trace is None:
            raise unittest.SkipTest("Run via CTest to supply the pio_trace executable and chip")
        board, hz = {"RP2040": ("pico", 125000000), "RP2350": ("pico2", 150000000)}[cls.platform]
        metadata = f"# board={board} sdk=0.0-test clk_sys_hz={hz}\n".encode()
        samples = subprocess.check_output([cls.trace])
        cls.frame = metadata + samples + b"# end\n"

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.output = Path(temp.name) / "capture.csv"
        try:
            self.uart, self.port = pty.openpty()
        except OSError as error:
            self.skipTest(f"Pseudo-terminal unavailable: {error}")
        self.addCleanup(os.close, self.uart)
        self.addCleanup(os.close, self.port)
        self.command = [
            sys.executable, Path(__file__).with_name("capture.py"), os.ttyname(self.port),
            self.output, "--trace", self.trace,
        ]

    def record(self, data, timeout=2):
        # The adapter may have been left at two stop bits by a previous user.
        original = termios.tcgetattr(self.port)
        original[2] |= termios.CSTOPB
        termios.tcsetattr(self.port, termios.TCSANOW, original)
        original = termios.tcgetattr(self.port)
        command = self.command + ["--timeout", str(timeout)]
        with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
            self.assertIn(b"Ready.", proc.stdout.readline())
            configured = termios.tcgetattr(self.port)
            self.assertEqual(configured[4:6], [termios.B115200, termios.B115200])
            self.assertFalse(configured[2] & (termios.PARENB | termios.CSTOPB))
            self.assertEqual(configured[2] & termios.CSIZE, termios.CS8)
            while data:
                written = os.write(self.uart, data[:83])
                data = data[written:]
            _, error = proc.communicate(timeout=5)
        self.assertEqual(termios.tcgetattr(self.port), original)
        return proc.returncode, error

    def test_crlf_and_boot_noise(self):
        data = b"booting\r\n" + self.frame.replace(b"\n", b"\r\n")
        status, error = self.record(data)
        self.assertEqual(status, 0, error)
        self.assertEqual(self.output.read_bytes(), self.frame)
        result = subprocess.run(self.command, capture_output=True, timeout=5)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.output.read_bytes(), self.frame)

    def test_mismatch_is_saved_for_inspection(self):
        changed = self.frame.replace(b"rx-rise,4,1", b"rx-rise,4,0")
        status, error = self.record(changed)
        self.assertEqual(status, 1)
        self.assertIn(b"rx-rise,4", error)
        self.assertEqual(self.output.read_bytes(), changed)

    def test_failed_boot_leaves_no_file(self):
        status, error = self.record(self.frame[:100] + b"Capture failed in sync\r\n")
        self.assertNotEqual(status, 0)
        self.assertIn(b"capture failure", error)
        self.assertFalse(self.output.exists())

    def test_incomplete_frame_times_out(self):
        status, error = self.record(self.frame[:-6], timeout=1)
        self.assertNotEqual(status, 0)
        self.assertIn(b"Timed out", error)
        self.assertFalse(self.output.exists())

    def test_oversized_input_leaves_no_file(self):
        status, error = self.record(b"x" * 16384)
        self.assertNotEqual(status, 0)
        self.assertIn(b"Oversized", error)
        self.assertFalse(self.output.exists())

    def test_damaged_sample_is_rejected(self):
        data = self.frame.replace(b"bypass,2,1\n", b"bypass,2,1\x00extra\n")
        status, error = self.record(data)
        self.assertEqual(status, 1)
        self.assertIn(b"bypass,2,1", error)
        self.assertEqual(self.output.read_bytes(), data)


if __name__ == "__main__":
    CaptureTest.trace, CaptureTest.platform = sys.argv[1:]
    unittest.main(argv=sys.argv[:1])
