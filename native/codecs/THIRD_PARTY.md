# Third-party code

Each source is a GitHub snapshot, `https://codeload.github.com/REPOSITORY/tar.gz/REVISION`.

| Used for | Repository and revision | SHA-256 of the snapshot |
| --- | --- | --- |
| Tornado, DisPack, 4x4 format | `mrkaban/FreeArc-0.67` `537e4ff921e55da60b27bdbae0bc757010be7e53` | `b361d5f559455b5947d40dbf44991a8dff62590b0e4c009b2febd84cf1df2231` |
| Precomp | `schnaader/precomp-cpp` `a11b077425fb6f6c22fc39c3265a2c1af7333665` | `415e864cc733544882ea1ed85c1c853ce265ef08ee08495c8ca34c1742299abb` |
| xtool format | `YadeWira/ytool` (read for the format, nothing copied) | |
| LZ4 1.8.3 | `lz4/lz4` tag `v1.8.3` | `33af5936ac06536805f9745e0b6d61da606a1f8b4cc5c04dd3cbaca3b9b4fc43` |

All but Precomp and LZ4 are copies by third parties, not the author's own repositories.

## Terms

**FreeArc: Tornado, DisPack, 4x4** (Bulat Ziganshin; Tornado also Joachim Henke; the DisPack filter
is by Fabian Giesen). `third_party/freearc/tornado_decoder.cpp` and `dispack_decoder.cpp` are
modified copies, `src/fourx4.cpp` is new code for the same format. The snapshot has a GPL version 2
licence file (`LICENSES/GPL-2.0.txt`) and Tornado's source says "provided on the GPL license".

**SREP and Delta** (formats by Bulat Ziganshin). `src/srep.cpp` and `src/delta.cpp` contain none of
the original code, whose author reserves all rights. They were written from the description of the
two formats in `FORMATS.md` by someone who had not seen the originals.

**Precomp 0.4.8** (Christian Schneider and others). Not copied here: CMake downloads and builds it,
unmodified, as a separate program. Its licence file is the Apache License 2.0
(`LICENSES/precomp-Apache-2.0.txt`), though the program itself prints "Free for non-commercial use".
Its `contrib/` folder bundles brotli, brunsli, bzip2, giflib, liblzma, packJPG (LGPL 3), packMP3,
preflate and zlib; check their terms there before redistributing the `precomp` binary.

**xtool** (Razor12911, Yade E. Bravo). `src/xtool.cpp` is new code for the format; the sources read
for it are MIT-licensed.

**LZ4 1.8.3** (Yann Collet). Not copied here: CMake downloads it. BSD 2-clause.

The combined `codecs` program contains GPL code, so distribute it under the GPL with its source.
