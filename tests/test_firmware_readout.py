"""Offline host regression checks for the original readout implementation."""

import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("firmware_readout", ROOT / "tools/firmware_readout.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)


class ReadoutTests(unittest.TestCase):
    def test_production_core(self):
        compiler = shutil.which("g++") or shutil.which("clang++") or shutil.which("c++")
        if not compiler:
            self.fail("C++17 compiler required")
        with tempfile.TemporaryDirectory(dir=os.environ.get("ESPHOME_TEST_TMPDIR")) as name:
            binary = Path(name) / ("checks.exe" if sys.platform == "win32" else "checks")
            command = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "components/zehnder_firmware_readout"),
                       str(ROOT / "tests/firmware_readout_checks.cpp"), "-o", str(binary)]
            if os.environ.get("ESPHOME_TEST_SANITIZE") == "1":
                command += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
            subprocess.run(command, check=True)
            subprocess.run([str(binary)], check=True)

    def test_crc_and_stream_boundaries(self):
        # Independently calculated non-reflected CRC, including the zero CRC word.
        payload = struct.pack("<IIII", 16, 0xc0200c04, 0x12345678, 0xabcdef01)
        expected = 0xffffffff
        for word in (16, 0xc0200c04, 0, 0xabcdef01):
            expected ^= word
            for _ in range(32):
                expected = ((expected << 1) ^ (0x04c11db7 if expected & 0x80000000 else 0)) & 0xffffffff
        crc = tool.BlockCRC()
        crc.update(payload[:4])
        crc.update(payload[4:12])
        crc.update(payload[12:])
        self.assertEqual(crc.value, expected)
        self.assertEqual(crc.offset, 16)
        with self.assertRaises(ValueError):
            crc.update(b"\0")

    def test_crc_detects_corruption(self):
        a = tool.BlockCRC()
        b = tool.BlockCRC()
        a.update(bytes(1024))
        damaged = bytearray(1024)
        damaged[100] = 1
        b.update(damaged)
        self.assertNotEqual(a.value, b.value)

    def test_known_crc_word(self):
        crc = tool.BlockCRC()
        crc.update(bytes(4))
        self.assertEqual(crc.value, 0xc704dd7b)

    def test_record_parsing(self):
        m = tool.parse_log("FWREAD event=WINDOW_READY state=WINDOW_READY version=c0200c04 size=2308 alloc=65536 crc=12345678 total=1024 window=0 bytes=1024 final=0 target=1 source=60")
        self.assertEqual(m["total"], 1024)
        self.assertFalse(m["final"])
        self.assertIsNone(tool.parse_log("FWCHUNK window=0 part=0 bytes=128 hex=00"))
        self.assertEqual(tool.parse_log("FWCHUNK window=1 part=2 bytes=4 hex=01020304")["bytes"], 4)

    def test_revision_and_offline_default(self):
        self.assertEqual(tool.revision_name(0xc0200c04), "R2.3.4")
        for value in (True, -1, 2**32, "R2.3.4"):
            with self.assertRaises(ValueError):
                tool.revision_name(value)
        result = subprocess.run([sys.executable, str(ROOT / "tools/firmware_readout.py")], check=True, capture_output=True, text=True)
        self.assertIn("OFFLINE", result.stdout)

    def test_git_capture_guard(self):
        with self.assertRaises(ValueError):
            tool.private_output(ROOT / "firmware-captures" / "must-not-be-created")


if __name__ == "__main__":
    unittest.main()
