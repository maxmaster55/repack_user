"""Carry out the few batch commands an installer uses, inside one folder, without running them.

Scripts come from the archives, so nothing here starts a program they name: only the known
operations below exist, and every path must stay inside `root`.
"""
import re
import shutil
import threading
from concurrent.futures import ThreadPoolExecutor

LZMA_ENCODER = re.compile(rb"LZMA (\d+\.\d+)[^\0]*Igor Pavlov")
LZMA_VERSION = b"19.00"
TOKEN = re.compile(r'(?:"[^"]*"|[^\s"])+')
SWITCH = re.compile(r"/[a-zA-Z]")
IGNORED = {"echo", "cls", "rem", "@echo", "@cls", "title"}


class BatchError(Exception):
    pass


class Runner:
    def __init__(self, root, folders, tools, jobs):
        """`folders` maps the placeholders in the scripts to folders below `root`."""
        self.root, self.folders, self.tools, self.jobs = root.resolve(), folders, tools, jobs
        self.journal = root / ".rebuild-done"
        self.done = set(self.journal.read_text().splitlines()) if self.journal.exists() else set()
        self.lock = threading.Lock()
        self.programs = {}

    def script(self, path, cwd):
        for line in self._lines(path):
            self.line(path, *line, cwd)

    def _lines(self, path):
        return [(n, text.strip()) for n, text in enumerate(path.read_text("latin-1").splitlines(), 1)
                if text.strip()]

    def line(self, path, number, text, cwd):
        wrapped = re.fullmatch(r'cmd(?:\.exe)? /c "(.*)"', text, re.I)
        for i, command in enumerate((wrapped[1] if wrapped else text).split("&&")):
            key = f"{path.relative_to(self.root)}:{number}:{i}"
            if key in self.done:
                continue
            try:
                self.command([t.replace('"', "") for t in TOKEN.findall(command)], cwd)
            except (BatchError, OSError) as e:
                raise BatchError(f"{path.name} line {number}: {e}") from e
            with self.lock, self.journal.open("a") as fh:
                fh.write(key + "\n")

    def command(self, words, cwd):
        if not words:
            return
        name = words[0].lower()
        if name in IGNORED:
            return
        action = getattr(self, "_" + name, None) if name.isalpha() else None
        if action:
            plain = [w for w in words[1:] if not SWITCH.fullmatch(w)]
            action([self.path(w, cwd) for w in plain])
        else:
            self._program(self.path(words[0], cwd), words[1:], cwd)

    def path(self, text, cwd):
        """Turn a Windows path from a script into one below `root`, ignoring letter case."""
        parts, at = [p for p in text.split("\\") if p not in ("", ".")], cwd
        if parts and parts[0] in self.folders:
            at = self.folders[parts.pop(0)]
        elif text.startswith("\\") or ":" in text or "/" in text:
            raise BatchError(f"path outside the game folder: {text}")
        for part in parts:
            if not (at / part).exists() and at.is_dir():
                part = next((e.name for e in at.iterdir() if e.name.lower() == part.lower()), part)
            at /= part
        if not at.resolve().is_relative_to(self.root) or at.resolve() == self.root:
            raise BatchError(f"path outside the game folder: {text}")
        return at

    # Commands. Each one can be repeated after an interruption.

    def _move(self, paths):
        source, target = self._pair(paths)
        if not source.exists() and target.is_file():
            return
        if target.is_dir():
            target /= source.name
        target.parent.mkdir(parents=True, exist_ok=True)
        source.replace(target)

    def _copy(self, paths):
        source, target = self._pair(paths)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target / source.name if target.is_dir() else target)

    def _del(self, paths):
        for path in paths:
            for match in path.parent.glob(path.name) if "*" in path.name else [path]:
                match.unlink(missing_ok=True)

    def _rd(self, paths):
        for path in paths:
            if path.exists():
                shutil.rmtree(path)

    _rmdir = _rd

    def _md(self, paths):
        for path in paths:
            path.mkdir(parents=True, exist_ok=True)

    _mkdir = _md

    @staticmethod
    def _pair(paths):
        if len(paths) != 2:
            raise BatchError("expected a source and a target")
        return paths

    def _program(self, program, args, cwd):
        """Do what a bundled helper does. Helpers are recognised by content, not by name."""
        kind = self._identify(program)
        if kind == "lzma" and args[:1] == ["e"]:
            switches = [a for a in args[1:] if a.startswith("-")]
            source, target = self._pair([self.path(a, cwd) for a in args[1:] if not a.startswith("-")])
            self.tools.lzma(source, target, switches)
        elif kind == "xdelta" and "-d" in args and args[-4:-3] == ["-s"]:
            self.tools.xdelta(*(self.path(a, cwd) for a in args[-3:]))
        elif kind == "launcher":
            lists = [self.path(a, cwd) for a in args if a.lower().endswith(".txt")]
            if len(lists) != 1:
                raise BatchError(f"{program.name}: expected one command list")
            self._parallel(lists[0], cwd)
        else:
            raise BatchError(f"unknown use of {program.name}: {' '.join(args)}")

    def _identify(self, program):
        if not program.is_file():
            raise BatchError(f"unknown command {program.name}")
        if program not in self.programs:
            data = program.read_bytes()
            encoder = LZMA_ENCODER.search(data)
            if encoder and encoder[1] != LZMA_VERSION:
                raise BatchError(f"{program.name} is LZMA {encoder[1].decode()}; only "
                                 f"{LZMA_VERSION.decode()} is reproduced exactly")
            self.programs[program] = ("lzma" if encoder else "xdelta" if b"Xdelta version 3" in data
                                      else "launcher")
        return self.programs[program]

    def _parallel(self, commands, cwd):
        if not commands.exists():      # the script deletes its list when it is finished
            return
        with ThreadPoolExecutor(self.jobs) as pool:
            tasks = [pool.submit(self.line, commands, *line, cwd) for line in self._lines(commands)]
            try:
                for task in tasks:
                    task.result()
            except BaseException:
                pool.shutdown(cancel_futures=True)
                raise
