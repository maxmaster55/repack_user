#!/usr/bin/env python3
"""Turn a repack's unpacked files into the finished game folder (see README.md for the steps)."""
import argparse
import hashlib
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import freearc  # noqa: E402
from batch import BatchError, Runner  # noqa: E402
from installer_md5 import SetupError, md5_list  # noqa: E402

NEEDS_UNPACK = 3
SCRIPTS = [("work/work", "temp"), ("mover", ".")]   # (folder of the .bat files, where they run)
BINARIES = {".exe", ".dll"}
BONUS = "_Bonus Content/"


class RebuildError(Exception):
    pass


class NeedsUnpack(Exception):
    pass


class Tools:
    """The native programs. Results appear under their final name only once complete."""

    def __init__(self, folder):
        path = os.pathsep.join(filter(None, [folder and str(folder.resolve()), os.environ.get("PATH")]))
        self.rebuild = shutil.which("repack-rebuild", path=path)
        self.xdelta3 = shutil.which("xdelta3", path=path)
        missing = [n for n, p in (("repack-rebuild", self.rebuild), ("xdelta3", self.xdelta3)) if not p]
        if missing:
            raise RebuildError(f"not found in --tools or PATH: {', '.join(missing)}")

    @staticmethod
    def _run(command, target):
        part = target.with_name(target.name + ".part")
        done = subprocess.run([str(part) if c is target else str(c) for c in command],
                              stdin=subprocess.DEVNULL, capture_output=True, text=True)
        if done.returncode:
            part.unlink(missing_ok=True)
            raise RebuildError(done.stderr.strip() or f"{command[0]} failed ({done.returncode})")
        part.replace(target)

    def ogg2fsb(self, source, target):
        self._run([self.rebuild, "ogg2fsb", source, target], target)

    def hdiff(self, diff, target, olds):
        self._run([self.rebuild, "hdiff", diff, target, *olds], target)

    def lzma(self, source, target, switches):
        self._run([self.rebuild, "lzma", *switches, source, target], target)

    def xdelta(self, old, diff, target):
        self._run([self.xdelta3, "-f", "-d", "-s", old, diff, target], target)


def apply_x2(patch):
    """x2.exe: the target's final size, then (offset, length byte with 0 = 256, data) records."""
    target, data = patch.with_suffix(""), patch.read_bytes()
    if len(data) < 8:
        raise RebuildError(f"{patch.name}: too short")
    size = struct.unpack_from("<Q", data)[0]
    with target.open("r+b") as fh:
        pos = 8 if len(data) >= 18 else len(data)     # shorter files only set the size
        while pos < len(data):
            offset, length = struct.unpack_from("<QB", data, pos)
            length = length or 256
            chunk = data[pos + 9:pos + 9 + length]
            if len(chunk) != length:
                raise RebuildError(f"{patch.name}: cut short")
            fh.seek(min(offset, size))
            fh.write(chunk)
            pos += 9 + length
        fh.truncate(size)
    patch.unlink()


def numbered(root, suffix):
    """Files named 01.fgpack, 02.fgpack, ... in numeric order."""
    files = [p for p in root.iterdir() if re.fullmatch(r"\d+" + re.escape(suffix), p.name)]
    return sorted(files, key=lambda p: int(p.name.split(".")[0]))


def join_audio(root, tools, jobs):
    """Rebuild the archive made of the numbered Ogg pieces: 01.fgpack ... + inner.fgpack.x5."""
    for patch in sorted(root.glob("*.x2")):
        apply_x2(patch)
    for patch in sorted(root.glob("*.x5")):
        target = patch.with_suffix("")
        pieces = numbered(root, target.suffix)

        def convert(piece):
            tools.ogg2fsb(piece, piece.with_name(piece.name + ".fsb"))
            piece.unlink()

        print(f"Converting {len(pieces)} audio pieces", flush=True)
        with ThreadPoolExecutor(jobs) as pool:
            list(pool.map(convert, pieces))
        banks = numbered(root, target.suffix + ".fsb")
        gaps = [i for i, b in enumerate(banks, 1) if int(b.name.split(".")[0]) != i]
        if not banks or gaps:
            raise RebuildError(f"{patch.name}: audio pieces are missing")
        print(f"Rebuilding {target.name}", flush=True)
        tools.hdiff(patch, target, banks)
        patch.unlink()
    for bank in root.glob("*.fgpack.fsb"):      # also those left by an interruption right here
        bank.unlink()


def unpack_inner(root, unpack):
    """The rebuilt file is itself an archive. Unpack it, check sizes, and delete it."""
    for archive in sorted(root.glob("*.fgpack")):
        try:
            blocks = freearc.read_blocks(archive)
        except freearc.FormatError as e:
            raise RebuildError(f"{archive.name}: {e}") from e
        files = [(root / path, size) for b in blocks for path, size, is_dir in b.files if not is_dir]
        if not all(p.resolve().is_relative_to(root.resolve()) for p, _ in files):
            raise RebuildError(f"{archive.name}: contains paths outside the game folder")

        def incomplete():
            return [p for p, size in files if not p.is_file() or p.stat().st_size != size]

        if incomplete():
            if not unpack:
                raise NeedsUnpack(f"unpack {archive} into {root}, then run this again")
            print(f"Unpacking {archive.name}", flush=True)
            if subprocess.run([*unpack, str(archive), str(root)]).returncode:
                raise RebuildError(f"{archive.name}: unpacking failed")
            if incomplete():
                raise RebuildError(f"{archive.name}: {incomplete()[0].name} is missing or incomplete")
        archive.unlink()


def run_scripts(root, tools, jobs):
    folders = {"fitgirl-path": root, "fitgirl2-path": root / "work"}
    runner = Runner(root, folders, tools, jobs)
    for folder, cwd in SCRIPTS:
        for script in sorted((root / folder).glob("*.bat")):
            print(f"Following {script.name}", flush=True)
            runner.script(script, root / cwd)
    for folder, _ in SCRIPTS:
        shutil.rmtree(root / Path(folder).parts[0], ignore_errors=True)
    runner.journal.unlink(missing_ok=True)


def drop_binaries(root):
    """Programs from a repack may be modified, and Steam supplies its own."""
    dropped = [p for p in root.rglob("*") if p.is_file() and p.suffix.lower() in BINARIES]
    for path in dropped:
        path.unlink()
    print(f"Left to Steam: {len(dropped)} programs and libraries")


def verify(root, expected, jobs, keep_binaries):
    """Compare the folder with the installer's own checksums. Returns the number of problems."""
    if not (root / BONUS).exists():
        expected = {p: d for p, d in expected.items() if not p.startswith(BONUS)}
    if not keep_binaries:
        expected = {p: d for p, d in expected.items() if Path(p).suffix.lower() not in BINARIES}

    def problem(item):
        path, digest = root / item[0], item[1]
        if not path.is_file():
            return f"missing: {item[0]}"
        with path.open("rb") as fh:
            return None if hashlib.file_digest(fh, "md5").hexdigest() == digest else f"differs: {item[0]}"

    with ThreadPoolExecutor(jobs) as pool:
        problems = [p for p in pool.map(problem, expected.items()) if p]
    present = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
    problems += [f"not in the list: {p}" for p in sorted(present - expected.keys())]
    print(*problems, sep="\n", end="\n" if problems else "")
    print(f"Checked {len(expected)} files, {len(problems)} problems")
    return len(problems)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("staging", type=Path, help="folder with every unpacked file; changed in place")
    parser.add_argument("--tools", type=Path, metavar="BIN_DIR",
                        help="folder with repack-rebuild and xdelta3 (default: PATH)")
    parser.add_argument("--jobs", type=int, default=os.cpu_count(), metavar="N")
    parser.add_argument("--unpack", type=shlex.split, metavar="COMMAND",
                        help="program that unpacks a FreeArc archive: COMMAND ARCHIVE FOLDER")
    parser.add_argument("--setup", type=Path, metavar="SETUP_EXE",
                        help="check the result against the MD5 list in this installer")
    parser.add_argument("--keep-binaries", action="store_true", help="keep the repack's .exe and .dll")
    args = parser.parse_args()
    root, jobs = args.staging.resolve(), max(1, args.jobs)
    try:
        if not root.is_dir():
            raise RebuildError(f"{root} is not a folder")
        expected = md5_list(args.setup) if args.setup else None
        tools = Tools(args.tools)
        join_audio(root, tools, jobs)
        unpack_inner(root, args.unpack)
        run_scripts(root, tools, jobs)
        if not args.keep_binaries:
            drop_binaries(root)
    except NeedsUnpack as e:
        print(e, file=sys.stderr)
        return NEEDS_UNPACK
    except (RebuildError, BatchError, SetupError, OSError, subprocess.SubprocessError) as e:
        print(f"rebuild: {e}", file=sys.stderr)
        return 1
    return 1 if expected is not None and verify(root, expected, jobs, args.keep_binaries) else 0


if __name__ == "__main__":
    sys.exit(main())
