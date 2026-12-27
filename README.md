<h1 align="center">repack_user</h1>

<p align="center">
  <b>Turn a game repack you already have into a Steam install, on Linux, without Wine.</b><br>
  For people with slow internet who own the game: Steam downloads only what's missing or different.
</p>

<p align="center">
  <img alt="Platform: Linux x86-64" src="https://img.shields.io/badge/platform-Linux%20x86--64-e8a15b">
  <img alt="Wine: not needed" src="https://img.shields.io/badge/Wine-not%20needed-7fb88f">
  <img alt="Built with Nix" src="https://img.shields.io/badge/built%20with-Nix-7ebae4">
  <a href="LICENSE"><img alt="Licence: GPL-2.0" src="https://img.shields.io/badge/licence-GPL--2.0-8a8f9c"></a>
</p>

<p align="center">
  <img src="docs/choose.png" width="49%" alt="The first page: the game found in the Steam library, the detected archives and an Unpack button">
  <img src="docs/unpack.png" width="49%" alt="The second page: progress of each archive, with 62% done">
</p>

<p align="center"><sub>Shown with a made-up game from <a href="docs/demo_backend.py"><code>docs/demo_backend.py</code></a>.</sub></p>

## What it does

1. **Detects the data files** by their content, not their names.
2. **Unpacks them** with native decoders and checks every file's CRC.
3. **Rebuilds the game files** the way the installer's scripts would, and compares them with the MD5
   list inside `setup.exe`.
4. **Puts them in your Steam library**, or in a plain folder. In a library you click Install, and
   Steam verifies the files and downloads the rest.

It never runs `setup.exe`, never contacts the internet, and leaves out every `.exe` and `.dll`, so
Steam always supplies the programs. **It contains no games, cracks or DRM workarounds.**

## Install

You need Linux on x86-64 and [Nix](https://nixos.org/download/) with flakes enabled.

```sh
nix run "github:maxmaster55/repack_user#gui"        # try the window
nix profile install github:maxmaster55/repack_user  # install the command and the window
```

## Use

```sh
repack_user-gui                                     # the window
repack_user "<folder with setup.exe>" --appid 12345 # the same in a terminal
repack_user "<folder>" --detect                     # only show what is inside
```

> [!NOTE]
> The first install compiles the decoders, so it takes a few minutes.

The app ID is the number in the game's Steam store address. Files go to the Steam library with the
most free space; `--library <folder>` picks another. Then click **Install** in Steam and choose that
same library.

Steam is optional. Leave out `--appid`, or choose **Plain folder** in the window, to unpack into
`<repack> (unpacked)` beside the repack. That folder has no `.exe` or `.dll` files.

Steam's data folder is found automatically, including Flatpak and Snap installs. If yours is
somewhere else, use `--steam-root <folder>` in the terminal.

Unpacking needs free space of about twice the game's size.

## Supported formats

| Format | Decoder |
| --- | --- |
| FreeArc archives, 4x4, Tornado, Delta, DisPack | native |
| SREP | native |
| xtool, for Unity bundles with LZ4-HC | native, LZ4 1.8.3 |
| Precomp | native, [precomp-cpp](https://github.com/schnaader/precomp-cpp) |
| HDiffPatch, xdelta3, LZMA patches | native |
| Razor (`rz`), lolz, OGGRE, mpz | the decoder inside your own `setup.exe` |

The last four exist only as Windows code. `repack_user` takes them from your `setup.exe`, accepts
only versions it knows by checksum, and runs them with its own small loader in a
[bubblewrap](https://github.com/containers/bubblewrap) sandbox with no network and no access to your
home folder. They are not included here and keep their own terms; Razor's allow only
non-commercial use.

## Status

Young. It has been used on **one** real repack: all 2,185 files matched their MD5s, and Steam reused
8.4 of 9.3 GB. That was done step by step; a full run from the window is still untested. Other repacks may use
formats it doesn't know. It then stops and names them, so please
[open an issue](https://github.com/maxmaster55/repack_user/issues) with the output of `--detect`.

- A repack made from another store's version may differ from Steam's, so Steam may download more.
- Steam doesn't delete files it doesn't know, so extras from a repack can stay in the folder.

## Development

| Path | Contents |
| --- | --- |
| `repack_user.py` | command line and the order of the steps |
| `detect.py`, `freearc.py` | file detection, archive directory |
| `decoders.py`, `pipeline.py` | picks the program for each codec, runs a chain and checks CRCs |
| `steam.py` | libraries, game names, artwork, all from Steam's local files |
| `gui/` | Qt Quick window; reads JSON lines from `repack_user` |
| `native/` | decoders, loaders and the rebuild step, each with its own README |

```sh
python3 -B -m unittest discover tests   # the parts in native/ have their own tests
nix build "path:$(pwd -P)"
```

## Licence

[GPL-2.0](LICENSE), because the Tornado and DisPack decoders come from FreeArc. SREP and Delta were written from a
[description of the formats](native/codecs/FORMATS.md), not from the original code. Sources and terms of
everything else are in [`native/codecs/THIRD_PARTY.md`](native/codecs/THIRD_PARTY.md).

Not affiliated with Valve, Steam or any repacker. Use it only for games you own.
