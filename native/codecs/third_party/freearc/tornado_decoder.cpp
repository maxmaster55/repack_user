// Decompressor of Tornado, the LZ77 compressor of FreeArc ("tor" codec).
//
// (c) Bulat Ziganshin <Bulat.Ziganshin@gmail.com>
// (c) Joachim Henke
// This code is provided on the GPL license.
//
// MODIFIED 2026-12-25 from FreeArc 0.67 Compression/Tornado/{Tornado,LZ77_Coder,EntropyCoder,
// DataTables}.cpp: the compressor was removed, the parts were merged into this file, the
// read/write callbacks were replaced by Reader/Writer, and corrupt data now always throws
// (upstream could read or write outside its buffers, loop forever on truncated input or exit()).
// Origin and revision: see ../../THIRD_PARTY.md

#include "../../src/decoders.h"

#include <algorithm>
#include <climits>

namespace {

using uint = unsigned;

[[noreturn]] void corrupt() { throw Error("tor: corrupt data"); }

constexpr size_t FLUSH_SIZE = 8 << 20;       // output is written in chunks of at most this
constexpr uint MAX_WINDOW = 1u << 30;        // largest dictionary Tornado can create

// These len/dist codes are used to encode EOF and other special cases
constexpr uint IMPOSSIBLE_LEN = INT_MAX / 2;
constexpr uint IMPOSSIBLE_DIST = INT_MAX / 2;

uint mask(uint64_t x, uint n) { return x & ((uint64_t(1) << n) - 1); }

// Input streams **********************************************************************************

class ByteInput {
public:
    explicit ByteInput(Reader& in) : in_(in), buf_(SIZE + PAD) {
        pos_ = end_ = buf_.data();
        refill();
    }
    uint get8() { return get<uint8_t>(1); }
    uint get16() { return get<uint16_t>(2); }
    uint get24() { return get<uint32_t>(3) & 0xffffff; }
    uint32_t get32() { return get<uint32_t>(4); }

private:
    static constexpr size_t SIZE = 256 << 10;
    static constexpr size_t PAD = 64;        // zeros that may be read after the end of input
    static constexpr ptrdiff_t LOOKAHEAD = 16;  // how far a valid stream reads past its end

    template <class T>
    T get(size_t used) {
        if (pos_ >= refill_at_) refill();
        T value = load<T>(pos_);
        pos_ += used;
        return value;
    }

    // Leaves at least 8 readable bytes at pos_.
    void refill() {
        if (!finished_) {
            size_t rest = end_ - pos_;       // refill_at_ <= end_ until the input finishes
            std::memmove(buf_.data(), pos_, rest);
            pos_ = buf_.data();
            size_t got = in_.read(pos_ + rest, SIZE - rest);
            end_ = pos_ + rest + got;
            if (rest + got == SIZE) {
                refill_at_ = end_ - 7;
                return;
            }
            finished_ = true;
            std::memset(end_, 0, PAD);
            refill_at_ = end_ - std::min<size_t>(7, end_ - pos_);
        }
        if (pos_ - end_ > LOOKAHEAD) throw Error("tor: packed data ends early");
    }

    Reader& in_;
    Buffer buf_;
    Byte *pos_, *end_, *refill_at_ = nullptr;
    bool finished_ = false;
};

class BitInput : ByteInput {
public:
    using ByteInput::ByteInput;
    // Next n<=32 bits, without consuming them
    uint peek(uint n) {
        if (count_ <= 32) bits_ |= uint64_t(get32()) << count_, count_ += 32;
        return mask(bits_, n);
    }
    void drop(uint n) { bits_ >>= n, count_ -= n; }
    uint getbits(uint n) {
        uint x = peek(n);
        drop(n);
        return x;
    }

private:
    uint64_t bits_ = 0;
    uint count_ = 0;
};

// Semi-adaptive huffman decoder ******************************************************************

template <int EOB, int N>
class HuffmanDecoder : public BitInput {
public:
    explicit HuffmanDecoder(Reader& in) : BitInput(in) {
        std::fill_n(counter_, N, 1);
        build_tree(0);
    }

    uint decode() {
        for (;;) {
            uint code = peek(maxbits_);
            int x = fast_index_[mask(code, FAST_BITS)];
            if (x < 0) x = index_[code];
            drop(bits_[x]);
            if (x != EOB) {
                counter_[x]++;
                return x;
            }
            build_tree(getbits(3));          // Rebuild huffman tree on EOB code
        }
    }

private:
    static constexpr int FAST_BITS = 11;     // shorter codes are decoded by a single lookup
    static constexpr int MAX_BITS = 24;      // enough for the ~30000 symbols the encoder counts
    static constexpr uint MAX_COUNT = 1 << 20;

    struct Node { uint32_t cnt, code; uint16_t left, right; uint8_t bits; };

    // Instead of using heap for searching of nodes with smallest counters, we keep nodes in two
    // separate lists - "original" nodes, i.e. those corresponding to symbols, and constructed
    // intermediate nodes. Both lists are sorted by counter, the second one due to the
    // construction algorithm. So each new node may be constructed in one of only 3 ways - from
    // two first original nodes, or two first combined nodes, or one node from each list.
    // INT_MAX values are used as fence at end of each list.
    void build_tree(uint rescale_mode) {
        uint64_t total = 0;
        for (uint c : counter_) total += c;
        if (total >= MAX_COUNT) corrupt();

        uint order[N];                       // counter in the high bits makes the sorting stable
        for (int i = 0; i < N; i++) order[i] = counter_[i] * 2048 + i;
        std::sort(order, order + N);

        Node buf[2 * N + 4];
        for (int i = 0; i < N; i++) buf[i].cnt = order[i] / 2048, buf[i].left = order[i] % 2048;
        for (int i = N; i < 2 * N + 4; i++) buf[i].cnt = INT_MAX;
        int p1 = 0,                          // Index of first remaining original node
            p2 = N + 2,                      // Index of first remaining combined node
            p3 = N + 2;                      // Index of next combined node to create
        while (!(p1 == N && p3 - p2 == 1)) {
            int left, right;
            if (buf[p1 + 1].cnt < buf[p2].cnt) left = p1, right = p1 + 1, p1 += 2;
            else if (buf[p1].cnt > buf[p2 + 1].cnt) left = p2, right = p2 + 1, p2 += 2;
            else left = p1++, right = p2++;
            buf[p3].cnt = buf[left].cnt + buf[right].cnt;
            buf[p3].left = left;
            buf[p3].right = right;
            p3++;
        }

        // The last remaining node got zero-length code, all other nodes got codes
        // of their parents with additional bit '0' for left child and '1' for right one
        buf[p2].bits = 0;
        buf[p2].code = 0;
        for (int i = p2; i >= N + 2; i--) {
            Node &node = buf[i], &left = buf[node.left], &right = buf[node.right];
            if (node.bits >= MAX_BITS) corrupt();
            left.bits = right.bits = node.bits + 1;
            left.code = node.code;
            right.code = node.code + (1u << node.bits);
        }

        // The rarest symbol has the longest code
        maxbits_ = buf[0].bits;
        if (index_.size() < size_t(1) << maxbits_) index_.resize(size_t(1) << maxbits_);
        for (int i = 0; i < N; i++) {
            uint s = buf[i].left, sbits = buf[i].bits, code = buf[i].code;
            bits_[s] = sbits;
            if (sbits <= FAST_BITS) {
                for (uint j = 0; j < 1u << (FAST_BITS - sbits); j++) fast_index_[code + (j << sbits)] = s;
            } else {
                fast_index_[mask(code, FAST_BITS)] = -1;
                for (uint j = 0; j < 1u << (maxbits_ - sbits); j++) index_[code + (j << sbits)] = s;
            }
        }

        // Prepare counters for next block
        static constexpr uint FACTOR[8] = {2, 3, 4, 6, 8, 10, 12, 16};
        uint factor = FACTOR[rescale_mode];
        for (uint& c : counter_) c -= (c > 1 && c < factor) ? 1 : c / factor;
    }

    uint counter_[N];                        // Symbol counters used to build huffman tree
    uint maxbits_ = 0;                       // Maximum number of bits in any code
    uint8_t bits_[N];                        // Number of bits for each symbol
    int fast_index_[1 << FAST_BITS];         // Direct decoding table for short codes
    std::vector<uint16_t> index_;            // Direct decoding table for long codes
};

// Semi-adaptive arithmetic decoder ***************************************************************
//   This coder updates counters after decoding each symbol, but keeps to use previous encoding.
//   After some amount of symbols it recalculates encoding using counters gathered to this moment.

template <int EOB, int N>
class ArithDecoder : ByteInput {
public:
    explicit ArithDecoder(Reader& in) : ByteInput(in) {
        for (int i = 0; i < 5; i++) buffer_ = (buffer_ << 8) + get8();
        // Initially, allot RANGE points equally to all symbols (rest is assigned to first ones)
        for (uint s = 0; s < N; s++) livecnt_[s] = RANGE / N + (s < RANGE % N);
        rescale();
    }

    uint decode() {
        uint count = get_count(RANGE_BITS);
        // index_[] gives us a quick hint and then we search for the symbol
        uint s = index_[count / (RANGE / INDEXES)];
        while (cum_[s] + cnt_[s] - 1 < count) s++;
        update(cum_[s], cnt_[s]);
        livecnt_[s]++;
        if (--remainder_ == 0) rescale();
        return s;
    }

    uint getbits(uint n) {
        if (n > 24) {
            uint low = getbits(15);
            return (getbits(n - 15) << 15) + low;
        }
        uint x = get_count(n);
        update(x, 1);
        return x;
    }

private:
    static constexpr uint RANGE_BITS = 14, RANGE = 1 << RANGE_BITS, INDEXES = 2048;

    uint get_count(uint bits) {
        uint count = buffer_ / (range_ >>= bits);
        if (count >= 1u << bits) corrupt();
        return count;
    }
    void update(uint cum, uint cnt) {
        buffer_ -= cum * range_;
        range_ *= cnt;
        while (range_ < 1 << 24) range_ <<= 8, buffer_ = (buffer_ << 8) + get8();
    }
    void rescale() {
        uint total = 0, ind = 0;
        remainder_ = RANGE;
        for (uint s = 0; s < N; s++) {
            uint& live = livecnt_[s];
            cnt_[s] = live;
            cum_[s] = total;
            total += live;
            live -= (live > 1 && live < 6) ? 1 : live / 6;
            remainder_ -= live;
            while (total - 1 >= RANGE / INDEXES * ind) index_[ind++] = s;
        }
    }

    uint range_ = 0xffffffff, buffer_ = 0, remainder_;
    uint cnt_[N], cum_[N], livecnt_[N], index_[INDEXES];
};

// LZ77 literal/match decoders ********************************************************************

struct Match { uint len, dist; };

class LZ77_ByteDecoder : ByteInput {
public:
    using ByteInput::ByteInput;

    // Returns a literal or sets `match` and returns -1
    int next(uint minlen, Match& match) {
        if (--flags_left_) flags_ >>= 2;
        else flags_left_ = 16, flags_ = get32();
        uint x;
        switch (flags_ & 3) {
        case 0: return get8();
        case 1: x = get16(); match = {x >> 12, x % (1 << 12)}; break;
        case 2: x = get24(); match = {x >> 18, x % (1 << 18)}; break;
        case 3:
            match = {get8(), 0};
            if (match.len == 255) match.dist = get8() << 24, match.len = get8();
            if (match.len == 254) match.len = get24() << 8, match.len += get8();
            match.dist += get24();
        }
        match.len += minlen;
        return -1;
    }

private:
    uint flags_ = 0, flags_left_ = 1;        // match/literal flags, grouped by 16 values
};

// Values are encoded as a code selecting their range plus extra bits selecting the exact value
template <int CODES>
struct RangeCode {
    uint base[CODES], extra[CODES];
    constexpr RangeCode(const uint8_t (&extra_bits)[CODES]) : base(), extra() {
        uint value = 0;
        for (int i = 0; i < CODES; i++) base[i] = value, extra[i] = extra_bits[i], value += 1u << extra[i];
    }
};
constexpr RangeCode LENGTHS_BIT({0, 0, 0, 1, 2, 4, 8, 30});
constexpr RangeCode LENGTHS({0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 8, 30});
constexpr RangeCode DISTANCES({4,  4,  5,  5,  5,  6,  6,  7,  7,  8,  8,  9,  9,  10, 10, 11,
                               11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 17, 18, 19, 21, 23, 30});

class LZ77_BitDecoder : BitInput {
public:
    using BitInput::BitInput;

    int next(uint minlen, Match& match) {
        uint x = getbits(9);
        if (x < 256) return x;
        uint lcode = (x >> 5) - 8, dcode = x & 31;
        match.len = minlen + LENGTHS_BIT.base[lcode] + getbits(LENGTHS_BIT.extra[lcode]);
        match.dist = DISTANCES.base[dcode] + getbits(DISTANCES.extra[dcode]);
        return -1;
    }
};

constexpr int REPDIST_CODES = 4, LEN_CODES = 16, DIST_CODES = 32 + REPDIST_CODES;
constexpr int EOB_CODE = 256 + LEN_CODES * DIST_CODES;  // First code after regular ones - End Of Block
constexpr int REPCHAR = EOB_CODE + 1;                   // Copy char at the last distance
constexpr int CODES = EOB_CODE + 10;                    // Total amount of codes, including spare ones

template <class Decoder>
class LZ77_Decoder : Decoder {
public:
    using Decoder::Decoder;

    int next(uint minlen, Match& match) {
        uint x = this->decode();
        if (x < 256) return x;
        if (x == REPCHAR) {
            match = {1, prevdist_[0]};
            return -1;
        }
        if (x >= EOB_CODE) corrupt();
        uint lcode = x % LEN_CODES;
        uint len = LENGTHS.base[lcode] + this->getbits(LENGTHS.extra[lcode]);
        // Lengths 101..104 represent data tables with rows of 1..4 bytes
        if (len <= 100) match.len = len + minlen;
        else if (len <= 104) match.len = len - 100 + IMPOSSIBLE_LEN;
        else match.len = len - 4 + minlen;

        uint dcode = (x - 256) / LEN_CODES;
        uint repeated = std::min<uint>(dcode, REPDIST_CODES - 1);  // slot dropped from the history
        if (dcode < REPDIST_CODES) {
            match.dist = prevdist_[dcode];
        } else {
            dcode -= REPDIST_CODES;
            match.dist = DISTANCES.base[dcode] + this->getbits(DISTANCES.extra[dcode]) + 1;
        }
        std::copy_backward(prevdist_, prevdist_ + repeated, prevdist_ + repeated + 1);
        prevdist_[0] = match.dist;
        return -1;
    }

private:
    uint prevdist_[REPDIST_CODES] = {};      // last distances, latest first
};

// Data tables ************************************************************************************
// The compressor replaces tables of N-byte records with differences between successive records.

constexpr int MAX_TABLE_ROW = 256;

// Room needed around the window: up to 3 rows of an unfinished table are kept before it.
constexpr size_t PAD_FOR_TABLES = MAX_TABLE_ROW * 4;

template <class T>
void diff_numbers(Byte* r, int rows) {
    T prev = load<T>(r);
    for (int i = 1; i < rows; i++) {
        r += sizeof(T);
        T v = load<T>(r);
        store<T>(r, v - prev);
        prev = v;
    }
}

template <class T>
void undiff_numbers(Byte* r, int rows) {
    T v = load<T>(r);
    for (int i = 1; i < rows; i++) {
        r += sizeof(T);
        v += load<T>(r);
        store<T>(r, v);
    }
}

// Bytewise with carries starting from lower address, i.e. in LSB byte order
void diff_table(int N, Byte* start, int rows) {
    if (N == 2) return diff_numbers<uint16_t>(start, rows);
    if (N == 4) return diff_numbers<uint32_t>(start, rows);
    for (int row = rows - 1; row > 0; row--) {
        Byte* r = start + ptrdiff_t(row) * N;
        for (int i = 0, carry = 0; i < N; i++) {
            int sub = r[i - N] + carry;
            carry = r[i] < sub;
            r[i] -= sub;
        }
    }
}

void undiff_table(int N, Byte* start, int rows) {
    if (N == 2) return undiff_numbers<uint16_t>(start, rows);
    if (N == 4) return undiff_numbers<uint32_t>(start, rows);
    for (int row = 1; row < rows; row++) {
        Byte* r = start + ptrdiff_t(row) * N;
        for (int i = 0, carry = 0; i < N; i++) {
            int sum = r[i] + r[i - N] + carry;
            r[i] = sum;
            carry = sum / 256;
        }
    }
}

// Tables in the part of the window that was not written yet. LZ matches refer to the diffed
// data, so tables are undiffed just for the time of writing.
class DataTables {
public:
    void add(uint row, Byte* start, uint rows) {
        if (row > MAX_TABLE_ROW) corrupt();
        tables_.push_back({int(row), start, int(rows)});
    }
    // Keeps the list short; the caller should write out its data
    bool filled() const { return tables_.size() >= 10000; }

    void undiff(Byte* write_start, Byte* write_end) {
        continued_ = !tables_.empty() && tables_[0].start < write_start;
        if (continued_) {
            // First table continues from the previous chunk: put its saved, undiffed base row in place
            base_bytes_ = std::min<ptrdiff_t>(tables_[0].row, write_start - tables_[0].start);
            std::memcpy(original_, tables_[0].start, base_bytes_);
            std::memcpy(tables_[0].start, base_, base_bytes_);
        }
        for (Table& t : tables_) undiff_table(t.row, t.start, rows_before(t, write_end));
    }

    // Undoes undiff() and forgets all tables except for a last one continuing after write_end
    void diff(Byte* write_end) {
        Table rest{};
        if (!tables_.empty()) {
            rest = tables_.back();
            int processed = (write_end - rest.start) / rest.row;
            if (processed < rest.rows) {
                // Keep two more rows - a base for undiffing and one that may be divided between chunks
                processed = std::max(processed - 2, 0);
                rest.start += ptrdiff_t(processed) * rest.row;
                rest.rows -= processed;
                std::memcpy(base_, rest.start, rest.row);
            } else {
                rest.rows = 0;
            }
        }
        for (Table& t : tables_) diff_table(t.row, t.start, rows_before(t, write_end));
        if (continued_) std::memcpy(tables_[0].start, original_, base_bytes_);
        tables_.clear();
        if (rest.rows) tables_.push_back(rest);
    }

    // The window restarts: continues at new_pos instead of old_pos
    void shift(Byte* old_pos, Byte* new_pos) {
        for (Table& t : tables_) {
            Byte* old = t.start;
            t.start -= old_pos - new_pos;
            std::memcpy(t.start, old, new_pos - t.start);
        }
    }

private:
    struct Table { int row; Byte* start; int rows; };

    static int rows_before(const Table& t, Byte* write_end) {
        return std::min<ptrdiff_t>(t.rows, 1 + (write_end - t.start) / t.row);
    }

    std::vector<Table> tables_;
    bool continued_ = false;
    size_t base_bytes_ = 0;
    Byte base_[MAX_TABLE_ROW], original_[MAX_TABLE_ROW];
};

// LZ77 decompressor ******************************************************************************

template <class Decoder>
void decompress(Reader& in, Writer& out, uint dictionary, uint minlen) {
    Decoder decoder(in);
    const size_t bufsize = std::max<size_t>(dictionary, FLUSH_SIZE);
    Buffer window(bufsize + PAD_FOR_TABLES * 2);
    Byte* const outbuf = window.data() + PAD_FOR_TABLES;
    Byte* const bufend = outbuf + bufsize;
    Byte* output = outbuf;                   // Current position in decompressed data buffer
    Byte* write_start = outbuf;              // Data up to this point was already written
    Byte* write_end = outbuf + FLUSH_SIZE;   // Flush buffer when output pointer reaches this point
    bool wrapped = false;                    // The whole window is filled
    DataTables tables;

    auto flush = [&] {
        tables.undiff(write_start, output);
        out.write(write_start, output - write_start);
        tables.diff(output);
        if (output >= bufend) {
            tables.shift(output, outbuf);
            output = write_end = outbuf;
            wrapped = true;
        }
        write_start = output;
        if (write_start >= write_end) write_end = write_start + std::min<size_t>(bufend - write_start, FLUSH_SIZE);
    };

    for (;;) {
        Match match;
        int literal = decoder.next(minlen, match);
        if (literal >= 0) {
            *output++ = literal;
            if (output >= write_end) flush();
            continue;
        }
        auto [len, dist] = match;
        size_t before = output - outbuf;
        if (len == 0) corrupt();
        if (before >= dist && size_t(write_end - output) > len) {
            const Byte* p = output - dist;
            do *output++ = *p++;
            while (--len);
        } else if (len < IMPOSSIBLE_LEN) {
            // Source wraps around the window or output crosses the flush point
            if (dist > bufsize || len > 2 * uint64_t(dictionary) || (before < dist && !wrapped)) corrupt();
            const Byte* p = before >= dist ? output - dist : output + (bufsize - dist);
            do {
                *output++ = *p++;
                if (p == bufend) p = outbuf;
                if (output >= write_end) flush();
            } while (--len);
        } else if (len == IMPOSSIBLE_LEN && dist == IMPOSSIBLE_DIST) {
            flush();
            return;
        } else {
            len -= IMPOSSIBLE_LEN;           // row length of a data table; dist is the number of rows
            if (len == 0 || uint64_t(len) * dist > 2 * uint64_t(dictionary)) corrupt();
            tables.add(len, output, dist);
            if (tables.filled()) flush();
        }
    }
}

}  // namespace

void decode_tornado(Reader& in, Writer& out) {
    Byte method[2];                          // entropy coder and minimum match length
    in.read_exact(method, 2);
    uint dictionary = in.u32(), minlen = method[1];
    if (minlen == 0 || dictionary > MAX_WINDOW) corrupt();
    switch (method[0]) {
    case 1: return decompress<LZ77_ByteDecoder>(in, out, dictionary, minlen);
    case 2: return decompress<LZ77_BitDecoder>(in, out, dictionary, minlen);
    case 3: return decompress<LZ77_Decoder<HuffmanDecoder<EOB_CODE, CODES>>>(in, out, dictionary, minlen);
    case 4: return decompress<LZ77_Decoder<ArithDecoder<EOB_CODE, CODES>>>(in, out, dictionary, minlen);
    }
    throw Error("tor: unknown entropy coder");
}
