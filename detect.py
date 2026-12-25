"""Identify repack data files by content, never by name."""
import re
from dataclasses import dataclass, field

import freearc

# (offset, magic, description) for files that are not FreeArc archives
MAGICS = [
    (0, b"7z\xbc\xaf\x27\x1c", "7-Zip archive"),
    (0, b"Rar!\x1a\x07", "RAR archive"),
    (0, b"PK\x03\x04", "ZIP archive"),
    (0, b"\xfd7zXZ\0", "xz stream"),
    (0, b"\x28\xb5\x2f\xfd", "zstd stream"),
    (0, b"idska32\x1a", "Inno Setup data slice"),
    (0, b"zlb\x1a", "Inno Setup data"),
    (0, b"SREP", "SREP stream"),
    (0, b"UnityFS\0", "Unity asset bundle"),
    (0, b"Dummy file", "placeholder (no data)"),
    (0, b"MZ", "Windows program"),
]

# Codec name -> decoder. Names as defined in the installers' arc.ini.
DECODERS = {
    "storing": "none needed", "lzma": "LZMA", "4x4": "FreeArc 4x4", "tor": "Tornado",
    "delta": "FreeArc delta", "dispack070": "FreeArc dispack", "srep": "SREP",
    "rzs": "Razor", "rzw": "Razor", "rzwb": "Razor", "magic2": "lolz", "magic2l": "lolz",
    "pref": "precomp", "precomp": "precomp", "mpz": "mpz (MP3)", "mpzz": "OGGRE (Ogg)",
    "xt3u": "xtool (LZ4)",
}


@dataclass
class Detected:
    path: object
    kind: str
    blocks: list = field(default_factory=list)

    @property
    def is_data(self):
        return self.kind not in ("Windows program", "placeholder (no data)")

    @property
    def optional(self):
        """Extras the installer offers separately; only their name tells."""
        return re.search(r"optional|selective", self.path.name, re.I) is not None

    @property
    def unpacked(self):
        return sum(block.size for block in self.blocks)

    @property
    def decoders(self):
        names = [DECODERS.get(codec, codec) for codec in self.codecs]
        return [n for n in dict.fromkeys(names) if n != "none needed"]

    @property
    def codecs(self):
        """Codec names used, without parameters, including those nested in 4x4."""
        names = []
        for block in self.blocks:
            for codec in block.codecs:
                name, *params = codec.split(":")
                names.append(name)
                if name == "4x4":
                    names += [p for p in params if p in DECODERS]
        return list(dict.fromkeys(names))


def detect(path):
    with open(path, "rb") as fh:
        head = fh.read(64)
    if head.startswith(freearc.SIGNATURE):
        try:
            return Detected(path, "FreeArc archive", freearc.read_blocks(path))
        except freearc.FormatError as e:
            return Detected(path, f"FreeArc archive, unreadable: {e}")
    for offset, magic, kind in MAGICS:
        if head[offset:].startswith(magic):
            return Detected(path, kind)
    return Detected(path, "unknown")


def scan(folder):
    """Detect every top-level data file in a repack folder."""
    return [detect(p) for p in sorted(folder.iterdir())
            if p.is_file() and p.suffix.lower() not in (".bat", ".txt", ".md5", ".nfo", ".url")]


def report(found):
    for item in found:
        print(f"{item.path.name}: {item.kind}")
        for block in item.blocks:
            if block.packed:
                files = sum(not is_dir for *_, is_dir in block.files)
                print(f"    {files} files, {block.packed / 1e6:,.1f} -> {block.size / 1e6:,.1f} MB"
                      f"  [{' + '.join(block.codecs)}]")
    names = dict.fromkeys(n for item in found for n in item.codecs)
    print("\nDecoders needed:")
    for name in names:
        print(f"    {name:<12}{DECODERS.get(name, 'UNKNOWN CODEC')}")
