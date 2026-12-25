"""Checks that need no Windows files. Set LOADER32 to the built program."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

LOADER = os.environ.get("LOADER32")


@unittest.skipUnless(LOADER, "LOADER32 is not set")
class Loader32(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.input, self.output = Path(folder.name, "in"), Path(folder.name, "out")
        self.input.write_bytes(b"not a program" * 1000)

    def run_loader(self, *args):
        return subprocess.run([LOADER, *map(str, args)], capture_output=True, text=True, timeout=10)

    def test_wrong_arguments(self):
        for args in ([], ["mpz"], ["lzma", "--exe", "x", "a", "b"], ["mpz", "a", "b"],
                     ["mpz", "--exe", "x", "a"], ["mpz", "--exe", "x", "a", "b", "c"],
                     ["mpz", "--exe"], ["mpz", "--unknown", "--exe", "x", "a", "b"]):
            with self.subTest(args):
                result = self.run_loader(*args)
                self.assertEqual(result.returncode, 2)
                self.assertIn("usage:", result.stderr)

    def test_missing_program(self):
        result = self.run_loader("mpz", "--exe", "/nonexistent/mpz.exe", self.input, self.output)
        self.assertEqual(result.returncode, 1)
        self.assertIn("cannot open /nonexistent/mpz.exe", result.stderr)

    def test_not_a_windows_program(self):
        result = self.run_loader("mpz", "--exe", self.input, self.input, self.output)
        self.assertEqual(result.returncode, 1)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
