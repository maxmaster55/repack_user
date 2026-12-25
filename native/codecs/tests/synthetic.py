"""Reproducible test data. Changing it invalidates the packed fixtures in data/ (see make_fixtures.py)."""
import random


def _words(rng, size):
    vocabulary = [bytes(rng.choices(b"etaoinshrdlucmfw", k=rng.randint(2, 9))) for _ in range(400)]
    out = bytearray()
    while len(out) < size:
        out += rng.choice(vocabulary) + b" "
    return bytes(out[:size])


def _table(rng, row, rows):
    """Records of `row` bytes: a slowly growing little-endian number, then constant bytes."""
    value, step, out = rng.randrange(1 << 12), rng.randint(3, 90), bytearray()
    number = min(row, 4)
    rest = bytes(rng.randbytes(row - number))
    for _ in range(rows):
        value += rng.randint(1, step)
        out += (value % (1 << 8 * number)).to_bytes(number, "little") + rest
    return bytes(out)


def _x86(rng, size, functions=40):
    """Plausible 32-bit x86 code: calls to a few functions, jumps, memory operands, returns."""
    targets = [rng.randrange(0, 1 << 22) for _ in range(functions)]
    out = bytearray()
    while len(out) < size:
        kind = rng.randrange(10)
        if kind < 3:
            out += b"\xe8" + ((rng.choice(targets) - len(out) - 5) % (1 << 32)).to_bytes(4, "little")
        elif kind == 3:
            out += rng.choice([b"\x74", b"\x75", b"\xeb"]) + rng.randbytes(1)
        elif kind == 4:
            out += b"\x0f\x84" + rng.randrange(1 << 12).to_bytes(4, "little")
        elif kind == 5:
            out += b"\x8b\x44\x24" + bytes([rng.randrange(0, 64, 4)])
        elif kind == 6:
            out += b"\x8b\x45" + bytes([rng.randrange(256)]) + b"\x66\xb8" + rng.randbytes(2)
        elif kind == 7:
            out += b"\xa1" + (0x400000 + rng.randrange(1 << 12) * 4).to_bytes(4, "little")
        elif kind == 8:
            out += b"\xf7\xc1" + rng.randbytes(4) + b"\xf7\xd8" + b"\xf1"
        else:
            out += b"\xc3" + b"\xcc" * rng.randrange(6)
    return bytes(out[:size])


def mixed(seed, scale=1):
    """Text, tables of several record lengths, code, noise and distant repeats."""
    rng = random.Random(seed)
    parts = [_words(rng, 9000 * scale)]
    for row in (1, 2, 3, 4, 8, 12, 17, 24):
        parts += [_table(rng, row, 300 * scale), _words(rng, rng.randrange(400))]
    parts += [_x86(rng, 40000 * scale), rng.randbytes(700), bytes(5000 * scale)]
    first = b"".join(parts)
    cut = len(first) // 3
    return first + first[cut:2 * cut] + _words(rng, 300) + first[:cut]


def large(seed):
    """Over 8 MB, so that the output window wraps, with a table lying across that point; packs well."""
    rng = random.Random(seed)
    text, table = _words(rng, 3000), _table(rng, 4, 60000)
    out = bytearray()
    while len(out) < (8 << 20) - 100000:
        at = rng.randrange(len(text) - 500)
        out += text[at:at + 500] * 40
    return bytes(out) + table + bytes(out[1 << 20:2 << 20])
