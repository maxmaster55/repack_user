"""Read the directory of a FreeArc archive (the container behind most repack .bin files)."""
import lzma
from dataclasses import dataclass, field

SIGNATURE = b"ArC\1"
TAIL = 4096                       # the footer descriptor is always within this
BLOCK_HEADER, BLOCK_DIR, BLOCK_FOOTER = 1, 3, 4
MAX_METADATA = 256 << 20


class FormatError(Exception):
    pass


@dataclass
class Block:
    """One solid block: `codecs` is the chain in packing order."""
    codecs: list
    offset: int
    packed: int
    files: list                   # (path, size, is_dir)
    crcs: list = field(default_factory=list)  # one per file; see native/fgcrc

    @property
    def size(self):
        return sum(size for _, size, _ in self.files)


class _Reader:
    def __init__(self, data, pos=0):
        self.data, self.pos = data, pos

    def raw(self, n):
        chunk = self.data[self.pos:self.pos + n]
        if len(chunk) != n:
            raise FormatError("metadata ends early")
        self.pos += n
        return chunk

    def number(self):
        """Variable-length integer: low 1-bits of the first byte count extra bytes."""
        first = self.raw(1)[0]
        extra = 0
        while extra < 8 and first >> extra & 1:
            extra += 1
        if extra == 8:
            return int.from_bytes(self.raw(8), "little")
        return int.from_bytes(bytes([first]) + self.raw(extra), "little") >> (extra + 1)

    def string(self):
        end = self.data.find(b"\0", self.pos)
        if end < 0:
            raise FormatError("unterminated string")
        text = self.data[self.pos:end].decode("utf-8", "replace")
        self.pos = end + 1
        return text

    def many(self, read, count):
        if count > len(self.data):
            raise FormatError("impossible item count")
        return [read() for _ in range(count)]


def _unpack_metadata(codec, data, size):
    if codec == "storing":
        return data
    if codec.split(":")[0] != "lzma" or size > MAX_METADATA:
        raise FormatError(f"cannot read metadata packed with {codec!r}")
    lzma1 = {"id": lzma.FILTER_LZMA1, "dict_size": max(size, 4096), "lc": 3, "lp": 0, "pb": 2}
    try:
        out = lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[lzma1]).decompress(data, size)
    except lzma.LZMAError as e:
        raise FormatError(f"corrupt metadata: {e}") from e
    if len(out) != size:
        raise FormatError("corrupt metadata: wrong length")
    return out


def _read_at(fh, offset, size):
    if offset < 0 or size > MAX_METADATA:
        raise FormatError("block position outside the file")
    fh.seek(offset)
    data = fh.read(size)
    if len(data) != size:
        raise FormatError("file is truncated")
    return data


def read_blocks(path):
    """Return the archive's data blocks."""
    with open(path, "rb") as fh:
        length = fh.seek(0, 2)
        fh.seek(max(0, length - TAIL))
        tail = fh.read()
        at = tail.rfind(SIGNATURE)
        if at < 0:
            raise FormatError("no FreeArc footer (incomplete download?)")
        r = _Reader(tail, at + len(SIGNATURE))
        kind, codec, size, packed = r.number(), r.string(), r.number(), r.number()
        if kind != BLOCK_FOOTER:
            raise FormatError("last block is not a footer")
        r.raw(8)  # CRCs of the footer and its descriptor; missing if the file is cut short
        footer_at = length - len(tail) + at - packed
        footer = _Reader(_unpack_metadata(codec, _read_at(fh, footer_at, packed), size))
        blocks = []
        for _ in range(footer.number()):
            kind, codec = footer.number(), footer.string()
            back, size, packed = footer.number(), footer.number(), footer.number()
            footer.raw(4)  # CRC
            if kind == BLOCK_DIR:
                at = footer_at - back
                blocks += _read_dir(_unpack_metadata(codec, _read_at(fh, at, packed), size), at)
        return blocks


def _read_dir(data, dir_at):
    r = _Reader(data)
    n = r.number()
    counts, codecs = r.many(r.number, n), r.many(r.string, n)
    backs, packed = r.many(r.number, n), r.many(r.number, n)
    folders = r.many(r.string, r.number())
    total = sum(counts)
    names, folder_ids = r.many(r.string, total), r.many(r.number, total)
    sizes = r.many(r.number, total)
    r.raw(4 * total)  # timestamps
    is_dir = r.raw(total)
    crcs = [int.from_bytes(r.raw(4), "little") for _ in range(total)]
    if any(i >= len(folders) for i in folder_ids):
        raise FormatError("bad folder index")
    files = [("/".join(p for p in (folders[f], name) if p), size, bool(d))
             for name, f, size, d in zip(names, folder_ids, sizes, is_dir)]
    blocks = []
    for count, codec, back, size in zip(counts, codecs, backs, packed):
        blocks.append(Block(codec.split("+"), dir_at - back, size, files[:count], crcs[:count]))
        files, crcs = files[count:], crcs[count:]
    return blocks
