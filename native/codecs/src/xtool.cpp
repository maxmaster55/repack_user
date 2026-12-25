// Streams made by xtool ("XTL0"), as used for Unity bundles: LZ4 blocks were stored unpacked, so
// they are packed again here. That only gives the original bytes with the LZ4 release the game
// was made with, 1.8.3. Written from the MIT-licensed xtool sources, see ../THIRD_PARTY.md.
//
// Layout: magic, depth, method, resources, dedup mode, outer compression; then blocks of:
// resources, stream count (END: no more), size of all streams, stream headers, streams, and the
// count + 1 literal pieces that surround them, each with its size. All numbers are 32 bit except
// the size of all streams (64) and the method and resource name lengths (8).
#include "decoders.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>

#include <lz4.h>
#include <lz4hc.h>

namespace {

constexpr uint32_t MAGIC = 0x304C5458;        // "XTL0"
constexpr uint32_t END = 0x80000000;
constexpr uint32_t NO_DEDUP = uint32_t(-2);
constexpr uint32_t MAX_STREAMS = 1 << 20;
constexpr uint32_t MAX_PIECE = 1 << 30;
constexpr uint8_t LZ4_FAMILY = 7;             // number of the LZ4 codecs in stream headers
constexpr uint32_t LZ4HC = 1;                 // low three bits of the option field
constexpr size_t BATCH = 64 << 20;            // restore this much at a time

#pragma pack(push, 1)
struct StreamHeader {
    uint8_t kind;                             // 0: plain; else nested, duplicate or patched
    uint32_t original_size, stored_size;
    uint32_t resource;
    uint8_t codec;
    uint32_t option;                          // bits 0-2: codec, 3-6: level, the rest: variants
};
#pragma pack(pop)
static_assert(sizeof(StreamHeader) == 18);

struct Piece {
    Buffer data;
    uint32_t packed_size = 0;                 // 0: literal data
    int level = 0;
};

uint32_t limited(uint32_t value, uint32_t max) {
    if (value > max) throw Error("xtool: corrupt size or count");
    return value;
}

Buffer read_buffer(Reader& in, uint32_t size) {
    Buffer data(limited(size, MAX_PIECE));
    in.read_exact(data.data(), size);
    return data;
}

std::string read_name(Reader& in) {
    uint8_t size;
    in.read_exact(&size, 1);
    std::string name(size, '\0');
    in.read_exact(name.data(), size);
    return name;
}

// Data for the encryption codecs, which are not supported; LZ4 never uses it
void skip_resources(Reader& in) {
    for (uint32_t n = limited(in.u32(), 1024); n; n--) {
        read_name(in);
        read_buffer(in, in.u32());
    }
}

void restore(Piece& piece) {
    int bound = LZ4_compressBound(int(piece.data.size()));
    Buffer packed(bound);
    int size = LZ4_compress_HC(reinterpret_cast<const char*>(piece.data.data()),
                               reinterpret_cast<char*>(packed.data()), int(piece.data.size()), bound, piece.level);
    if (size < 0 || uint32_t(size) != piece.packed_size) throw Error("xtool: LZ4 block was not reproduced");
    piece.data = std::move(packed);
}

void restore_all(std::vector<Piece>& pieces, unsigned threads) {
    std::atomic<size_t> next = 0;
    std::mutex mutex;
    std::exception_ptr error;
    auto work = [&] {
        try {
            for (size_t i; (i = next++) < pieces.size();)
                if (pieces[i].packed_size) restore(pieces[i]);
        } catch (...) {
            next = pieces.size();
            std::lock_guard lock(mutex);
            error = std::current_exception();
        }
    };
    {
        std::vector<std::jthread> workers;
        for (unsigned i = 0; i < threads; i++) workers.emplace_back(work);
    }
    if (error) std::rethrow_exception(error);
}

// Appends one block in output order; returns how much was read.
size_t read_block(Reader& in, uint32_t count, std::vector<Piece>& pieces) {
    uint64_t total;
    in.read_exact(&total, sizeof total);
    std::vector<StreamHeader> headers(limited(count, MAX_STREAMS));
    in.read_exact(headers.data(), headers.size() * sizeof(StreamHeader));

    size_t first = pieces.size(), read = 0;
    pieces.resize(first + 2 * headers.size() + 1);       // literal, stream, literal, ...
    for (size_t i = 0; i < headers.size(); i++) {
        const StreamHeader& h = headers[i];
        if (h.kind || h.codec != LZ4_FAMILY || (h.option & 7) != LZ4HC || h.option >> 7 || !h.original_size)
            throw Error("xtool: unsupported kind of stream");
        Piece& piece = pieces[first + 2 * i + 1];
        piece.data = read_buffer(in, h.stored_size);
        piece.packed_size = h.original_size;
        piece.level = h.option >> 3 & 15;
        read += h.stored_size;
    }
    if (read != total) throw Error("xtool: corrupt block header");
    for (size_t i = first; i < pieces.size(); i += 2) {
        pieces[i].data = read_buffer(in, in.u32());
        read += pieces[i].data.size();
    }
    return read;
}

}  // namespace

void decode_xtool(const Options& options, Reader& in, Writer& out) {
    if (in.u32() != MAGIC) throw Error("xtool: not an XTL0 stream");
    in.u32();                                 // depth, for nested streams
    read_name(in);                            // method; every stream header repeats it
    skip_resources(in);
    uint8_t compression;
    bool dedup = in.u32() != NO_DEDUP;
    in.read_exact(&compression, 1);
    if (dedup || compression) throw Error("xtool: deduplication and outer compression are not supported");

    unsigned threads = options.threads ? options.threads : std::max(1u, std::thread::hardware_concurrency());
    for (bool more = true; more;) {
        std::vector<Piece> pieces;
        for (size_t size = 0; size < BATCH;) {
            skip_resources(in);
            uint32_t count = in.u32();
            if (count == END) {
                more = false;
                break;
            }
            size += read_block(in, count, pieces);
        }
        restore_all(pieces, threads);
        for (Piece& piece : pieces) out.write(piece.data.data(), piece.packed_size ? piece.packed_size : piece.data.size());
    }
    Byte extra;
    if (in.read(&extra, 1)) throw Error("xtool: data after the end");
}
