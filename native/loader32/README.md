# loader32

Runs two 32-bit Windows decoders from repack installers on Linux, without Wine:

    loader32 mpzz --exe .../oggre_dec.exe [--options TEXT] INPUT_FILE OUTPUT_FILE
    loader32 mpz  --exe .../mpz.exe       [--options TEXT] INPUT_FILE OUTPUT_FILE

One call decodes the payload of one 4x4 block. `mpz` also loads `MpzSlimmer.dll`
from the directory of `mpz.exe`. The Windows files are not part of this project.

- Exit code 0: decoded. 1: failed; the last line on stderr says why and the output
  file is removed. 2: wrong arguments. A signal leaves the output file behind.
- **The caller must compare the output size with the size in the 4x4 block header.**
  Both decoders can exit with 0 after an error; the loader itself only notices
  output that is missing or empty.
- Both files must be seekable. The decoder can open only these two, so any number of
  calls can run at once and nothing is written elsewhere.
- This is not a sandbox: run it in one, without network or home folder.

Build: `cmake -S . -B build && cmake --build build` (gcc for x86-64 is enough; the
result is a static 32-bit program, see `src/runtime.h`).
Tests: `LOADER32=build/loader32 python3 -m unittest discover tests`

## Layout

`src/pe.c` maps programs and DLLs; `src/exports.c` lists the KERNEL32 functions, which
live in `files.c`, `heap.c`, `objects.c` (threads, events, locks) and `system.c` (the rest).
A function that is imported but not listed stops the program with its name when called.
