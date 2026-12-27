import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parents[1]))
import repack_user
import steam

KEYS = ["appinfo", "common", "name", "type", "config", "installdir"]


def packageinfo(packages):
    out = struct.pack("<II", steam.PACKAGEINFO_MAGIC, 1)
    for pid, apps in packages.items():
        kv = b"\0%d\0" % pid + b"\x02packageid\0" + struct.pack("<i", pid) + b"\0appids\0"
        for i, app in enumerate(apps):
            kv += b"\x02%d\0" % i + struct.pack("<i", app)
        out += struct.pack("<I", pid) + bytes(32) + kv + b"\x08\x08\x08"
    return out + b"\xff" * 4


def appinfo(apps):
    def key(kind, name):
        return bytes([kind]) + struct.pack("<I", KEYS.index(name))

    def text(name, value):
        return key(1, name) + value.encode() + b"\0"

    body = b""
    for appid, name, kind, folder in apps:
        kv = (key(0, "appinfo") + key(0, "common") + text("name", name) + text("type", kind)
              + b"\x08" + key(0, "config") + text("installdir", folder) + b"\x08\x08\x08")
        body += struct.pack("<II", appid, 60 + len(kv)) + bytes(60) + kv
    body += bytes(4)
    table = struct.pack("<I", len(KEYS)) + b"".join(k.encode() + b"\0" for k in KEYS)
    return struct.pack("<IIq", steam.APPINFO_MAGIC, 1, 16 + len(body)) + body + table


class Tests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / "appcache").mkdir()
        (self.root / "appcache/packageinfo.vdf").write_bytes(packageinfo({7: [10, 11], 8: [20]}))
        (self.root / "appcache/appinfo.vdf").write_bytes(appinfo([
            (10, "Zeta", "Game", "Zeta Dir"), (11, "Runtime", "Tool", "Runtime"),
            (20, "Alpha", "game", "Alpha"), (99, "Not Owned", "Game", "Nope")]))

    def test_only_owned_games_are_listed(self):
        self.assertEqual([g.name for g in steam.owned_games(self.root)], ["Alpha", "Zeta"])

    def test_unowned_games_are_refused(self):
        self.assertEqual(repack_user.owned_game(self.root, 10).installdir, "Zeta Dir")
        for appid in (99, 11, 12345):
            with self.assertRaises(repack_user.RepackError):
                repack_user.owned_game(self.root, appid)

    def test_missing_or_damaged_cache(self):
        path = self.root / "appcache/packageinfo.vdf"
        for data in (path.read_bytes()[:50], b"", b"junkjunkjunk"):
            path.write_bytes(data)
            with self.assertRaises(steam.SteamError):
                steam.owned_games(self.root)
        path.unlink()
        with self.assertRaises(steam.SteamError):
            steam.owned_games(self.root)

    def test_find_root(self):
        home = self.root / "home"
        with self.assertRaises(steam.SteamError):
            steam.find_root(home)

        def install(folder, mtime):
            cache = folder / steam.PACKAGEINFO
            cache.parent.mkdir(parents=True)
            cache.touch()
            os.utime(cache, (mtime, mtime))

        (home / ".local/share/Steam").mkdir(parents=True)  # a leftover without data is skipped
        flatpak = home / ".var/app/com.valvesoftware.Steam/.local/share/Steam"
        install(flatpak, 100)
        self.assertEqual(steam.find_root(home), flatpak.resolve())
        custom = self.root / "disk/Steam"                  # reached through Steam's own link
        install(custom, 200)
        (home / ".steam").mkdir()
        (home / ".steam/steam").symlink_to(custom)
        self.assertEqual(steam.find_root(home), custom.resolve())

    def test_library_choice(self):
        other = self.root / "other"
        for folder in (self.root, other):
            (folder / "steamapps").mkdir(parents=True, exist_ok=True)
        (self.root / "steamapps/libraryfolders.vdf").write_text(
            "".join(f'"path"\t\t"{p}"\n' for p in (self.root, other, self.root / "unplugged")))
        self.assertEqual(steam.libraries(self.root), [self.root / "steamapps", other / "steamapps"])
        self.assertEqual(repack_user.pick_library(self.root, other), other / "steamapps")
        with self.assertRaises(repack_user.RepackError):
            repack_user.pick_library(self.root, self.root / "unplugged")
        # a copy in one library blocks the others
        game = steam.Game(1, "Game", "Game")
        (other / "steamapps/common/Game").mkdir(parents=True)
        (other / "steamapps/common/Game/file").touch()
        with self.assertRaises(repack_user.RepackError):
            repack_user.available_target(self.root, self.root / "steamapps", game)

    def test_match_prefers_the_longest_title(self):
        games = [steam.Game(1, "Portal", "a"), steam.Game(2, "Portal 2", "b")]
        self.assertEqual(steam.match_game(games, "Portal 2 [Repack]").appid, 2)
        self.assertEqual(steam.match_game(games, "Portal - Deluxe").appid, 1)
        self.assertIsNone(steam.match_game(games, "Portals"))


if __name__ == "__main__":
    unittest.main()
