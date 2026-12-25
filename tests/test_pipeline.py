import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parents[1]))
import freearc
import pipeline

XOR = [sys.executable, "-c", "import sys\nwhile b := sys.stdin.buffer.read(65536):"
       " sys.stdout.buffer.write(bytes(x ^ 255 for x in b))"]
FAIL = [sys.executable, "-c", "import sys; sys.stdin.buffer.read(10); sys.exit('bad block')"]


class Tests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.out = self.dir / "out"
        self.out.mkdir()

    def block(self, data, files):
        archive = self.dir / "a.bin"
        archive.write_bytes(b"HEAD" + data + b"TAIL")
        return archive, freearc.Block(["x"], 4, len(data), files, [0] * len(files))

    def test_chain(self):
        data = bytes(range(256)) * 9000
        files = [("d", 0, True), ("d/a", 1000, False), ("empty", 0, False),
                 ("b", len(data) - 1000, False)]
        seen = []
        for name, commands in (("two", [XOR, XOR]), ("none", [])):
            root = self.out / name
            pipeline.decode_block(*self.block(data, files), commands, root, seen.append)
            self.assertEqual((root / "d/a").read_bytes(), data[:1000])
            self.assertEqual((root / "b").read_bytes(), data[1000:])
            self.assertEqual((root / "empty").read_bytes(), b"")
        self.assertEqual(sum(seen), 2 * len(data))

    def test_wrong_length(self):
        for size in (99, 101):
            with self.assertRaises(pipeline.PipelineError):
                pipeline.decode_block(*self.block(b"x" * 100, [("a", size, False)]), [XOR],
                                      self.out / str(size))

    def test_the_failing_decoder_is_named(self):
        block = self.block(b"x" * 5_000_000, [("a", 5_000_000, False)])
        for i, commands in enumerate(([FAIL, XOR], [XOR, FAIL])):
            with self.assertRaisesRegex(pipeline.PipelineError, "bad block"):
                pipeline.decode_block(*block, commands, self.out / str(i))

    def test_unsafe_paths(self):
        for name in ("../x", "/etc/x", "a/../../x", "..\\x", "C:\\x", ""):
            with self.assertRaises(pipeline.PipelineError):
                pipeline.safe_target(self.out, name)


if __name__ == "__main__":
    unittest.main()
