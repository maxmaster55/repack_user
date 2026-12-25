# codecs

Decoders for the open-source codecs in FreeArc-based repacks, as one filter program.

    codecs CODEC_SPEC [--tmp DIR] [--mem MB] [--threads N] [--inner CMD ARG...] <packed >unpacked

`CODEC_SPEC` is one codec exactly as the archive names it. Archives list codecs in packing order,
so a block is unpacked from the last one to the first:

    # delta + dispack070 + srep:m3zf, after another program has undone the final rzwb
    codecs delta <block | codecs dispack070 | codecs srep:m3zf >files

| Codec | Memory | Notes |
| --- | --- | --- |
| `delta`, `dispack070` | a few blocks (8 MB each by default) | |
| `tor` | the window given in the data, up to 1 GB | parameters in the spec are not needed |
| `srep` | up to `--mem`, plus one block | Formats 1-3. Data beyond that goes to `--tmp`, which is only needed then. Format 3 (`f` in the spec) keeps what is waiting to be copied, up to 3 blocks more than `--mem`. Formats 1 and 2 keep the whole output |
| `4x4:...:CODEC` | `--mem`, see below | `CODEC` is any codec here, or anything else with `--inner` |
| `pref` | one or two streams | Needs `--tmp`, with room for the packed and unpacked data. Runs `precomp` from the folder of `codecs` |
| `xt3u` | about 250 MB | xtool data with LZ4-HC blocks (Unity bundles), restored by packing with LZ4 1.8.3. Other xtool codecs, nesting, patches and deduplication are refused |

Options:

- `--tmp DIR`: folder for temporary files. They are deleted at the end; if the program is killed,
  only `pref` can leave a `codecs-*` folder behind.
- `--mem MB`: 1024 by default. For `4x4` it limits the packed and unpacked blocks held at once; one
  block is always allowed. It does not count what the inner decoders use themselves (`tor`: at
  least 8 MB per thread; `--inner` commands: whatever they need), so limit those with `--threads`.
- `--threads N`: blocks of `4x4` or `xt3u` handled at once; all CPUs by default.
- `--inner CMD ARG...`: takes the rest of the line. `4x4` runs it once per packed block, with the
  block on stdin and the result on stdout. It must write exactly the block's unpacked size and exit
  with 0. Its `progress` lines are dropped; the end of its other messages is shown if it fails.

stderr gets `progress BYTES_WRITTEN` every second and at the end. Exit codes: 0 done, 1 bad data or
another failure, 2 wrong usage.

**Exit code 0 does not prove that the data is right.** These formats have no checksums in the
repacks seen so far (SREP can have them; they are not verified, with a warning), and `precomp` does
not even notice a truncated file. Compare the size and CRC of every file with the archive's
directory.

## Build

    cmake -B build && cmake --build build && ctest --test-dir build

Needs GCC or Clang with C++23, and Python 3 for the tests. CMake downloads precomp (1.4 MB, checked
by hash); `-DPRECOMP=OFF` leaves out `pref`, and `CMakeLists.txt` says how to build offline.
`-DSANITIZE=ON` adds the address and undefined behaviour sanitizers.

The tests unpack synthetic data (`tests/synthetic.py`) that the original compressors packed;
`tests/make_fixtures.py` repeats that.

## Layout

- `src/`: the program, the `4x4` container, the xtool, SREP and Delta decoders, and the wrapper around
  precomp. SREP and Delta were written from a description of the formats, not from the original code
- `third_party/freearc/`: FreeArc's Tornado and DisPack, cut down to their decoders
- `THIRD_PARTY.md`, `LICENSES/`: where the code comes from and its terms
