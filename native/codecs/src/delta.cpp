// Delta, FreeArc's preprocessor for tables of fixed-size records: each row was replaced by its
// difference from the row before, and columns that hardly change were gathered at the front.
// Written from a description of the format, not from its sources.
//
// Layout: blocks of: data size, size of each of the next three arrays, one number per table in
// each (bytes skipped before it, row type, row count), data. The size of the data does not change.
#include "decoders.h"

#include <bit>

namespace {

constexpr uint32_t MAX_BLOCK = 256 << 20;
constexpr int MAX_ROW = 30;

// The highest bit of a row type gives the row size; the bits below it mark immutable columns.
class Table {
public:
    explicit Table(uint32_t type) : row_(std::bit_width(type) - 1) {
        if (row_ < 1 || row_ > MAX_ROW) throw Error("delta: bad row size");
        for (int i = 0; i < row_; i++) {
            if (type >> i & 1) immutable_[immutables_++] = i;
            // A carry passes only between adjacent differenced columns
            else differenced_[differences_++] = {i, i > 0 && !(type >> (i - 1) & 1) ? 0xFFu : 0u};
        }
    }

    int row_size() const { return row_; }

    // The immutable columns of all rows are stored before the differenced ones.
    void decode(const Byte* in, Byte* out, uint32_t rows) const {
        static constexpr Byte ZEROS[MAX_ROW] = {};
        const Byte* previous = ZEROS;
        const Byte* differences = in + size_t(rows) * immutables_;
        for (uint32_t r = 0; r < rows; r++) {
            for (int i = 0; i < immutables_; i++) out[immutable_[i]] = *in++;
            unsigned sum = 0;
            for (int i = 0; i < differences_; i++) {
                auto [column, carry_mask] = differenced_[i];
                sum = (sum >> 8 & carry_mask) + *differences++ + previous[column];
                out[column] = sum;
            }
            previous = out;
            out += row_;
        }
    }

private:
    struct Column {
        int index;
        unsigned carry_mask;
    };
    int row_, immutables_ = 0, differences_ = 0;
    int immutable_[MAX_ROW];
    Column differenced_[MAX_ROW];
};

}  // namespace

void decode_delta(Reader& in, Writer& out) {
    Buffer tables, packed, unpacked;
    uint32_t size;
    while (in.u32_or_end(size)) {
        const uint32_t array_size = in.u32(), count = array_size / 4;
        if (size > MAX_BLOCK || array_size % 4 || count > size) throw Error("delta: corrupt block header");
        tables.reserve(size_t(array_size) * 3);
        in.read_exact(tables.data(), size_t(array_size) * 3);
        packed.reserve(size);
        in.read_exact(packed.data(), size);
        unpacked.reserve(size);

        const Byte* from = packed.data();
        Byte* to = unpacked.data();
        uint32_t left = size;
        auto entry = [&](size_t array, size_t i) { return load<uint32_t>(tables.data() + (array * count + i) * 4); };
        auto advance = [&](uint64_t n) {
            if (n > left) throw Error("delta: table runs past the end of its block");
            left -= n;
            return n;
        };
        auto copy = [&](size_t n) {
            if (n) std::memcpy(to, from, n);
            to += n, from += n;
        };
        for (uint32_t i = 0; i < count; i++) {
            copy(advance(entry(0, i)));
            const Table table(entry(1, i));
            const uint32_t rows = entry(2, i);
            const size_t table_size = advance(uint64_t(rows) * table.row_size());
            table.decode(from, to, rows);
            to += table_size, from += table_size;
        }
        copy(left);
        out.write(unpacked.data(), size);
    }
}
