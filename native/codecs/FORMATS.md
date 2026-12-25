# SREP and Delta stream formats

Facts needed to write decoders. All integers are unsigned little-endian; "u32" is 4 bytes. Fields
are packed with no padding or alignment. Hex dumps show bytes in file order. `floor(a/b)` is integer
division. "Reject" means: fail with an error, never guess. Points marked *limit* are a sane choice
for a decoder, not part of the format.

---

# 1. SREP

A long-range LZ77 preprocessor. The output is cut into consecutive blocks (8 MiB by default). Each
packed block has a list of matches and the bytes that no match produces (literals), stored raw;
there is no entropy coding. Matches may reach back over the whole output, so positions are 64-bit.

## 1.1 The archive's `srep:...` spec

It is **not needed for decoding** and should be ignored: everything required is in the stream.
Unknown parameters are no reason to fail. Informally, the letters tell what to expect: `f` after the
method digit (`m3f`) asks for format 3; `o` asks for format 1 (`m3o` in its usual settings) or
format 2 (other methods, or `m3o` with a dictionary). The header always decides.

## 1.2 Stream header

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 4 | `17 18 35 26` (u32 0x26351817) |
| 4 | 4 | `53 52 45 50`, "SREP" (u32 0x50455253) |
| 8 | 1 | format version |
| 9 | 1 | digest kind |
| 10 | 1 | S, seed size in bytes |
| 11 | 1 | digest size D, stored as (D - 16) mod 256, so D = (byte + 16) mod 256 |
| 12 | 4 | M, base match length |
| 16 | S | seed (key) for the digest |

Blocks start at offset 16 + S.

Versions: 1, 2 and 3 are described here. 4 is a layout whose match lists are in a footer at the end
of the file; reject it as unsupported. Reject any other value. Reject a wrong magic or a truncated
header or seed.

M is added to every stored match length. In format 1 it is also the unit of distances and lengths,
so reject M = 0 there. In format 3 existing encoders write M = 0, but a nonzero value must still
be added.

### Digests

Every block header has D bytes of digest, covering the unpacked bytes of that block. **Both the
seed and the digests can be skipped**; they play no part in reconstruction. Always take S and D from
the header, even for unknown digest kinds.

| Kind | Digest | S | D | Header bytes 9-11 |
| --- | --- | --- | --- | --- |
| 0 | MD5 | 0 | 16 | `00 00 00` |
| 1 | none; the D bytes are still present, usually zero, and meaningless | 0 | 16 | `01 00 00` |
| 2 | SHA-1 | 0 | 20 | `02 00 04` |
| 3 | SHA-512 | 0 | 64 | `03 00 30` |
| 4 | VMAC family (VHASH, 128-bit), keyed by the seed; the packer's default | 32 | 16 | `04 20 00` |
| 5 | SipHash, 64-bit, keyed by the seed | 16 | 8 | `05 10 f8` |

If digests are present but not checked, a warning is useful.

## 1.3 Blocks

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 4 | A: number of literal bytes |
| 4 | 4 | U: unpacked size of the block |
| 8 | 4 | B: size of the match list in bytes |
| 12 | D | digest |
| 12 + D | B | match list |
| 12 + D + B | A | literals |

The first block unpacks to output position 0, each later one to where the previous one ended. Call
the block's range [P, P + U).

Validity: B is a multiple of the record size (section 1.4); A <= U; the literals plus the lengths of all
matches *landing* in the block equal U exactly. *Limits*: refuse U or B above 256 MiB before
allocating. Do not assume 8 MiB: the packer has an option for the block size.

### End of stream

The stream ends normally in either of two ways:

- no bytes at all where a block header would start;
- a block header with A = 0 and U = 0. Only these 8 bytes need to be there: the rest of that header
  may be missing. Ignore everything after it.

Reject any other truncation: a header cut short (1 to 7 bytes, or more but not the end mark), or a
short match list or literals. In format 3, also reject an end of stream while matches with a
destination beyond the output produced so far are outstanding.

A header-only stream with no blocks is valid and unpacks to nothing.

## 1.4 Match records

| Format | Record size | Fields, each u32, in this order |
| --- | --- | --- |
| 1 | 12 | gap, distance, length |
| 2, 3 | 16 | gap, distance low half, distance high half, length |

In formats 2 and 3, distance = low + high * 2^32. Below, `g`, `d` and `n` are the stored gap,
distance and length.

A match copies L bytes from output position `src` to output position `dst`.

| | L | meaning of the gap | positions |
| --- | --- | --- | --- |
| Format 1 | n * M + M | literals before this match | dst = E + g; src = floor(dst / M) * M - d * M |
| Format 2 | n + M | literals before this match | dst = E + g; src = dst - d |
| Format 3 | n + M | step from the previous source | src = E + g; dst = src + d |

E is a running position that starts at P for each block:

- Formats 1 and 2: E is the *end* of the previous match's destination (its dst + L).
- Format 3: E is the *start* of the previous match's source (its src; L is **not** added). Sources
  in a list therefore never go backwards, and may overlap or be equal.

In format 1 note that dst itself is not rounded, only the base used to find src. M need not be
a power of two for the formula. d = 0 is therefore valid there when dst is not a multiple of M.

### Which block holds a match

- Formats 1 and 2: the block where the match *lands*. The source is anywhere earlier in the whole
  output, may start in an earlier block and run on into the current one. The decoder therefore
  needs access to all output so far.
- Format 3: the block that contains the *source*. The source lies completely inside that block; the
  destination is in the same block or any later one, at any distance. The records are ordered by source,
  **not** by destination. The decoder needs to keep only source bytes that later blocks
  will use, which can still add up to gigabytes.

### Rebuilding a block

The matches landing in a block, taken in increasing order of dst, do not overlap each other. All
positions of the block that no match covers are filled, in increasing order, with the literals. So the
block alternates between literals and matches, with literals last; either may be empty anywhere.

In formats 1 and 2 the list is already in this order. In format 3 the matches landing in a block come
from its own list and from the lists of earlier blocks, and must be merged by dst.

A match may overlap its own destination (src < dst < src + L). Its result is that of copying one
byte at a time in increasing address order, so the period dst - src repeats. Source bytes may
themselves come from other matches; resolving matches in order of dst always has them ready,
because src < dst.

A format 3 match that lands in a later block copies the *finished* output bytes at src, so they can
be taken once the source block is complete.

### Reject

- L = 0, or L that does not fit in 32 bits (*limit*: above 256 MiB). Compute L in 64 bits.
- src >= dst, in particular distance 0 in formats 2 and 3; src below 0 in formats 1 and 2.
- Position arithmetic that overflows 64 bits (*limit*: refusing d >= 2^56 rules this out).
- A match whose destination runs past the end of the block it lands in: dst + L > P + U.
- Format 3: a source not completely inside [P, P + U).
- Matches that overlap in the output (dst below the end of the match before it in dst order).
- More literals needed than A, or literals left over when the block is full.

In format 3, faults in a match that lands in a later block (overlap, running past the end) can only
be found when that block is reached.

## 1.5 Examples

All were checked with an existing decoder.

**Format 3**, two blocks, ending with an end mark of just 8 bytes. 139 bytes unpack to the 20 bytes
`abcdefghXcdefYZZZZef`.

    17 18 35 26 53 52 45 50 03 01 00 00 00 00 00 00   header: version 3, no digest, S 0, D 16, M 0
    08 00 00 00 08 00 00 00 20 00 00 00               block 1, P 0: A 8, U 8, B 32
    00 * 16                                           digest field
    02 00 00 00 07 00 00 00 00 00 00 00 04 00 00 00   g 2, d 7, n 4: src 2, dst 9, L 4 ("cdef")
    02 00 00 00 0e 00 00 00 00 00 00 00 02 00 00 00   g 2, d 14, n 2: src 2+2=4, dst 18, L 2 ("ef")
    61 62 63 64 65 66 67 68                           literals "abcdefgh"
    03 00 00 00 0c 00 00 00 10 00 00 00               block 2, P 8: A 3, U 12, B 16
    00 * 16                                           digest field
    06 00 00 00 01 00 00 00 00 00 00 00 03 00 00 00   g 6, d 1, n 3: src 14, dst 15, L 3 (repeats "Z")
    58 59 5a                                          literals "XYZ"
    00 00 00 00 00 00 00 00                           end mark

Block 2 is X (8), match from block 1 (9-12), Y (13), Z (14), its own match (15-17), match from block
1 (18-19). Without the last 8 bytes the result is the same.

**Format 1**, one block, ending with the end of data. 66 bytes unpack to the 18 bytes
`abcdefghiefghiefg!`.

    17 18 35 26 53 52 45 50 01 01 00 00 04 00 00 00   header: version 1, no digest, M 4
    0a 00 00 00 12 00 00 00 0c 00 00 00               A 10, U 18, B 12
    00 * 16                                           digest field
    09 00 00 00 01 00 00 00 01 00 00 00               g 9, d 1, n 1
    61 62 63 64 65 66 67 68 69 21                     literals "abcdefghi!"

dst = 9, src = floor(9/4)*4 - 1*4 = 4, L = 1*4 + 4 = 8. The copy overlaps itself with period 5.

**Format 2**, the same output, with an MD5 digest (70 bytes):

    17 18 35 26 53 52 45 50 02 00 00 00 04 00 00 00   header: version 2, MD5, M 4
    0a 00 00 00 12 00 00 00 10 00 00 00               A 10, U 18, B 16
    e8 ca c4 83 82 9e 5b 01 12 2d f7 6c bf 6f 4f 41   MD5 of the 18 unpacked bytes
    09 00 00 00 05 00 00 00 00 00 00 00 04 00 00 00   g 9, d 5, n 4: dst 9, src 4, L 8
    61 62 63 64 65 66 67 68 69 21                     literals "abcdefghi!"

---

# 2. Delta

A preprocessor for tables of fixed-size records. In each table it stores the differences between
successive rows and gathers nearly constant columns at the front. The size of the data does not change.

Parameters in the archive's spec (`delta:8mb`, `delta:x`) are not needed for decoding.

## 2.1 Stream and block framing

There is no stream header, magic, version or checksum. The stream is a sequence of independent
blocks, each:

| Size | Field |
| --- | --- |
| 4 | U: size of the data, packed and unpacked alike |
| 4 | T: size in bytes of **each** of the three arrays below; the number of tables is T / 4 |
| T | skips, one u32 per table |
| T | types, one u32 per table |
| T | row counts, one u32 per table |
| U | data |

The three arrays are stored one after another, not interleaved. Entry i of each describes table i.

The stream ends cleanly only where a block would start, with no bytes left. Reject any other
truncation, including 1 to 3 bytes of U. There is no end mark: a block with U = 0 and T = 0 is
valid, gives no output, and is followed by further blocks.

The packer's default block is 8 MiB, and its size is adjustable. *Limits*: refuse U above 256 MiB, and
T / 4 > U (a real table covers at least one byte), before allocating.

## 2.2 Table descriptors

- **skip**: bytes between the end of the previous table (or the start of the data for the first
  table) and the start of this one. They are ordinary data, output unchanged.
- **type**: the position of the highest set bit is N, the row size in bytes. Each bit i below it
  (0 <= i < N) is 1 if column i is *immutable* and 0 if it is *differenced*. Column i is the byte at offset
  i of an original row. Example: 0x14 = binary 10100, so N = 4 and only column 2 is immutable.
- **rows**: number of rows R. The table covers N * R bytes.

Tables are in increasing address order and do not overlap. Data after the last table is unchanged.

Reject: T not a multiple of 4; N outside 1 to 30 (so also types 0 and 1), even if R = 0; a skip
or N * R that goes beyond the end of the data (compute N * R without 32-bit overflow). R = 0 is
harmless: the table is empty.

## 2.3 Recovering a table

Let I be the number of immutable columns. The two steps must be undone in this order: first the
column order, then the differences. Tables are disjoint, so the order between tables does not affect
the result; increasing order is natural because each start depends on the table before.

**Step 1: column order.** The table's N * R stored bytes consist of

1. I * R bytes: for each row in turn, its immutable columns in increasing column order;
2. (N - I) * R bytes: for each row in turn, its differenced columns in increasing column order.

So each part is stored row by row (not column by column). Put every byte back at its row and
column. If I = 0 or I = N this changes nothing.

**Step 2: differences.** Row 0 holds true values. Immutable columns hold true values in every row. In
each later row, every maximal run of *adjacent* differenced columns (in the original column order)
forms one little-endian integer, the lowest column being the least significant byte. For a
run of k columns:

    true value in row r = (stored value in row r + true value in row r-1) mod 256^k

for r = 1, 2, ..., R - 1 in increasing order, always adding the already recovered row. Seen as bytes,
a carry passes from a column to the next higher column within a run. It is dropped at an immutable
column and at the end of the row; it never passes into the next row.

## 2.4 Examples

Checked with an existing decoder. One block with two tables; 52 bytes unpack to 20.

    14 00 00 00                U = 20
    08 00 00 00                T = 8, two tables
    02 00 00 00 00 00 00 00    skips 2, 0
    14 00 00 00 04 00 00 00    types 0x14 (N 4, column 2 immutable), 0x04 (N 2, none immutable)
    03 00 00 00 02 00 00 00    rows 3, 2
    48 49                      skipped bytes
    07 07 07                   table 1: column 2 of rows 0-2
    ff 00 10  02 00 02  ff ff ed     table 1: columns 0, 1, 3 of rows 0-2
    34 12  f0 00               table 2
    21 21                      bytes after the last table

| Table 1 | after step 1 | after step 2 |
| --- | --- | --- |
| row 0 | `ff 00 07 10` | `ff 00 07 10` |
| row 1 | `02 00 07 02` | `01 01 07 12` |
| row 2 | `ff ff 07 ed` | `00 01 07 ff` |

Row 1: columns 0-1 give 0x0002 + 0x00ff = 0x0101, column 3 gives 0x02 + 0x10. Row 2: 0xffff +
0x0101 = 0x10100, whose carry out of column 1 is dropped at the immutable column 2; column 3 gives
0xed + 0x12 = 0xff. Table 2: 0x00f0 + 0x1234 = 0x1324.

Output:

    48 49  ff 00 07 10  01 01 07 12  00 01 07 ff  34 12  24 13  21 21

A smaller one, with no tables: `03 00 00 00 00 00 00 00 61 62 63` unpacks to `61 62 63`.
