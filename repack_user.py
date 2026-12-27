#!/usr/bin/env python3
"""Unpack a local repack into a Steam library, or into a plain folder.

In a library, Steam then verifies the files and downloads only what is missing or different.
Decoding is native: no Wine, and setup.exe is never run.
"""
import argparse
import hashlib
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import decoders
import detect
import freearc
import pipeline
import steam


class RepackError(Exception):
    """A problem to show the user without a traceback."""


# --- Steam ------------------------------------------------------------------

def known_game(steam_root, appid):
    """Steam's entry for an app; it holds the install folder name."""
    for game in steam.known_games(steam_root) if steam_root else []:
        if game.appid == appid:
            return game
    raise RepackError(f"Steam's data has no install folder for app {appid}. "
                      "Leave out --appid to unpack into a plain folder.")


def pick_library(steam_root, wanted=None):
    """The steamapps folder to use: the library asked for, else the one with the most space."""
    found = steam.libraries(steam_root)
    if wanted:
        found = [f for f in found if f.parent.resolve() == wanted.resolve()]
    if not found:
        raise RepackError(f"not a Steam library: {wanted}" if wanted else "no Steam library found")
    return max(found, key=lambda f: shutil.disk_usage(f).free)


def available_target(steam_root, steamapps, game):
    """Where to put the game; refuses if any library already has it."""
    for other in steam.libraries(steam_root):
        target_dir(other, game.appid, game.installdir)
    return target_dir(steamapps, game.appid, game.installdir)


def target_dir(steamapps, appid, installdir):
    if not installdir or installdir in (".", "..") or re.search(r"[/\\\0]", installdir):
        raise RepackError(f"unsafe install folder name: {installdir!r}")
    if (steamapps / f"appmanifest_{appid}.acf").exists():
        raise RepackError("Steam already has this game installed or queued")
    target = steamapps / "common" / installdir
    if target.exists() and any(target.iterdir()):
        raise RepackError(f"{target} already has files in it")
    return target


def plain_target(source, folder=None):
    """Where to unpack without Steam: a new folder in `folder`, else beside the repack."""
    target = (folder or source.parent).resolve() / f"{source.name} (unpacked)"
    if target.exists() and (not target.is_dir() or any(target.iterdir())):
        raise RepackError(f"{target} already exists")
    return target


# --- Checksums --------------------------------------------------------------

def read_md5_lists(source):
    """Yield (file, md5) for every entry in the source's .md5 lists."""
    for listing in sorted(source.rglob("*.md5")):
        for line in listing.read_text("utf-8-sig", "replace").splitlines():
            if m := re.match(r"([0-9a-fA-F]{32})\s+\*?(.+?)\s*$", line):
                yield listing.parent / m[2].replace("\\", "/"), m[1].lower()


def verify(source, log=print):
    entries = list(read_md5_lists(source))
    if not entries:
        log("  no .md5 list found, skipping")
        return
    present = [(f, md5) for f, md5 in entries if f.is_file()]
    for f, _ in entries:
        if not f.is_file():
            log(f"  not downloaded (may be optional): {f.name}")

    def matches(entry):
        with entry[0].open("rb") as fh:
            return hashlib.file_digest(fh, "md5").hexdigest() == entry[1]

    with ThreadPoolExecutor(4) as pool:
        bad = [f.name for (f, _), ok in zip(present, pool.map(matches, present)) if not ok]
    if bad:
        raise RepackError("corrupt files, download again: " + ", ".join(bad))
    log(f"  {len(present)} files OK")


# --- Unpacking --------------------------------------------------------------

class Progress:
    """Reports steps as text, or as JSON lines for the GUI (see gui/qml/UnpackPage.qml)."""

    def __init__(self, as_json):
        self.as_json, self.weights, self.done, self.last = as_json, {}, {}, 0.0

    def _emit(self, **event):
        print(json.dumps(event), flush=True)

    def steps(self, steps, target):
        """`steps` holds (id, title, detail, weight)."""
        self.weights = {i: weight for i, _, _, weight in steps}
        self.titles = {i: title for i, title, *_ in steps}
        if self.as_json:
            self._emit(event="steps", target=str(target),
                       steps=[{"id": i, "title": t, "detail": d} for i, t, d, _ in steps])

    def update(self, step, value):
        first, finished = step not in self.done, value >= 1
        self.done[step] = min(value, 1)
        if not (first or finished) and time.monotonic() - self.last < 0.5:
            return
        self.last = time.monotonic()
        total = sum(self.weights[i] * v for i, v in self.done.items()) / sum(self.weights.values())
        if self.as_json:
            self._emit(event="progress", id=step, value=self.done[step], total=total)
        elif first or finished:
            print(f"[{total:4.0%}] {self.titles[step]}{' done' if finished else ''}", flush=True)

    def log(self, line):
        print(line, file=sys.stderr, flush=True)


def tools_dir():
    return Path(os.environ.get("REPACK_USER_TOOLS", Path(__file__).resolve().parent / "tools"))


def make_decoders(helpers, scratch):
    # Leave memory for the rest of the system; lolz picks its thread count to fit this
    memory = os.sysconf("SC_AVPHYS_PAGES") * os.sysconf("SC_PAGE_SIZE")
    limit = min(max(memory, 1 << 30), 3 << 30)
    return decoders.Decoders(tools_dir(), helpers, scratch, limit, os.cpu_count())


def unpack_archive(archive, folder, chain, scratch, on_bytes=lambda n: None, on_log=lambda s: None):
    crc = pipeline.load_crc(tools_dir() / "libfgcrc.so")
    for block in freearc.read_blocks(archive):
        commands = chain(block.codecs) if block.packed else []
        pipeline.decode_block(archive, block, commands, folder, on_bytes, on_log, scratch, crc)


# How far the rebuild is when it prints a line starting with these words
REBUILD_PHASES = {"Converting": 0.02, "Rebuilding": 0.3, "Unpacking": 0.4, "Following": 0.7,
                  "Left": 0.85, "Checked": 1}


def rebuild(work, out, setup, helpers, progress):
    """Turn the unpacked files into game files and check them against the installer's list."""
    extract = shlex.join([sys.executable, __file__, "--extract", str(helpers), str(work / "tmp")])
    script = Path(__file__).resolve().parent / "native/rebuild/rebuild.py"
    command = [sys.executable, "-u", str(script), str(out), "--tools", str(tools_dir()),
               "--setup", str(setup), "--unpack", extract]
    last = ""
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors="replace") as process:
        for line in process.stdout:
            last = line.strip()
            progress.log(last)
            if phase := REBUILD_PHASES.get(last.split(" ")[0]):
                progress.update("rebuild", min(phase, 0.99))
    if process.returncode:
        raise RepackError(f"rebuilding the game files failed: {last}")


# --- Main -------------------------------------------------------------------

def unsupported_codecs(found):
    chains = [b.codecs for f in found if not f.optional for b in f.blocks if b.packed]
    return list(dict.fromkeys(c for chain in chains for c in decoders.unsupported(chain)))


def scan(source, steam_root, library=None):
    """Everything the GUI needs to show about a repack folder."""
    found = detect.scan(source)
    try:
        games = steam.known_games(steam_root) if steam_root else []
        steamapps = pick_library(steam_root, library) if games else None
    except (steam.SteamError, RepackError) as e:    # Steam is optional
        print(f"Steam libraries not used: {e}", file=sys.stderr)
        games, steamapps = [], None

    def problem(find_target, *args):
        try:
            find_target(*args)
        except RepackError as e:
            return str(e)
        return ""

    def place(folder):
        return {"library": str(folder), "free": shutil.disk_usage(folder).free}

    plain = (library or source.parent).resolve()
    choices = [{"appid": 0, "name": source.name, "hero": "",
                "problem": problem(plain_target, source, library), **place(plain)}]
    if games:
        shared = place(steamapps.parent)
        choices += [{"appid": g.appid, "name": g.name,
                     "problem": problem(available_target, steam_root, steamapps, g),
                     "hero": str(steam.artwork(steam_root, g.appid, "library_hero.jpg") or ""),
                     **shared} for g in games]
    guess = steam.match_game(games, source.name)
    return {
        "event": "scan",
        "folder": str(source),
        "files": [{"name": f.path.name, "kind": f.kind, "decoders": f.decoders,
                   "packed": f.path.stat().st_size, "size": f.unpacked,
                   "optional": f.optional}
                  for f in found if f.is_data],
        "missing": unsupported_codecs(found),
        "games": choices,      # app ID 0 is a plain folder
        "suggested": guess.appid if guess else 0,
    }


def tree_size(path):
    return sum(f.lstat().st_size for f in path.rglob("*") if not f.is_dir())


def run(args):
    source = args.source.resolve()
    if args.detect:
        if not source.is_dir():
            raise RepackError(f"{source} is not a folder")
        if args.json:
            print(json.dumps(scan(source, args.steam_root or steam.find_root(), args.library)), flush=True)
        else:
            detect.report(detect.scan(source))
        return
    setup = source / args.setup
    if not setup.is_file():
        raise RepackError(f"{setup} not found")
    steam_root = args.steam_root or steam.find_root()
    if args.appid:
        game = known_game(steam_root, args.appid)
        base = pick_library(steam_root, args.library)
        target = available_target(steam_root, base, game)
    else:
        target = plain_target(source, args.library)
        base = target.parent

    archives = [f for f in detect.scan(source) if f.blocks and not f.optional]
    if not archives:
        raise RepackError("no repack archives in this folder")
    if bad := unsupported_codecs(archives):
        raise RepackError(f"unsupported codecs: {', '.join(bad)}")
    size = sum(f.unpacked for f in archives)
    # The rebuild holds the pieces, the rebuilt inner archive and its contents in turn
    need, free = size * 2, shutil.disk_usage(base).free
    if free < need and not args.ignore_space:
        raise RepackError(f"about {need / 1e9:.0f} GB free space needed, {free / 1e9:.0f} GB "
                          "available (--ignore-space to continue)")

    progress = Progress(args.json)
    progress.steps([("check", "Check files", "", size * 0.05)]
                   + [(f.path.name, f.path.name, ", ".join(f.decoders), f.unpacked)
                      for f in archives]
                   + [("rebuild", "Rebuild and verify game files", "", size * 0.4)], target)
    progress.update("check", 0)
    if not args.skip_md5:
        verify(source, progress.log)
    if args.check:
        progress.log("Checks passed; nothing was unpacked.")
        return

    # Staged beside the target so that placing it is a rename, not a copy.
    work = Path(tempfile.mkdtemp(prefix=".repack_user-", dir=base))
    try:
        out, helpers, scratch = work / "out", work / "helpers", work / "tmp"
        for folder in (out, helpers, scratch):
            folder.mkdir()
        decoders.extract_helpers(setup, helpers)
        chain = make_decoders(helpers, scratch).chain
        for archive in archives:            # fail now rather than halfway through
            for block in archive.blocks:
                chain(block.codecs)
        progress.update("check", 1)

        for archive in archives:
            name, done = archive.path.name, 0

            def on_bytes(n):
                nonlocal done
                done += n
                progress.update(name, min(done / archive.unpacked, 0.999))

            progress.update(name, 0)
            unpack_archive(archive.path, out, chain, scratch, on_bytes, progress.log)
            progress.update(name, 1)
        progress.update("rebuild", 0)
        rebuild(work, out, setup, helpers, progress)

        target.parent.mkdir(exist_ok=True)
        if target.exists():
            target.rmdir()  # target_dir() only accepts an empty folder
        out.rename(target)
        progress.update("rebuild", 1)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    progress.log(f"Done: {tree_size(target) / 1e9:.1f} GB in {target}. "
                 + ("Now click Install in Steam; it adds the programs." if args.appid else
                    "Programs (.exe and .dll) are not included."))


def extract(helpers, scratch, archive, folder):
    """Internal: unpack one archive for the rebuild step."""
    unpack_archive(Path(archive), Path(folder), make_decoders(Path(helpers), Path(scratch)).chain,
                   Path(scratch))


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("source", type=Path, help="folder containing setup.exe")
    p.add_argument("--appid", type=int,
                   help="number in the Steam store URL (default: unpack into a plain folder)")
    p.add_argument("--detect", action="store_true",
                   help="only identify the data files and the decoders they need")
    p.add_argument("--json", action="store_true", help="report as JSON lines, for the GUI")
    p.add_argument("--setup", default="setup.exe")
    p.add_argument("--steam-root", type=Path,
                   help="Steam's data folder (default: found automatically)")
    p.add_argument("--library", type=Path,
                   help="Steam library to use (default: the one with the most free space); "
                        "without --appid, the folder to unpack in (default: beside the repack)")
    p.add_argument("--ignore-space", action="store_true")
    p.add_argument("--check", action="store_true", help="run the checks only, unpack nothing")
    p.add_argument("--skip-md5", action="store_true", help="don't verify the .md5 list first")
    # Turn a polite kill (the GUI's Cancel) into an exception so staging is cleaned up
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    try:
        if sys.argv[1:2] == ["--extract"]:
            extract(*sys.argv[2:])
        else:
            run(p.parse_args())
    except (RepackError, steam.SteamError, decoders.DecoderError, pipeline.PipelineError,
            freearc.FormatError, decoders.SetupError, OSError) as e:
        sys.exit(f"error: {e}")
    except KeyboardInterrupt:
        sys.exit("interrupted")


if __name__ == "__main__":
    main()
