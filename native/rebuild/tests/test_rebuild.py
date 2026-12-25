"""Builds a miniature repack staging folder and rebuilds it. Needs REBUILD_BIN (set by ctest)."""
import hashlib
import os
import random
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import rebuild  # noqa: E402
from batch import BatchError, Runner  # noqa: E402

BIN = Path(os.environ["REBUILD_BIN"])


def ogg_crc(data):
    crc = 0
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            crc = (crc << 1 ^ 0x04c11db7 if crc >> 31 else crc << 1) & 0xffffffff
    return crc


def page(packets, number, granule, flags=0):
    lacing = b"".join(b"\xff" * (len(p) // 255) + bytes([len(p) % 255]) for p in packets)
    head = struct.pack("<4sBBqIII", b"OggS", 0, flags, granule, 77, number, 0) + bytes([len(lacing)]) + lacing
    data = bytearray(head + b"".join(packets))
    data[22:26] = struct.pack("<I", ogg_crc(data))
    return bytes(data)


def vorbis(rng, channels, rate, pages=40):
    """An Ogg file plus the FSB5 bank expected from it."""
    setup = b"\5vorbis" + rng.randbytes(900)
    ident = b"\1vorbis" + struct.pack("<IBIiiiBB", 0, channels, rate, 0, 0, 0, 0xb8, 1)
    out = page([ident], 0, 0, 2) + page([b"\3vorbis" + bytes(30), setup], 1, 0)
    data, seeks = b"", []
    for i in range(pages):
        packets = [rng.randbytes(rng.choice([0, 1, 254, 255, 256, 700])) for _ in range(5)]
        granule = 1000 * (i + 1)
        out += page(packets, i + 2, granule, 4 if i == pages - 1 else 0)
        for position, p in enumerate(packets):
            if position == 4:
                seeks.append((granule, len(data)))
            data += struct.pack("<H", len(p)) + p
    data += bytes(32 - len(data) % 32)
    index = {44100: 8, 48000: 9}.get(rate, 0)
    head = struct.pack("<Q", 1 | index << 1 | (channels == 2) << 5 | (pages * 1000) << 34)
    if channels > 2:
        head += bytes([3, 0, 0, 2, channels])
    if not index:
        head += struct.pack("<II", 0x04000009, rate)
    head += struct.pack("<III", 0x16000000 | (len(seeks) + 1) * 16, zlib.crc32(setup), len(seeks) * 8)
    head += b"".join(struct.pack("<II", *s) for s in seeks)
    head += bytes(16 - (0x3c + len(head)) % 16)
    bank = struct.pack("<4s6IB", b"FSB5", 1, 1, len(head), 0, len(data), 15, 1).ljust(0x3c, b"\0")
    return out, bank + head + data


class RebuildTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(dir=os.environ.get("TEST_DIR"))
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.tools = rebuild.Tools(BIN)
        self.rng = random.Random(1)

    def write(self, name, data):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def test_ogg_to_fsb(self):
        for channels, rate in ((1, 44100), (2, 48000), (6, 48000), (2, 12345)):
            ogg, bank = vorbis(self.rng, channels, rate)
            self.tools.ogg2fsb(self.write("a.ogg", ogg), self.root / "a.fsb")
            self.assertEqual((self.root / "a.fsb").read_bytes(), bank, (channels, rate))

    def test_ogg_to_fsb_rejects_other_data(self):
        for bad in (b"", bytes(9000), vorbis(self.rng, 2, 44100)[0] + bytes(9000)):
            with self.assertRaises(rebuild.RebuildError):
                self.tools.ogg2fsb(self.write("a.ogg", bad), self.root / "a.fsb")
            self.assertFalse((self.root / "a.fsb").exists())
            self.assertFalse((self.root / "a.fsb.part").exists())

    def test_x2(self):
        target = self.write("a", bytes(range(200)) * 3)
        rebuild.apply_x2(self.write("a.x2", struct.pack("<Q", 100)))
        self.assertEqual(target.read_bytes(), bytes(range(100)))
        records = struct.pack("<QB", 5, 2) + b"XY" + struct.pack("<QB", 90, 0) + b"Z" * 256
        rebuild.apply_x2(self.write("a.x2", struct.pack("<Q", 300) + records))
        self.assertEqual(target.read_bytes(),
                         bytes(range(5)) + b"XY" + bytes(range(7, 90)) + b"Z" * 210)
        self.assertFalse((self.root / "a.x2").exists())

    def test_joins_audio_and_patches(self):
        banks = b""
        for i in range(1, 12):
            ogg, bank = vorbis(self.rng, 2, 44100, pages=10)
            self.write(f"{i:02}.fgpack", ogg + bytes(20000))
            self.write(f"{i:02}.fgpack.x2", struct.pack("<Q", len(ogg)))
            banks += bank
        wanted = self.rng.randbytes(5000) + banks[3000:] + banks[:2000] + b"end"
        old, new = self.write("old", banks), self.write("new", wanted)
        subprocess.run([BIN / "make-hdiff", old, new, self.root / "inner.fgpack.x5"], check=True)
        old.unlink(), new.unlink()
        rebuild.join_audio(self.root, self.tools, 4)
        self.assertEqual((self.root / "inner.fgpack").read_bytes(), wanted)
        self.assertEqual([p.name for p in self.root.iterdir()], ["inner.fgpack"])

    def test_unpacks_the_inner_archive(self):
        archive = self.write("inner.fgpack", b"payload")
        listing = [rebuild.freearc.Block(["storing"], 0, 7, [("disco_Data", 0, True),
                                                            ("disco_Data/a", 7, False)])]
        with mock.patch.object(rebuild.freearc, "read_blocks", return_value=listing):
            with self.assertRaises(rebuild.NeedsUnpack):
                rebuild.unpack_inner(self.root, None)
            with self.assertRaises(rebuild.RebuildError):
                rebuild.unpack_inner(self.root, ["true"])
            self.assertTrue(archive.exists())
            copy = "import shutil, sys; shutil.copy(sys.argv[1], sys.argv[2] + '/disco_Data/a')"
            (self.root / "disco_Data").mkdir()
            rebuild.unpack_inner(self.root, [sys.executable, "-c", copy])
        self.assertEqual(self.finished(), {"disco_Data/a": b"payload"})

    def scripts(self):
        """Two bundles stored unpacked, with patches that restore them from their LZMA form."""
        self.write("work/work/pack.exe", b"..LZMA 19.00 (x86) : Igor Pavlov : Public domain")
        self.write("work/work/x.exe", b"..Xdelta version 3.0.8")
        self.write("work/work/run.exe", b"launcher")
        wanted, lines, moves = {}, [], []
        for n in ("01", "02"):
            raw = self.write(f"temp/{n}.bundle", self.rng.randbytes(3000) * 20)
            packed = self.root / "packed"
            self.tools.lzma(raw, packed, ["-d19", "-fb64", "-lc3", "-lp0", "-pb2"])
            final = self.write("final", b"UnityFS header" + packed.read_bytes()[13:])
            subprocess.run([self.tools.xdelta3, "-e", "-f", "-s", packed, final, f"{raw}.x"], check=True)
            wanted[f"disco_Data/{n}"] = final.read_bytes()
            packed.unlink(), final.unlink()
            lines.append(f'cmd /c ""fitgirl2-path\\work\\pack.exe" e -d19 -fb64 -lc3 -lp0 -pb2 {n}.bundle '
                         f'{n}.bundle_&&del {n}.bundle&&"fitgirl2-path\\work\\x.exe" -f -d -s {n}.bundle_ '
                         f'{n}.bundle.x {n}.bundle&&del {n}.bundle_ {n}.bundle.x"')
            moves.append(f'move "temp\\{n}.bundle" "disco_Data\\{n}"')
        self.write("work/work/list.txt", "\r\n".join(lines).encode())
        run = ['"fitgirl2-path\\work\\run.exe" http://example.invalid/ "fitgirl2-path\\work\\list.txt" 0',
               'del "fitgirl2-path\\work\\list.txt"', 'del "fitgirl2-path\\work\\build01.bat"']
        self.write("work/work/build01.bat", "\r\n".join(run).encode())
        self.write("mover/mover.bat", "\r\n".join([*moves, "rd /s /q temp", ""]).encode())
        return wanted

    def finished(self):
        return {p.relative_to(self.root).as_posix(): p.read_bytes()
                for p in self.root.rglob("*") if p.is_file()}

    def test_scripts(self):
        wanted = self.scripts()
        rebuild.run_scripts(self.root, self.tools, 2)
        self.assertEqual(self.finished(), wanted)

    def test_scripts_resume_after_any_command(self):
        class Stop(Exception):
            pass

        wanted = self.scripts()
        original, stops, finished = Runner.command, 0, False
        while not finished:
            calls = 0

            def command(runner, words, cwd):
                nonlocal calls
                original(runner, words, cwd)
                calls += "run.exe" not in words[0]
                if calls > min(stops, 1):    # repeat the interrupted command, then do one more
                    raise Stop               # done, but not yet noted in the journal

            with mock.patch.object(Runner, "command", command):
                try:
                    rebuild.run_scripts(self.root, self.tools, 1)
                    finished = True
                except Stop:
                    stops += 1
            self.assertLess(stops, 30)
        self.assertGreater(stops, 8)
        self.assertEqual(self.finished(), wanted)

    def test_scripts_cannot_leave_the_folder(self):
        runner = Runner(self.root, {"fitgirl-path": self.root}, self.tools, 1)
        outside = self.root.parent / "outside-target"
        (self.root / "link").symlink_to(self.root.parent)
        self.write("a", b"a")
        for text in (r"move a ..\outside-target", r"move a C:\x", r"move a link\outside-target",
                     r"rd /s /q .", r"rd /s /q fitgirl-path", "del /q /etc/passwd", "format c",
                     r"reg add HKLM", r"del \x"):
            with self.assertRaises(BatchError, msg=text):
                runner.command(text.split(" "), self.root)
        self.assertFalse(outside.exists())
        self.assertTrue((self.root / "a").exists())

    def test_verify(self):
        self.write("disco_Data/a", b"a")
        self.write("game.exe", b"mz")
        listed = {"disco_Data/a": hashlib.md5(b"a").hexdigest(), "game.exe": "0" * 32,
                  "_Bonus Content/x": "0" * 32}
        self.assertEqual(rebuild.verify(self.root, listed, 1, True), 1)
        rebuild.drop_binaries(self.root)
        self.assertEqual(rebuild.verify(self.root, listed, 1, False), 0)
        self.write("extra", b"")
        self.assertEqual(rebuild.verify(self.root, listed, 1, False), 1)


if __name__ == "__main__":
    unittest.main()
