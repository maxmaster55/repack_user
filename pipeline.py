"""Decode archive blocks through a chain of decoder processes and write out their files."""
import ctypes
import subprocess
import threading
from pathlib import Path, PurePosixPath

CHUNK = 1 << 20


class PipelineError(Exception):
    pass


def safe_target(root, name):
    """Resolve an archive path inside root; refuse anything that would escape it."""
    path = PurePosixPath(name.replace("\\", "/"))
    if path.is_absolute() or not path.parts or ".." in path.parts or ":" in name or "\0" in name:
        raise PipelineError(f"unsafe path in archive: {name!r}")
    return root.joinpath(*path.parts)


def load_crc(library):
    """The archives' CRC variant, from native/fgcrc."""
    function = ctypes.CDLL(str(library)).fgcrc
    function.restype = ctypes.c_uint32
    function.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint32]
    return lambda data, crc: function(data, len(data), crc)


def split_files(stream, block, root, on_bytes=lambda n: None, crc=None):
    """Cut a decoded solid block into its files; lengths and CRCs must match exactly."""
    for (name, size, is_dir), expected in zip(block.files, block.crcs, strict=True):
        target = safe_target(root, name)
        if is_dir:
            target.mkdir(parents=True, exist_ok=True)
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        # "x" refuses to follow or overwrite anything already there
        with open(target, "xb") as out:
            left, actual = size, 0
            while left:
                chunk = stream.read(min(CHUNK, left))
                if not chunk:
                    raise PipelineError(f"data ended early in {name}")
                out.write(chunk)
                if crc:
                    actual = crc(chunk, actual)
                left -= len(chunk)
                on_bytes(len(chunk))
        if crc and actual != expected:
            raise PipelineError(f"checksum mismatch in {name}")
    if stream.read(1):
        raise PipelineError("more data than the archive lists")


def _feed(path, offset, size, sink):
    """Copy one packed block into the first decoder."""
    try:
        with open(path, "rb") as src, sink:
            src.seek(offset)
            while size and (chunk := src.read(min(CHUNK, size))):
                sink.write(chunk)
                size -= len(chunk)
    except BrokenPipeError:
        pass  # the decoder stopped; its exit code tells why


def _supervise(process, name, failed, on_log):
    """Follow a decoder's messages and note it in `failed` if it stops with an error."""
    lines = []
    for raw in process.stderr:
        line = raw.decode("utf-8", "replace").rstrip()
        if line and not line.startswith("progress "):
            lines[:] = (lines + [line])[-20:]
            on_log(line)
    process.stderr.close()
    if process.wait() > 0:
        failed.append(f"{name} failed: {lines[-1] if lines else process.returncode}")


def decode_block(archive, block, commands, root, on_bytes=lambda n: None, on_log=lambda s: None,
                 cwd=None, crc=None):
    """Run `commands` (outermost codec first) over a block and write its files to root."""
    if not commands:
        with open(archive, "rb") as src:
            src.seek(block.offset)
            split_files(_Limited(src, block.packed), block, root, on_bytes, crc)
        return
    processes, threads = [], []
    failed = []  # in order: the first to stop is the cause, the others just lost their pipe

    def watch(target, *args):
        thread = threading.Thread(target=target, args=args, daemon=True)
        thread.start()
        threads.append(thread)

    try:
        for command in commands:
            upstream = processes[-1].stdout if processes else subprocess.PIPE
            process = subprocess.Popen(command, stdin=upstream, stdout=subprocess.PIPE,
                                       stderr=subprocess.PIPE, cwd=cwd)
            if processes:
                upstream.close()  # so a stopped decoder also stops the one before it
            processes.append(process)
            watch(_supervise, process, Path(command[0]).name, failed, on_log)
        watch(_feed, archive, block.offset, block.packed, processes[0].stdin)
        failure = None
        try:
            split_files(processes[-1].stdout, block, root, on_bytes, crc)
        except PipelineError as e:
            failure = e
        processes[-1].stdout.close()
        for thread in threads:
            thread.join()
        if failed:
            raise PipelineError(failed[0])
        if failure:
            raise failure
    finally:
        for process in processes:
            if process.poll() is None:
                process.kill()
            process.wait()
        for process in processes:
            process.stdout.close()
        for thread in threads:
            thread.join(5)


class _Limited:
    """Read at most `size` bytes from a file."""

    def __init__(self, fh, size):
        self.fh, self.left = fh, size

    def read(self, n):
        chunk = self.fh.read(min(n, self.left))
        self.left -= len(chunk)
        return chunk
