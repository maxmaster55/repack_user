"""Read the MD5 list of the finished game files out of an Inno Setup 5.5 (unicode) setup.exe."""
import hashlib
import lzma
import re
import struct

LOADER_TABLE = b"rDlPtS\xcd\xe6\xd7\x7b\x0b\x2a"
HEADER_ID_SIZE = 64
FILE_LOCATION = struct.Struct("<IIIQQQ20sQIIH")   # slices, chunk offset, offset in chunk, sizes, SHA-1
CHUNK_MAGIC = b"zlb\x1a"
MAX_LIST = 64 << 20
LINE = re.compile(rb"([0-9a-f]{32}) \*(?:\.\.\\)?([^\r\n]+)")


class SetupError(Exception):
    pass


def _lzma1(data):
    props, dict_size = data[0], struct.unpack_from("<I", data, 1)[0]
    spec = {"id": lzma.FILTER_LZMA1, "dict_size": dict_size,
            "lc": props % 9, "lp": props // 9 % 5, "pb": props // 45}
    return lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[spec]).decompress(data[5:])


def _lzma2(data):
    bits = data[0]
    dict_size = min((2 | bits & 1) << (bits // 2 + 11), 1 << 30)
    spec = {"id": lzma.FILTER_LZMA2, "dict_size": dict_size}
    return lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[spec]).decompress(data[1:])


def _header_block(data, pos):
    """One header stream: CRC, stored size, compressed flag, then 4 KiB pieces with a CRC each."""
    size, compressed = struct.unpack_from("<IB", data, pos + 4)
    pos, end = pos + 9, pos + 9 + size
    out = b""
    while pos < end:
        out += data[pos + 4:min(pos + 4 + 4096, end)]
        pos += 4 + 4096
    return (_lzma1(out) if compressed else out), end


def _restore_calls(data):
    """Undo Inno Setup's rewriting of x86 call/jump targets, done in 64 KiB pieces."""
    out = bytearray(data)
    for start in range(0, len(out), 0x10000):
        end = min(start + 0x10000, len(out))
        i = start
        while i < end - 4:
            i += 1
            if out[i - 1] not in (0xE8, 0xE9):
                continue
            if out[i + 3] in (0x00, 0xFF):
                target = int.from_bytes(out[i:i + 3], "little") - (i + 4) & 0xFFFFFF
                out[i:i + 3] = target.to_bytes(3, "little")
                if target & 0x800000:
                    out[i + 3] ^= 0xFF
            i += 4
    return bytes(out)


def stored_files(setup, limit=MAX_LIST):
    """Yield the content of each file inside setup.exe, checked against its stored SHA-1."""
    data = setup.read_bytes()
    table = data.find(LOADER_TABLE)
    if table < 0:
        raise SetupError(f"{setup}: not an Inno Setup installer")
    header_at, data_at = struct.unpack_from("<II", data, table + 32)
    try:
        _, pos = _header_block(data, header_at + HEADER_ID_SIZE)
        locations, _ = _header_block(data, pos)
        chunks = {}
        for _, _, chunk, offset, size, packed, sha1, *_ in FILE_LOCATION.iter_unpack(locations):
            if size > limit:
                continue
            if chunk not in chunks:
                at = data_at + chunk
                if data[at:at + 4] != CHUNK_MAGIC:
                    raise SetupError(f"{setup}: unsupported data chunk")
                chunks[chunk] = _lzma2(data[at + 4:at + 4 + packed])
            content = chunks[chunk][offset:offset + size]
            if hashlib.sha1(content).digest() != sha1:
                content = _restore_calls(content)
            if hashlib.sha1(content).digest() == sha1:
                yield content
    except (lzma.LZMAError, struct.error, IndexError) as e:
        raise SetupError(f"{setup}: unsupported Inno Setup version: {e}") from e


def md5_list(setup):
    """Return {path with forward slashes: MD5} from every checksum list stored in setup.exe."""
    found = {}
    for content in stored_files(setup):
        if LINE.match(content):
            for digest, name in LINE.findall(content):
                found[name.decode("utf-8", "replace").replace("\\", "/")] = digest.decode()
    return found
