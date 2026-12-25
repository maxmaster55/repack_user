# rebuild

Turns the files unpacked from a repack into the finished game folder, without Windows programs.

    python3 rebuild.py STAGING --tools BIN_DIR [--unpack COMMAND] [--setup setup.exe] [--jobs N]

`STAGING` holds everything unpacked from `fg-*.bin` and is changed in place. `BIN_DIR` holds
`repack-rebuild` (built here) and `xdelta3`; both may be on `PATH` instead. An interrupted run
can be repeated.

Exit codes: 0 done, 1 failed or files differ, 3 `inner.fgpack` is ready and must be unpacked into
`STAGING` before running this again. With `--unpack`, `COMMAND ARCHIVE FOLDER` is run for that.

## Steps

The order comes from the compiled script in `setup.exe` and the `.bat` files in `fg-06.bin`.

| Installer | Here |
| --- | --- |
| `x2.exe F F.x2` | set the final size and overwrite bytes (`apply_x2`) |
| `fsb.exe N.fgpack N.fgpack.fsb` | Ogg Vorbis to FSB5 (`repack-rebuild ogg2fsb`) |
| `x6.exe 01.fgpack N.fgpack len` | append; not needed, the patch step reads the pieces as one file |
| `x5.exe -s-1g inner.fgpack inner.fgpack.x5 ...` | HDiffPatch 2.5.3 (`repack-rebuild hdiff`) |
| unpack `inner.fgpack` (FreeArc), delete it | `--unpack` |
| `work/work/build01.bat` in `temp/` | LZMA SDK 19.00 and xdelta3, 49 bundles in parallel |
| `mover/mover.bat` | move the bundles into place, delete `temp/` |

`batch.py` interprets the batch files. It knows only these operations, keeps every path inside
`STAGING` and never starts a program from the repack.

`.exe` and `.dll` files are deleted at the end because Steam supplies its own; `--keep-binaries`
keeps them. `--setup` compares the result with the MD5 list stored in the installer.

## Build

    cmake -B build && cmake --build build && ctest --test-dir build

Needs libogg, zlib and, for tests, `xdelta3`. CMake downloads LZMA SDK 19.00 and HDiffPatch 2.5.3
by hash; `CMakeLists.txt` says how to build offline. Keep that LZMA version: the bundle patches
only fit data from the same encoder, and liblzma's output differs.
