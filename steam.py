"""Read Steam's local caches: which games the account owns, their names and artwork."""
import re
import struct
from dataclasses import dataclass
from pathlib import Path

# Where Steam keeps its data, relative to the home folder. Steam points the ~/.steam links
# at wherever it is installed.
STEAM_ROOTS = (
    ".steam/steam",
    ".steam/root",
    ".local/share/Steam",
    ".steam/debian-installation",
    ".var/app/com.valvesoftware.Steam/.local/share/Steam",  # Flatpak
    ".var/app/com.valvesoftware.Steam/data/Steam",
    "snap/steam/common/.local/share/Steam",
)
PACKAGEINFO = "appcache/packageinfo.vdf"
PACKAGEINFO_MAGIC = 0x06565528
APPINFO_MAGIC = 0x07564429
KV_MAP, KV_STRING, KV_INT32, KV_UINT64, KV_END = 0, 1, 2, 7, 8


class SteamError(Exception):
    pass


@dataclass
class Game:
    appid: int
    name: str
    installdir: str


def _cstring(buf, pos):
    end = buf.index(b"\0", pos)
    return buf[pos:end].decode("utf-8", "replace"), end + 1


def _parse_kv(buf, pos, keys=None):
    """Parse one binary KeyValues map; return (dict, next position).

    With `keys`, key names are indexes into that string table.
    """
    out = {}
    while (kind := buf[pos]) != KV_END:
        if keys is None:
            key, pos = _cstring(buf, pos + 1)
        else:
            key, pos = keys[struct.unpack_from("<I", buf, pos + 1)[0]], pos + 5
        if kind == KV_MAP:
            out[key], pos = _parse_kv(buf, pos, keys)
        elif kind == KV_STRING:
            out[key], pos = _cstring(buf, pos)
        elif kind == KV_INT32:
            out[key], pos = struct.unpack_from("<i", buf, pos)[0], pos + 4
        elif kind == KV_UINT64:
            out[key], pos = struct.unpack_from("<Q", buf, pos)[0], pos + 8
        else:
            raise ValueError(f"unknown KeyValues type {kind}")
    return out, pos + 1


def _load(path, parse):
    try:
        return parse(path.read_bytes())
    except (OSError, ValueError, IndexError, struct.error) as e:
        raise SteamError(f"cannot read Steam's data ({path}): {e}") from e


def parse_packageinfo(buf):
    """App IDs covered by the account's licences."""
    magic, _universe = struct.unpack_from("<II", buf)
    if magic != PACKAGEINFO_MAGIC:
        raise ValueError(f"unsupported packageinfo version {magic:#x}")
    apps, pos = set(), 8
    while (package_id := struct.unpack_from("<I", buf, pos)[0]) != 0xFFFFFFFF:
        # Header: package id, sha1 (20), change number (4), access token (8)
        kv, pos = _parse_kv(buf, pos + 36)
        apps.update(kv.get(str(package_id), {}).get("appids", {}).values())
    return apps


def parse_appinfo(buf):
    """Yield a Game for every game in Steam's app cache."""
    magic, _universe, table = struct.unpack_from("<IIq", buf)
    if magic != APPINFO_MAGIC:
        raise ValueError(f"unsupported appinfo version {magic:#x}")
    keys, pos = [], table + 4
    for _ in range(struct.unpack_from("<I", buf, table)[0]):
        key, pos = _cstring(buf, pos)
        keys.append(key)
    games, pos = [], 16
    while appid := struct.unpack_from("<I", buf, pos)[0]:
        size = struct.unpack_from("<I", buf, pos + 4)[0]
        # 60 bytes of state, timestamps, token and hashes precede the data
        kv, _ = _parse_kv(buf, pos + 8 + 60, keys)
        pos += 8 + size
        info = kv.get("appinfo", kv)
        common, config = info.get("common", {}), info.get("config", {})
        if str(common.get("type", "")).lower() == "game" and config.get("installdir"):
            games.append(Game(appid, str(common.get("name", appid)), str(config["installdir"])))
    return games


def find_root(home=None):
    """Steam's data folder; the most recently used one if there are several."""
    home = home or Path.home()
    found = [home / r for r in STEAM_ROOTS if (home / r / PACKAGEINFO).is_file()]
    if not found:
        raise SteamError("Steam's data was not found. Start Steam and log in once, or give its "
                         "folder with --steam-root")
    return max(found, key=lambda r: (r / PACKAGEINFO).stat().st_mtime).resolve()


def owned_apps(root):
    return _load(root / PACKAGEINFO, parse_packageinfo)


def owned_games(root):
    """Games in the library, by name."""
    owned = owned_apps(root)
    games = _load(root / "appcache/appinfo.vdf", parse_appinfo)
    return sorted((g for g in games if g.appid in owned), key=lambda g: g.name.lower())


def libraries(root):
    """The steamapps folders of every Steam library that is reachable now."""
    listing = root / "steamapps/libraryfolders.vdf"
    text = listing.read_text("utf-8", "replace") if listing.is_file() else ""
    paths = [m[1].replace("\\\\", "\\") for m in re.finditer(r'"path"\s+"([^"]+)"', text)]
    folders = [Path(p) / "steamapps" for p in paths] or [root / "steamapps"]
    return [f for f in folders if f.is_dir()]


def artwork(root, appid, name):
    """Path of a cached library image such as 'library_hero.jpg', or None."""
    return next((root / "appcache/librarycache" / str(appid)).glob(f"**/{name}"), None)


def _words(text):
    return re.findall(r"[a-z0-9]+", text.lower())


def match_game(games, folder_name):
    """The game whose full title starts the folder name; the longest title wins."""
    folder = _words(folder_name)
    hits = [g for g in games if _words(g.name) and folder[:len(_words(g.name))] == _words(g.name)]
    return max(hits, key=lambda g: len(_words(g.name)), default=None)
