"""Quick tests of the codecs program: test_codecs.py PATH_TO_CODECS"""
import pathlib
import random
import struct
import subprocess
import sys
import tempfile
import unittest

import synthetic

DATA = pathlib.Path(__file__).parent / "data"
CODECS = None
STORED = 0xffffffff


def run(*args, data):
    return subprocess.run([CODECS, *args], input=data, capture_output=True, timeout=60)


def u32(*values):
    return struct.pack(f"<{len(values)}I", *values)


def four_by_four(*blocks):
    """blocks: (unpacked size or STORED, packed data)"""
    return u32(0) + b"".join(u32(size, len(data)) + data for size, data in blocks)


def srep_header(version=3, min_len=0):
    return u32(0x26351817, 0x50455253, version | 1 << 8, min_len)


def srep_block(size, matches, literals):
    records = b"".join(u32(lits, dist, 0, length) for lits, dist, length in matches)
    return u32(len(literals), size, len(records)) + bytes(16) + records + literals


def srep_random(rng, version, base, block_sizes, max_length):
    """A valid stream of random matches, some of them long-distance, and what it unpacks to"""
    out, literals, start = bytearray(), [], 0
    records = [[] for _ in block_sizes]      # (source, destination, length), relative to the output
    starts = []
    for i, size in enumerate(block_sizes):
        starts.append(start)
        end, plain = start + size, bytearray()
        while len(out) < end:
            fresh = rng.randbytes(min(rng.randrange(max_length), end - len(out)))
            out += fresh
            plain += fresh
            to = len(out)
            length = min(rng.randint(1, max_length), end - to)
            if version == 1:
                length -= length % base
            home = rng.randrange(i + 1)      # block to copy from
            source = rng.randrange(starts[home], max(starts[home] + 1, min(starts[home] + block_sizes[home], to)))
            if version == 1:
                source -= source % base
            elif version == 3:
                length = min(length, starts[home] + block_sizes[home] - source)
            if length < max(base, 1) or not starts[home] <= source < to:
                continue
            period = bytes(out[source:source + length])
            out += (period * (length // len(period) + 1))[:length]
            records[home if version == 3 else i].append((source, to, length))
        literals.append(bytes(plain))
        start = end

    packed = b""
    for i, size in enumerate(block_sizes):
        at, matches = starts[i], b""
        for source, to, length in sorted(records[i]) if version == 3 else records[i]:
            if version == 1:
                matches += u32(to - at, (to // base * base - source) // base, length // base - 1)
            else:
                matches += u32((source if version == 3 else to) - at, to - source, 0, length - base)
            at = source if version == 3 else to + length
        packed += u32(len(literals[i]), size, len(matches)) + bytes(16) + matches + literals[i]
    return bytes(out), srep_header(version, base) + packed


class Case(unittest.TestCase):
    def decodes(self, expected, *args, data):
        result = run(*args, data=data)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(result.stdout == expected, "wrong output")
        self.assertTrue(result.stderr.endswith(b"progress %d\n" % len(expected)), result.stderr)

    def fails(self, *args, data, message=b"codecs: "):
        result = run(*args, data=data)
        self.assertIn(result.returncode, (1, 2), result.stderr)
        self.assertIn(message, result.stderr)


def xtool(old_size, option=1 | 12 << 3, tail=b""):
    """b"head", an LZ4 block of 1000 times "a", b"tail" """
    stream = b"a" * 1000
    return (b"XTL0" + u32(1) + b"\x05unity" + u32(0, 0xfffffffe) + b"\0"
            + u32(0, 1) + struct.pack("<Q", len(stream)) + struct.pack("<BIIIBI", 0, old_size, 1000, 0, 7, option)
            + stream + u32(4) + b"head" + u32(4) + b"tail" + u32(0, 0x80000000) + tail)


class Xtool(Case):
    PACKED = bytes.fromhex("1f610100ffffffd2506161616161")

    def test_decode(self):
        self.decodes(b"head" + self.PACKED + b"tail", "xt3u", data=xtool(len(self.PACKED)))

    def test_corrupt(self):
        good = xtool(len(self.PACKED))
        self.fails("xt3u", data=xtool(len(self.PACKED) + 1), message=b"not reproduced")
        self.fails("xt3u", data=xtool(len(self.PACKED), option=2), message=b"unsupported")
        self.fails("xt3u", data=good + b"x", message=b"after the end")
        for size in range(len(good)):
            self.fails("xt3u", data=good[:size])


class Fixtures(Case):
    """Data packed by the original compressors."""
    mixed = synthetic.mixed(1)
    SPECS = {"tor1": "tor", "tor2": "tor:2", "tor3": "tor:16mb:c3", "tor4": "tor", "delta": "delta",
             "dispack070": "dispack070", "srep-m3f": "srep:m3f:mem228mb", "srep-m3o": "srep:m3o", "srep-m5o": "srep"}

    packed = [(spec, (DATA / f"mixed.{suffix}").read_bytes()) for suffix, spec in SPECS.items()]

    def test_decode(self):
        with tempfile.TemporaryDirectory() as tmp:
            for spec, packed in self.packed:
                with self.subTest(spec):
                    self.decodes(self.mixed, spec, "--tmp", tmp, data=packed)

    def test_output_beyond_the_window(self):
        self.decodes(synthetic.large(3), "tor", data=(DATA / "large.tor3").read_bytes())

    def test_truncated(self):
        for spec, packed in self.packed:
            self.fails(spec, "--tmp", "/tmp", data=packed[:len(packed) * 2 // 3])

    def test_damaged(self):
        """Never crashes; without checksums in these formats the output may just be wrong."""
        rng = random.Random(1)
        for spec, packed in self.packed:
            for _ in range(20):
                bad = bytearray(packed)
                for _ in range(rng.randint(1, 4)):
                    bad[rng.randrange(min(len(bad), rng.choice((40, 1 << 30))))] = rng.randrange(256)
                code = run(spec, "--tmp", "/tmp", data=bytes(bad)).returncode
                self.assertIn(code, (0, 1), f"{spec} exit code")


class Delta(Case):
    # The example in the format description: two tables with skipped bytes around them
    packed = bytes.fromhex("14000000 08000000 0200000000000000 1400000004000000 0300000002000000"
                           "4849 070707 ff0010 020002 ffffed 3412 f000 2121")
    unpacked = bytes.fromhex("4849 ff000710 01010712 000107ff 3412 2413 2121")

    @staticmethod
    def block(data, *tables):
        return u32(len(data), 4 * len(tables)) + b"".join(u32(*array) for array in zip(*tables)) + data

    def test_blocks(self):
        self.decodes(b"", "delta", data=b"")
        self.decodes(self.unpacked + b"abc" + self.unpacked, "delta",
                     data=self.packed + self.block(b"") + self.block(b"abc") + self.packed)

    def test_row_types(self):
        row = bytes(range(30))
        self.decodes(row * 3, "delta", data=self.block(row * 3, (0, (1 << 31) - 1, 3)))         # all immutable
        self.decodes(b"\xff" * 30 + b"\xfe" + b"\xff" * 29, "delta",
                     data=self.block(b"\xff" * 60, (0, 1 << 30, 2)))                             # one long number
        self.decodes(b"abc", "delta", data=self.block(b"abc", (1, 2, 0), (0, 2, 1)))            # no rows

    def test_corrupt(self):
        for size in range(1, len(self.packed)):
            self.fails("delta", data=self.packed[:size], message=b"ends early")
        for name, table in {
            "type 0": (0, 0, 0), "type 1": (0, 1, 0), "row too long": (0, 1 << 31, 0),
            "skip": (5, 4, 0), "rows": (0, 4, 3), "rows after skip": (1, 4, 2), "overflow": (0, 1 << 16, 1 << 28),
        }.items():
            with self.subTest(name):
                self.fails("delta", data=self.block(b"abcd", table), message=b"delta: ")
        self.fails("delta", data=u32(4, 3) + bytes(20), message=b"delta: ")
        self.fails("delta", data=u32(1, 8) + bytes(25), message=b"delta: ")
        self.fails("delta", data=u32(1 << 31, 0), message=b"delta: ")


class Srep(Case):
    # The examples in the format description
    FORMAT3 = bytes.fromhex(
        "17183526 53524550 03010000 00000000" "08000000 08000000 20000000" + "00" * 16 +
        "02000000 07000000 00000000 04000000" "02000000 0e000000 00000000 02000000" "6162636465666768"
        "03000000 0c000000 10000000" + "00" * 16 + "06000000 01000000 00000000 03000000" "58595a" "0000000000000000")
    FORMAT1 = bytes.fromhex(
        "17183526 53524550 01010000 04000000" "0a000000 12000000 0c000000" + "00" * 16 +
        "09000000 01000000 01000000" "61626364656667686921")
    FORMAT2 = bytes.fromhex(
        "17183526 53524550 02000000 04000000" "0a000000 12000000 10000000" "e8cac483829e5b01122df76cbf6f4f41"
        "09000000 05000000 00000000 04000000" "61626364656667686921")

    def test_examples(self):
        for tail in (b"", b"anything"):
            self.decodes(b"abcdefghXcdefYZZZZef", "srep:m3f", data=self.FORMAT3 + tail)
        self.decodes(b"abcdefghXcdefYZZZZef", "srep:m3f", data=self.FORMAT3[:-8])
        self.decodes(b"abcdefghiefghiefg!", "srep:m3o", data=self.FORMAT1)
        self.decodes(b"abcdefghiefghiefg!", "srep:m5o", data=self.FORMAT2)
        self.assertIn(b"not verified", run("srep", data=self.FORMAT2).stderr)

    def test_truncated(self):
        for data, blocks in ((self.FORMAT3[:-8], (16, )), (self.FORMAT1, (16, )), (self.FORMAT2, (16, ))):
            for size in set(range(len(data))) - set(blocks):
                self.fails("srep", data=data[:size], message=b"ends early")
        self.fails("srep", data=self.FORMAT3[:-7], message=b"ends early")

    def test_seed_and_digest_sizes(self):
        header = u32(0x26351817, 0x50455253) + bytes.fromhex("0305 10 f8 00000000") + bytes(16)
        self.decodes(b"abc", "srep", data=header + u32(3, 3, 0) + bytes(8) + b"abc")

    def test_random_matches(self):
        rng = random.Random(3)
        with tempfile.TemporaryDirectory() as tmp:
            for version, base in ((1, 1), (1, 7), (1, 32), (2, 0), (2, 5), (3, 0), (3, 9)):
                # The last one is long enough for format 3 to use the file
                for sizes, max_length in (([rng.randint(1, 300) for _ in range(60)], 40), ([400000] * 9, 60000),
                                          ([3 << 20] * 10, 400000)):
                    with self.subTest(version=version, base=base, max_length=max_length):
                        expected, packed = srep_random(rng, version, base, sizes, max_length)
                        self.decodes(expected, "srep", "--mem", "1", "--tmp", tmp, data=packed)
                        self.decodes(expected, "srep", data=packed)
            self.assertEqual(list(pathlib.Path(tmp).iterdir()), [])

    def test_old_output_goes_to_disk(self):
        first = random.Random(4).randbytes(3 << 20)
        # One match from the file, one from the file on into memory and the current block
        packed = (srep_header(2) + srep_block(len(first), [], first) + srep_block(1000, [], first[:1000])
                  + srep_block(5000, [(0, len(first) + 1000 - 5, 2000), (0, 2500, 2500)], b"xyz" * 166 + b"xy"))
        expected = first + first[:1000]
        expected += first[5:2005]
        expected += expected[len(expected) - 2500:][:2500] + b"xyz" * 166 + b"xy"
        with tempfile.TemporaryDirectory() as tmp:
            self.decodes(expected, "srep", "--mem", "1", "--tmp", tmp, data=packed)
        self.fails("srep", "--mem", "1", data=packed, message=b"--tmp")
        self.fails("srep", "--mem", "1", "--tmp", "/nonexistent", data=packed, message=b"cannot create")

    def test_match_into_later_block(self):
        data = srep_header() + srep_block(10, [(2, 10, 4)], b"0123456789") + srep_block(8, [], b"abcd")
        self.decodes(b"0123456789" b"ab2345cd", "srep", data=data)

    def test_overlapping_match(self):
        self.decodes(b"ababababX", "srep", data=srep_header() + srep_block(9, [(0, 2, 6)], b"abX") + u32(0, 0, 0) + bytes(16))

    def test_pending_data_goes_to_disk(self):
        rng = random.Random(2)
        size, count = 1 << 20, 12
        blocks = [rng.randbytes(size) for _ in range(count)]
        # Second half repeats the first in reverse order, so the first data saved is needed last
        packed = b"".join(srep_block(size, [(0, (2 * (count - i) - 1) * size, size)], b) for i, b in enumerate(blocks))
        packed += srep_block(size, [], b"") * count
        expected = b"".join(blocks + blocks[::-1])
        with tempfile.TemporaryDirectory() as tmp:
            self.decodes(expected, "srep", "--mem", "1", "--tmp", tmp, data=srep_header() + packed)
        self.decodes(expected, "srep", data=srep_header() + packed)
        self.fails("srep", "--mem", "1", data=srep_header() + packed, message=b"--tmp")

    def test_corrupt(self):
        header = srep_header()
        for name, block in {
            "source outside the block": srep_block(10, [(8, 20, 4)], b"0123456789"),
            "too few literals": srep_block(10, [], b"0123456"),
            "too many literals": srep_block(3, [], b"0123456"),
            "zero distance": srep_block(8, [(0, 0, 4)], b"0123"),
            "overlapping copies": srep_block(8, [(0, 4, 4), (0, 5, 3)], b"0"),
            "missing copy": srep_block(4, [(0, 100, 4)], b"0123"),
            "huge block": u32(1 << 31, 1 << 31, 0) + bytes(16),
        }.items():
            with self.subTest(name):
                self.fails("srep", data=header + block, message=b"srep: ")
        for name, version, base, block in (
            ("before the start", 2, 0, srep_block(8, [(4, 5, 4)], b"0123")),
            ("zero distance", 2, 0, srep_block(8, [(4, 0, 4)], b"0123")),
            ("past the end", 2, 0, srep_block(8, [(4, 2, 5)], b"0123")),
            ("empty match", 2, 0, srep_block(4, [(4, 2, 0)], b"0123")),
            ("too many literals", 2, 0, srep_block(8, [(0, 2, 4)], b"01234")),
            ("no unit", 1, 0, b""),
            ("before the start", 1, 4, u32(4, 8, 12) + bytes(16) + u32(4, 2, 0) + b"0123"),
            ("zero distance", 1, 4, u32(4, 8, 12) + bytes(16) + u32(4, 0, 0) + b"0123"),
            ("empty match", 3, 0, srep_block(4, [(0, 2, 0)], b"0123")),
            ("size of the match list", 3, 0, u32(4, 4, 12) + bytes(16 + 12) + b"0123"),
            ("lands across two blocks", 3, 0, srep_block(4, [(0, 6, 4)], b"0123") + srep_block(4, [], b"01")
             + srep_block(4, [], b"01")),
        ):
            with self.subTest(name, version=version):
                self.fails("srep", data=srep_header(version, base) + block, message=b"srep: ")
        self.fails("srep", data=b"not srep" * 4)
        self.fails("srep", data=srep_header(version=4))


class FourByFour(Case):
    mixed = Fixtures.mixed
    tor = (DATA / "mixed.tor3").read_bytes()

    def test_order_and_memory_limit(self):
        blocks, expected = [], b""
        for i in range(60):
            stored = b"%d," % i * 1000
            blocks += [(len(self.mixed), self.tor), (STORED, stored)]
            expected += self.mixed + stored
        self.decodes(expected, "4x4:tor:16mb:c3", data=four_by_four(*blocks))
        self.decodes(expected, "4x4:b16mb:tor:3", "--mem", "1", "--threads", "3", data=four_by_four(*blocks))

    def test_empty(self):
        self.decodes(b"", "4x4:tor", data=b"")
        self.decodes(b"", "4x4:tor", data=four_by_four())

    def test_inner_command(self):
        blocks = [(3000, b"%d" % (i % 10) * 3000) for i in range(100)]
        self.decodes(b"".join(b for _, b in blocks), "4x4:b128mb:mpzz", "--inner", "cat", data=four_by_four(*blocks))
        inner = ["--inner", "sh", "-c", "echo progress 1 >&2; cat; echo broken >&2; exit 3"]
        self.fails("4x4:mpzz", *inner, data=four_by_four(*blocks), message=b"failed with code 3\n  broken")
        self.fails("4x4:mpzz", "--inner", "true", data=four_by_four(*blocks), message=b"less than")
        self.fails("4x4:mpzz", "--inner", "/nonexistent", data=four_by_four(*blocks), message=b"cannot run")

    def test_corrupt(self):
        size = len(self.mixed)
        self.fails("4x4:tor", data=four_by_four((size + 1, self.tor)), message=b"less than")
        self.fails("4x4:tor", data=four_by_four((size - 1, self.tor)), message=b"more than")
        self.fails("4x4:tor", data=four_by_four((size, self.tor))[:-1], message=b"ends early")
        self.fails("4x4:tor", data=four_by_four((size, self.tor)) + b"xx", message=b"ends early")
        self.fails("4x4:tor", data=u32(1), message=b"version")
        self.fails("4x4:mpzz", data=four_by_four((1, b"x")), message=b"no decoder")


class Precomp(Case):
    packed = (DATA / "gzipped.pcf").read_bytes()

    def setUp(self):
        if not pathlib.Path(CODECS).with_name("precomp").exists():
            self.skipTest("built without precomp")

    def test_decode(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.decodes((DATA / "gzipped").read_bytes(), "pref", "--tmp", tmp, data=self.packed)
            self.assertEqual(list(pathlib.Path(tmp).iterdir()), [])

    def test_errors(self):
        self.fails("pref", data=self.packed, message=b"--tmp")
        self.fails("pref", "--tmp", "/nonexistent", data=self.packed, message=b"cannot create")
        with tempfile.TemporaryDirectory() as tmp:
            self.fails("pref", "--tmp", tmp, data=b"not a pcf", message=b"no valid PCF header")
            self.assertEqual(list(pathlib.Path(tmp).iterdir()), [])


class CommandLine(Case):
    def test_usage(self):
        for args in ([], ["zip"], ["tor", "--mem"], ["tor", "--mem", "x"], ["tor", "--what", "1"]):
            with self.subTest(args):
                self.fails(*args, data=b"", message=b"usage: ")


if __name__ == "__main__":
    CODECS = sys.argv.pop(1)
    unittest.main()
