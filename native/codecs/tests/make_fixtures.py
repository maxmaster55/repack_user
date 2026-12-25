"""Regenerates data/: synthetic.py's output packed by the original compressors.

usage: make_fixtures.py TOR SREP DELTA DISPACK PRECOMP
TOR, SREP and DELTA are upstream's standalone programs, DISPACK is a stdin-to-stdout wrapper
around DISPACK_METHOD::compress, PRECOMP is built with this project (sources: ../THIRD_PARTY.md). Only needed to change the tests.
"""
import gzip
import pathlib
import subprocess
import sys
import tempfile

import synthetic

DATA = pathlib.Path(__file__).parent / "data"


def main(tor, srep, delta, dispack, precomp):
    DATA.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        source, packed = pathlib.Path(tmp, "in"), pathlib.Path(tmp, "out.bin")  # precomp insists on an extension

        def pack(name, *command):
            packed.unlink(missing_ok=True)
            subprocess.run(command, check=True, capture_output=True)
            (DATA / name).write_bytes(packed.read_bytes())

        source.write_bytes(synthetic.mixed(1))
        for level, coder in ((1, 1), (2, 2), (5, 3), (5, 4)):
            pack(f"mixed.tor{coder}", tor, "-q", f"-{level}", f"-c{coder}", f"-o{packed}", source)
        pack("mixed.delta", delta, source, packed)
        for mode in ("m3f", "m3o", "m5o"):
            pack(f"mixed.srep-{mode}", srep, f"-{mode}", "-l32", "-b32kb", "-hash-", source, packed)
        (DATA / "mixed.dispack070").write_bytes(
            subprocess.run([dispack], input=source.read_bytes(), check=True, capture_output=True).stdout)

        # Kept as a file too: another zlib version would compress it differently
        source.write_bytes(b"before" + gzip.compress(synthetic.mixed(4)[:40000], 9, mtime=0) + b"after")
        (DATA / "gzipped").write_bytes(source.read_bytes())
        pack("gzipped.pcf", precomp, "-cn", f"-o{packed}", source)

        source.write_bytes(synthetic.large(3))
        pack("large.tor3", tor, "-q", "-5", "-c3", "-b1mb", f"-o{packed}", source)


main(*sys.argv[1:])
