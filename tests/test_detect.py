import lzma
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parents[1]))
import detect
import freearc


def num(v):
    extra = 0
    while v >= 1 << 7 * (extra + 1):
        extra += 1
    if extra >= 8:
        return b"\xff" + v.to_bytes(8, "little")
    return (v << (extra + 1) | (1 << extra) - 1).to_bytes(extra + 1, "little")


def pack(data):
    lzma1 = {"id": lzma.FILTER_LZMA1, "preset": 6, "lc": 3, "lp": 0, "pb": 2}
    return lzma.compress(data, lzma.FORMAT_RAW, filters=[lzma1])


def archive(codec, payload, files, folders=("", "sub")):
    """Minimal FreeArc file: one data block, a directory and a footer."""
    out = freearc.SIGNATURE + b"\0\0\6\7" + payload
    n = len(files)
    entries = (num(1) + num(n) + codec.encode() + b"\0" + num(len(payload)) + num(len(payload))
               + num(len(folders)) + b"".join(f.encode() + b"\0" for f in folders)
               + b"".join(name.encode() + b"\0" for _, name, _ in files)
               + b"".join(num(f) for f, _, _ in files) + b"".join(num(s) for *_, s in files)
               + bytes(4 * n) + bytes(n) + bytes(4 * n))
    packed = pack(entries)
    out += packed
    footer = (num(1) + num(freearc.BLOCK_DIR) + b"lzma:x\0" + num(len(packed))
              + num(len(entries)) + num(len(packed)) + bytes(4))
    packed = pack(footer)
    return (out + packed + freearc.SIGNATURE + num(freearc.BLOCK_FOOTER) + b"lzma:x\0"
            + num(len(footer)) + num(len(packed)) + bytes(8))


class Tests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)

    def write(self, name, data):
        (self.dir / name).write_bytes(data)
        return self.dir / name

    def test_archive_is_found_whatever_its_name(self):
        data = archive("srep:m3f+4x4:b1mb:mpz", b"x" * 300, [(0, "a", 5), (1, "b", 1 << 40)])
        found = detect.detect(self.write("renamed.dat", data))
        block, = found.blocks
        self.assertEqual(found.codecs, ["srep", "4x4", "mpz"])
        self.assertEqual(block.files, [("a", 5, False), ("sub/b", 1 << 40, False)])
        self.assertEqual((block.offset, block.packed), (8, 300))

    def test_numbers(self):
        for v in (0, 127, 128, 16383, 16384, 1 << 48, (1 << 64) - 1):
            self.assertEqual(freearc._Reader(num(v)).number(), v)

    def test_damaged_archives_are_reported(self):
        data = archive("storing", b"x" * 300, [(0, "a", 300)])
        for cut in range(4, len(data), 7):
            found = detect.detect(self.write("a.bin", data[:cut]))
            self.assertIn("unreadable", found.kind)

    def test_other_formats(self):
        self.assertEqual(detect.detect(self.write("a.bin", b"PK\x03\x04")).kind, "ZIP archive")
        self.assertEqual(detect.detect(self.write("a.bin", b"Dummy file  ")).kind,
                         "placeholder (no data)")
        self.assertEqual(detect.detect(self.write("a.bin", b"")).kind, "unknown")


if __name__ == "__main__":
    unittest.main()
