# loader64

Runs one of two x64 Windows decoders as a stage of a Linux pipeline, without Wine.
The program is mapped into the process and its imports are connected to our own
versions of the Windows functions it uses.

    loader64 rzs|rzwb|magic2 --exe PROGRAM [--threads N] [--memory BYTES] <packed >decoded

| Mode | Program | Packed block |
| --- | --- | --- |
| `rzs` | `rz-1.03.7-stdio.exe` | u64 unpacked size, u64 archive size - 3, Razor archive in reading order |
| `rzwb` | `rz-1.03.7-stdio.exe` | u32 block size, ordinary Razor archive (copied to a scratch file) |
| `magic2` | `cls-magic2_x64.exe` | lolz stream |

- Exit code: 0 if everything was decoded, 1 on failure with the reason on stderr, 2 for
  bad arguments. Data written before a failure must be discarded.
- stderr also gets `progress <bytes written>` every second.
- Scratch files go in the current directory and have no name, so none are left behind.
- `--memory` limits what the program is told it can use. lolz needs about 700 MB per
  thread, chooses its thread count to fit, and always runs at least one. Razor refuses
  to start if the limit is too low for the archive.
- Do not rely on lolz to notice damaged data (in our test it simply crashed): compare the
  final files with the archive's CRCs.
- Windows code runs with the rights of this process. **Run it in a sandbox.**
- `LOADER64_TRACE=1` logs the calls the program makes.

A function we lack only matters if the program calls it; the error then names it. Add it
to the export list of the fitting source file. `src/magic2.c` describes the protocol
between the lolz decoder and its host.

Build and test: `cmake -S . -B build && cmake --build build && ctest --test-dir build`
