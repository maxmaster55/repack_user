"""Turn a codec chain into decoder commands. Windows decoders run in a sandbox."""
import hashlib
import os
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "native/rebuild"))
from installer_md5 import SetupError, stored_files  # noqa: E402

NATIVE = {"tor", "srep", "delta", "dispack070", "pref", "xt3u"}   # decoded by native/codecs
LOADER64 = {"rzs": "rz-1.03.7-stdio.exe", "rzwb": "rz-1.03.7-stdio.exe", "magic2": "cls-magic2_x64.exe"}
LOADER32 = {"mpzz": "oggre_dec.exe", "mpz": "mpz.exe"}     # only inside 4x4

# The closed decoders are taken from the user's own setup.exe. Only these tested versions run.
HELPERS = {
    "97bcd2d34fd503f0affa729715e5be4656aa4bc5": "rz-1.03.7-stdio.exe",
    "e06a12c60a99bc4ccc2a21774c82c80a6159aa67": "cls-magic2_x64.exe",
    "2951f794ee4d52b85963b2c387447fb92faae7b5": "oggre_dec.exe",
    "e63781cd75be2372c8882cc8d1b137f0451ec03d": "mpz.exe",
    "b763fdab1231d1fc314b3003ff35f50d41e15448": "MpzSlimmer.dll",
}


class DecoderError(Exception):
    pass


def extract_helpers(setup, folder):
    """Copy the known decoders out of setup.exe; returns the names found."""
    found = set()
    for content in stored_files(setup):
        if name := HELPERS.get(hashlib.sha1(content).hexdigest()):
            (folder / name).write_bytes(content)
            found.add(name)
    return found


def inner_codec(spec):
    """The codec inside a 4x4 spec such as '4x4:b128mb:mpzz' or '4x4:tor:16mb:c3'."""
    known = NATIVE | LOADER32.keys()
    return next((p for p in spec.split(":")[1:] if p in known), None)


def unsupported(codecs):
    """Codec specs in a chain that nothing here can decode."""
    bad = []
    for spec in codecs:
        name = spec.split(":")[0]
        if name == "4x4":
            ok = inner_codec(spec) is not None
        else:
            ok = name == "storing" or name in NATIVE or name in LOADER64
        if not ok:
            bad.append(spec)
    return bad


class Decoders:
    """Builds commands. `tools` holds the native programs, `helpers` the Windows ones."""

    def __init__(self, tools, helpers, scratch, memory, jobs):
        self.tools, self.helpers, self.scratch = tools, helpers, scratch
        self.memory, self.jobs = memory, jobs

    def _tool(self, name):
        if path := shutil.which(name, path=os.pathsep.join([str(self.tools), os.environ["PATH"]])):
            return str(Path(path).resolve())
        raise DecoderError(f"missing program: {name}")

    def _helper(self, name):
        if not (self.helpers / name).is_file():
            raise DecoderError(f"this setup.exe has no tested version of {name}")
        return f"/helpers/{name}"

    def sandbox(self, program, workdir):
        """No network, no home folder; only `workdir` is writable."""
        path = self._tool(program)
        command = [self._tool("bwrap"), "--unshare-all", "--die-with-parent", "--new-session",
                   "--clearenv", "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp"]
        for folder in ("/nix/store", "/usr", "/lib", "/lib64"):
            command += ["--ro-bind-try", folder, folder]
        return command + ["--ro-bind", path, f"/bin/{program}",
                          "--ro-bind", str(self.helpers), "/helpers",
                          "--bind", str(workdir), "/work", "--chdir", "/work", f"/bin/{program}"]

    def _command(self, spec):
        name = spec.split(":")[0]
        if name in LOADER64:
            return [*self.sandbox("loader64", self.scratch), name,
                    "--exe", self._helper(LOADER64[name]), "--memory", str(self.memory)]
        command = [self._tool("codecs"), spec, "--tmp", str(self.scratch)]
        if name == "4x4" and (inner := inner_codec(spec)) in LOADER32:
            # Each inner decoder uses two threads
            command += ["--threads", str(max(1, self.jobs // 2)), "--inner", sys.executable,
                        str(Path(__file__).resolve()), inner, str(self.tools), str(self.helpers),
                        str(self.scratch)]
        return command

    def chain(self, codecs):
        """Commands for a block, outermost codec first."""
        if bad := unsupported(codecs):
            raise DecoderError(f"unsupported codec: {', '.join(bad)}")
        return [self._command(spec) for spec in reversed(codecs) if spec != "storing"]


def run_inner(codec, tools, helpers, scratch):
    """Decode one 4x4 block from stdin to stdout with a program that needs real files."""
    import subprocess
    import tempfile
    with tempfile.TemporaryDirectory(dir=scratch) as folder:
        work = Path(folder)
        with open(work / "in", "wb") as fh:
            shutil.copyfileobj(sys.stdin.buffer, fh)
        decoders = Decoders(Path(tools), Path(helpers), work, 0, 1)
        command = [*decoders.sandbox("loader32", work), codec,
                   "--exe", decoders._helper(LOADER32[codec]), "in", "out"]
        if code := subprocess.run(command, stdin=subprocess.DEVNULL).returncode:
            return code if code > 0 else 1
        with open(work / "out", "rb") as fh:
            shutil.copyfileobj(fh, sys.stdout.buffer, 1 << 20)
    return 0


if __name__ == "__main__":
    sys.exit(run_inner(*sys.argv[1:]))
