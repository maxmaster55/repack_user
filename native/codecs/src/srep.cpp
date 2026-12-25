// SREP, a long-range LZ77 preprocessor, stream formats 1 to 3. Written from a description of the
// format, not from its sources.
//
// Layout: header, then blocks of: literal count, unpacked size, size of the match list, digest,
// matches, literals. In formats 1 and 2 a block lists the matches that land in it and they copy
// from anywhere in the output so far. In format 3 it lists the matches that copy from it, to
// anywhere later, so only bytes that are still needed have to be kept.
#include "decoders.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <deque>
#include <fcntl.h>
#include <map>
#include <queue>
#include <system_error>
#include <unistd.h>

namespace {

constexpr uint32_t MAGIC1 = 0x26351817, MAGIC2 = 0x50455253;  // the second is "SREP"
constexpr uint8_t NO_DIGEST = 1;
constexpr uint32_t MAX_BLOCK = 256 << 20;
constexpr uint64_t MAX_DISTANCE = uint64_t(1) << 56;   // keeps sums of positions far from overflow
constexpr uint64_t REGION = 8 << 20;                   // see Pending

struct Header {
    uint32_t magic1, magic2;
    uint8_t version, digest_kind, seed_size, digest_size;  // the last one less 16, modulo 256
    uint32_t base_length;
};
static_assert(sizeof(Header) == 16);

struct Record12 {                             // format 1; distance and length in units of base_length
    uint32_t gap, distance, length;
};

struct Record16 {                             // formats 2 and 3
    uint32_t gap, distance_low, distance_high, length;
    uint64_t distance() const { return distance_low | uint64_t(distance_high) << 32; }
};

// Unnamed file that disappears with the program; created when first written to.
class TempFile {
public:
    explicit TempFile(const std::string& dir) : dir_(dir) {}
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    ~TempFile() {
        if (fd_ >= 0) close(fd_);
    }

    void write(const Byte* data, size_t size, uint64_t at) {
        if (fd_ < 0) create();
        while (size) {
            ssize_t n = pwrite(fd_, data, size, at);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) fail("cannot write temporary file");
            data += n, size -= n, at += n;
        }
    }
    void will_read(size_t size, uint64_t at) { posix_fadvise(fd_, at, size, POSIX_FADV_WILLNEED); }
    void read(Byte* data, size_t size, uint64_t at) {
        while (size) {
            ssize_t n = pread(fd_, data, size, at);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) fail("cannot read temporary file");
            if (n == 0) throw Error("srep: temporary file is too short");
            data += n, size -= n, at += n;
        }
    }

private:
    void create() {
        if (dir_.empty()) throw Error("srep: needs a temporary file for data beyond --mem; use --tmp DIR");
        fd_ = open(dir_.c_str(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
        if (fd_ >= 0) return;
        std::string name = dir_ + "/codecs-XXXXXX";    // not every file system has O_TMPFILE
        fd_ = mkostemp(name.data(), O_CLOEXEC);
        if (fd_ < 0) fail("cannot create a temporary file in " + dir_);
        unlink(name.c_str());
    }
    [[noreturn]] static void fail(const std::string& what) {
        throw Error("srep: " + what + ": " + std::system_category().message(errno));
    }

    const std::string dir_;
    int fd_ = -1;
};

struct Match {
    uint64_t to;                             // positions in the output
    uint64_t from;
    uint32_t length;
};

// Copies as if byte by byte: if `from` runs into `to`, the bytes between the two repeat.
// `from` may also be in another buffer; the difference is then at least `size`, or wraps to more.
void copy_match(Byte* to, const Byte* from, size_t size) {
    while (size) {
        size_t n = std::min<size_t>(size, to - from);
        std::memcpy(to, from, n);
        to += n, size -= n;
    }
}

// Rebuilds one block from left to right. The literals start out at the end of the block and
// move down into place; valid matches never reach the ones still waiting.
class Assembler {
public:
    Assembler(Reader& in, Byte* block, uint32_t size, uint32_t literals)
        : block_(block), size_(size), literals_(literals) {
        in.read_exact(block + size - literals, literals);
    }

    uint32_t position() const { return at_; }

    // Fills up to `start` with literals and leaves room for the `length` bytes of a match.
    void match(uint64_t start, uint64_t length) {
        if (start < at_) throw Error("srep: matches overlap");
        if (start > size_ || length > size_ - start) throw Error("srep: match runs past the end of its block");
        uint32_t gap = start - at_;
        if (gap > literals_) throw Error("srep: too few literals");
        std::memmove(block_ + at_, block_ + size_ - literals_, gap);
        literals_ -= gap;
        at_ = start + length;
        if (literals_ > size_ - at_) throw Error("srep: too many literals");
    }
    void finish() {                          // the remaining literals are in place already
        if (literals_ != size_ - at_) throw Error("srep: too few literals");
    }

private:
    Byte* const block_;
    const uint32_t size_;
    uint32_t literals_;                      // not placed yet
    uint32_t at_ = 0;
};

// Formats 1 and 2: all output so far, the latest part in memory and the rest in a file.
class History {
public:
    explicit History(const Options& options) : memory_(options.memory), file_(options.tmp_dir) {}

    uint64_t size() const { return size_; }

    void add(Buffer block) {
        size_ += block.size();
        used_ += block.size();
        blocks_.push_back({size_ - block.size(), std::move(block)});
        while (used_ > memory_) {
            Block& oldest = blocks_.front();
            file_.write(oldest.data.data(), oldest.data.size(), oldest.start);
            used_ -= oldest.data.size();
            blocks_.pop_front();
        }
    }

    // Rebuilds the matches of the next block, which come in order and are valid, in `data`.
    void copy(std::vector<Match>& matches, Byte* data) {
        read_old(matches, data);
        for (Match m : matches) {
            Byte* to = data + (m.to - size_);
            if (m.length && m.from < size_) {
                auto block = std::prev(std::ranges::upper_bound(blocks_, m.from, {}, &Block::start));
                for (; m.length && block != blocks_.end(); ++block) {
                    size_t skip = m.from - block->start, n = std::min<size_t>(m.length, block->data.size() - skip);
                    std::memcpy(to, block->data.data() + skip, n);
                    to += n, m.from += n, m.length -= n;
                }
            }
            if (m.length) copy_match(to, data + (m.from - size_), m.length);
        }
    }

private:
    struct Block {
        uint64_t start;
        Buffer data;
    };

    struct Read {
        uint64_t start, end;
        size_t pieces;
    };

    // Copies what is in the file and cuts it off the matches. That needs nothing from the block
    // itself, so it is done in file order, with one read for pieces that are close together.
    void read_old(std::vector<Match>& matches, Byte* data) {
        constexpr uint64_t MAX_GAP = 32 << 10, MAX_READ = 1 << 20;
        const uint64_t file_end = size_ - used_;
        pieces_.clear();
        for (Match& m : matches) {
            if (m.from >= file_end) continue;
            uint32_t n = std::min<uint64_t>(m.length, file_end - m.from);
            pieces_.push_back({m.to, m.from, n});
            m.to += n, m.from += n, m.length -= n;
        }
        std::ranges::sort(pieces_, {}, &Match::from);
        reads_.clear();
        for (const Match& piece : pieces_) {
            const uint64_t end = piece.from + piece.length;
            if (!reads_.empty()) {
                Read& read = reads_.back();
                uint64_t new_end = std::max(read.end, end);
                if (piece.from <= read.end + MAX_GAP && new_end - read.start <= MAX_READ) {
                    read.end = new_end;
                    read.pieces++;
                    continue;
                }
            }
            reads_.push_back({piece.from, end, 1});
        }
        if (reads_.size() > 1) {             // lets the disk work on all of them at once
            for (const Read& read : reads_) file_.will_read(read.end - read.start, read.start);
        }
        const Match* piece = pieces_.data();
        for (const Read& read : reads_) {
            const size_t size = read.end - read.start;
            if (read.pieces == 1) {
                file_.read(data + (piece->to - size_), size, read.start);
                piece++;
                continue;
            }
            read_buffer_.reserve(MAX_READ);
            file_.read(read_buffer_.data(), size, read.start);
            for (const Match* last = piece + read.pieces; piece != last; piece++)
                std::memcpy(data + (piece->to - size_), read_buffer_.data() + (piece->from - read.start), piece->length);
        }
    }

    const uint64_t memory_;
    TempFile file_;
    std::vector<Match> pieces_;              // these three only to reuse their memory
    std::vector<Read> reads_;
    Buffer read_buffer_;
    std::deque<Block> blocks_;
    uint64_t used_ = 0, size_ = 0;
};

// Format 3: copies of the bytes that matches put into later blocks.
//
// They are collected by the region of the output they go to. When memory runs out, the regions
// needed last are moved to the file until half of it is free, so that writes are large; each
// region is read back in as few pieces, together with the rest of it.
class Pending {
public:
    struct Copy {
        uint64_t to;
        const Byte* from;
        uint32_t length;
    };

    explicit Pending(const Options& options)
        : memory_(options.memory), chunk_size_(std::clamp<uint64_t>(memory_ >> 14, 4 << 10, 256 << 10)),
          file_(options.tmp_dir) {}

    // Keeps a copy of `from` for a match that lands after the current block.
    void save(uint64_t to, const Byte* from, uint32_t length) {
        const uint64_t number = to / REGION;
        const bool loaded = number < next_region_;
        const size_t size = sizeof(Record) + length;
        auto& regions = loaded ? loaded_ : waiting_;
        if (!regions[number].has_room(size)) {
            Buffer data(std::max(size, chunk_size_));
            if (!loaded) {
                make_room(data.size());      // may remove regions[number]
                used_ += data.size();
            }
            regions[number].chunks.push_back({std::move(data)});
        }
        Region& region = regions[number];
        region.size += size;
        Chunk& chunk = region.chunks.back();
        Byte* p = chunk.data.data() + chunk.used;
        chunk.used += size;
        store(p, Record{to, length});
        std::memcpy(p + sizeof(Record), from, length);
        if (loaded) {
            check_size(region.size);
            next_.push({to, p + sizeof(Record), length});
        }
    }

    // Adds a match within the current block; `from` need not be filled yet.
    void add(const Copy& copy) { next_.push(copy); }

    // To be called for each block, before next().
    void load_until(uint64_t position) {
        for (; next_region_ * REGION < position; next_region_++) {
            Region region;
            if (auto it = spilled_.find(next_region_); it != spilled_.end()) {
                for (const Extent& extent : it->second) region.size += extent.size;
                check_size(region.size);
                for (const Extent& extent : it->second) {
                    Buffer data(extent.size);
                    file_.read(data.data(), extent.size, extent.at);
                    region.chunks.push_back({std::move(data), extent.size});
                }
                spilled_.erase(it);
            }
            if (auto it = waiting_.find(next_region_); it != waiting_.end()) {
                region.size += it->second.size;
                for (Chunk& chunk : it->second.chunks) {
                    used_ -= chunk.data.size();
                    region.chunks.push_back(std::move(chunk));
                }
                waiting_.erase(it);
            }
            for (Chunk& chunk : region.chunks) queue(chunk);
            if (region.size) loaded_[next_region_] = std::move(region);
        }
    }

    // The next match that lands before `position`, or false.
    bool next(uint64_t position, Copy& copy) {
        if (next_.empty() || next_.top().to >= position) return false;
        copy = next_.top();
        next_.pop();
        return true;
    }

    // All matches before `position` are done.
    void release_until(uint64_t position) {
        loaded_.erase(loaded_.begin(), loaded_.lower_bound(position / REGION));
    }

    bool empty() const { return next_.empty() && waiting_.empty() && spilled_.empty(); }

private:
#pragma pack(push, 1)
    struct Record {                          // followed by the bytes
        uint64_t to;
        uint32_t length;
    };
#pragma pack(pop)
    struct Chunk {
        Buffer data;
        size_t used = 0;
    };
    struct Region {
        std::vector<Chunk> chunks;
        uint64_t size = 0;                   // used in all chunks
        bool has_room(size_t n) const {
            return !chunks.empty() && chunks.back().data.size() - chunks.back().used >= n;
        }
    };
    struct Extent {
        uint64_t at, size;
    };
    struct Later {
        bool operator()(const Copy& a, const Copy& b) const { return a.to > b.to; }
    };

    // Bounds the memory that corrupt data can take
    static void check_size(uint64_t region_size) {
        // Only the last of several matches that do not overlap can reach out of the region
        constexpr uint64_t MAX = REGION * (sizeof(Record) + 1) + sizeof(Record) + MAX_BLOCK;
        if (region_size > MAX) throw Error("srep: matches overlap");
    }

    // A single chunk is let through even if it is larger than the allowed memory.
    void make_room(size_t size) {
        if (used_ + size <= memory_) return;
        while (used_ && (used_ > memory_ / 2 || used_ + size > memory_)) {
            auto last = std::prev(waiting_.end());
            Region& region = last->second;
            if (region.size) spilled_[last->first].push_back({file_size_, region.size});
            for (Chunk& chunk : region.chunks) {
                file_.write(chunk.data.data(), chunk.used, file_size_);
                file_size_ += chunk.used;
                used_ -= chunk.data.size();
            }
            waiting_.erase(last);
        }
    }

    void queue(Chunk& chunk) {
        for (Byte *p = chunk.data.data(), *end = p + chunk.used; p < end;) {
            auto record = load<Record>(p);
            p += sizeof(Record);
            next_.push({record.to, p, record.length});
            p += record.length;
        }
    }

    const uint64_t memory_;
    const size_t chunk_size_;
    TempFile file_;
    uint64_t file_size_ = 0;
    std::map<uint64_t, Region> waiting_;     // by region number, like the next two
    std::map<uint64_t, std::vector<Extent>> spilled_;
    std::map<uint64_t, Region> loaded_;      // what next_ points to
    uint64_t next_region_ = 0;               // the first one not loaded
    uint64_t used_ = 0;                      // allocated in waiting_
    std::priority_queue<Copy, std::vector<Copy>, Later> next_;  // the first one on top
};

struct BlockHeader {
    uint32_t literals, size, matches_size;
};

// Reads the header and match list of a block; false at the end of the stream.
bool read_block(Reader& in, const Header& header, size_t record_size, BlockHeader& block, Buffer& records) {
    Byte bytes[sizeof(BlockHeader) + 255];
    size_t size = sizeof(BlockHeader) + uint8_t(header.digest_size + 16);
    size_t got = in.read(bytes, size);
    if (got == 0) return false;
    if (got >= 8 && load<uint64_t>(bytes) == 0) {      // end mark; anything may follow
        Buffer rest(1 << 16);
        while (in.read(rest.data(), rest.size())) {}
        return false;
    }
    if (got != size) throw Error("srep: packed data ends early");
    block = load<BlockHeader>(bytes);
    if (block.size > MAX_BLOCK || block.matches_size > MAX_BLOCK || block.literals > block.size ||
        block.matches_size % record_size)
        throw Error("srep: corrupt block header");
    records.reserve(block.matches_size);
    in.read_exact(records.data(), block.matches_size);
    return true;
}

// Formats 1 and 2. `resolve` gives the source and length of a match from its record and destination.
template <class Record, class Resolve>
void decode_backward(const Options& options, const Header& header, Reader& in, Writer& out, Resolve resolve) {
    History history(options);
    BlockHeader block;
    Buffer records;
    std::vector<Match> matches;
    while (read_block(in, header, sizeof(Record), block, records)) {
        Buffer data(block.size);
        Assembler assembler(in, data.data(), block.size, block.literals);
        matches.clear();
        for (size_t at = 0; at < block.matches_size; at += sizeof(Record)) {
            auto record = load<Record>(records.data() + at);
            const uint64_t start = uint64_t(assembler.position()) + record.gap, to = history.size() + start;
            auto [from, length] = resolve(record, to);
            if (from >= to) throw Error("srep: bad match distance");  // also if it wrapped around
            if (length == 0) throw Error("srep: empty match");
            assembler.match(start, length);
            matches.push_back({to, from, uint32_t(length)});
        }
        assembler.finish();
        history.copy(matches, data.data());
        out.write(data.data(), block.size);
        history.add(std::move(data));
    }
}

void decode_format1(const Options& options, const Header& header, Reader& in, Writer& out) {
    const uint64_t unit = header.base_length;
    if (unit == 0) throw Error("srep: corrupt header");
    decode_backward<Record12>(options, header, in, out, [=](const Record12& m, uint64_t to) {
        return std::pair(to / unit * unit - m.distance * unit, (m.length + uint64_t(1)) * unit);
    });
}

void decode_format2(const Options& options, const Header& header, Reader& in, Writer& out) {
    decode_backward<Record16>(options, header, in, out, [&](const Record16& m, uint64_t to) {
        return std::pair(to - m.distance(), uint64_t(m.length) + header.base_length);
    });
}

void decode_format3(const Options& options, const Header& header, Reader& in, Writer& out) {
    Pending pending(options);
    BlockHeader block;
    Buffer records, data;
    uint64_t start = 0;
    while (read_block(in, header, sizeof(Record16), block, records)) {
        data.reserve(block.size);
        Assembler assembler(in, data.data(), block.size, block.literals);
        const uint64_t end = start + block.size;

        // Calls f(source, destination, length) for each match; the source is relative to the block
        auto for_each_match = [&](auto&& f) {
            uint64_t from = 0;
            for (size_t at = 0; at < block.matches_size; at += sizeof(Record16)) {
                auto m = load<Record16>(records.data() + at);
                from += m.gap;
                f(from, start + from + m.distance(), uint64_t(m.length) + header.base_length);
            }
        };

        pending.load_until(end);
        for_each_match([&](uint64_t from, uint64_t to, uint64_t length) {
            if (from > block.size || length > block.size - from) throw Error("srep: match source is not in its block");
            if (length == 0) throw Error("srep: empty match");
            uint64_t distance = to - start - from;
            if (distance == 0 || distance >= MAX_DISTANCE) throw Error("srep: bad match distance");
            if (to < end) pending.add({to, data.data() + from, uint32_t(length)});
        });
        for (Pending::Copy copy; pending.next(end, copy);) {
            assembler.match(copy.to - start, copy.length);
            copy_match(data.data() + (copy.to - start), copy.from, copy.length);
        }
        assembler.finish();
        out.write(data.data(), block.size);

        for_each_match([&](uint64_t from, uint64_t to, uint64_t length) {
            if (to >= end) pending.save(to, data.data() + from, length);
        });
        pending.release_until(end);
        start = end;
    }
    if (!pending.empty()) throw Error("srep: packed data ends early, matches are left over");
}

}  // namespace

void decode_srep(const Options& options, Reader& in, Writer& out) {
    Header header;
    in.read_exact(&header, sizeof header);
    if (header.magic1 != MAGIC1 || header.magic2 != MAGIC2) throw Error("srep: not SREP data");
    Byte seed[255];                          // only for the digests
    in.read_exact(seed, header.seed_size);
    if (header.digest_kind != NO_DIGEST) fprintf(stderr, "codecs: warning: srep checksums are not verified\n");
    switch (header.version) {
        case 1: return decode_format1(options, header, in, out);
        case 2: return decode_format2(options, header, in, out);
        case 3: return decode_format3(options, header, in, out);
        default: throw Error("srep: unsupported format version " + std::to_string(header.version));
    }
}
