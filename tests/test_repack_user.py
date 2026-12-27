import hashlib
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parents[1]))
import repack_user as ru


class Tests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)

    def test_target_refuses_unsafe_or_occupied(self):
        for name in ("", "..", "a/b", "a\\b"):
            with self.assertRaises(ru.RepackError):
                ru.target_dir(self.dir, 1, name)
        (self.dir / "common/Game").mkdir(parents=True)
        self.assertEqual(ru.target_dir(self.dir, 1, "Game"), self.dir / "common/Game")
        (self.dir / "common/Game/save").touch()
        with self.assertRaises(ru.RepackError):
            ru.target_dir(self.dir, 1, "Game")

    def test_target_refuses_installed(self):
        (self.dir / "appmanifest_1.acf").touch()
        with self.assertRaises(ru.RepackError):
            ru.target_dir(self.dir, 1, "Game")

    def test_plain_target(self):
        source = self.dir / "Game"
        target = self.dir.resolve() / "Game (unpacked)"
        self.assertEqual(ru.plain_target(source), target)
        self.assertEqual(ru.plain_target(source, self.dir / "x").parent, self.dir.resolve() / "x")
        target.mkdir()
        (target / "file").touch()
        with self.assertRaises(ru.RepackError):
            ru.plain_target(source)

    def test_verify(self):
        (self.dir / "MD5").mkdir()
        (self.dir / "a.bin").write_bytes(b"data")
        md5 = hashlib.md5(b"data").hexdigest()
        (self.dir / "MD5/x.md5").write_text(f"; note\r\n{md5} *..\\a.bin\r\n{md5} *..\\optional.bin\r\n")
        ru.verify(self.dir)
        (self.dir / "a.bin").write_bytes(b"bad")
        with self.assertRaises(ru.RepackError):
            ru.verify(self.dir)


if __name__ == "__main__":
    unittest.main()
