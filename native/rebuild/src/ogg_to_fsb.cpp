// The repack stores FMOD banks as Ogg so they compress better. This drops the Ogg framing again
// and writes the FSB5 layout the installer's tool writes. Chained streams end up in one sample,
// described by the last stream's headers, as in the original.
#include "ops.h"

#include <cstring>
#include <ogg/ogg.h>
#include <zlib.h>

namespace {

constexpr long kReadSize = 4096;  // also decides when trailing data counts as an error
constexpr size_t kFileHeader = 0x3c;

struct Format {
    unsigned channels = 0;
    uint32_t rate = 0;
    uint32_t setupCrc = 0;   // FMOD finds the codebooks by the CRC of the Vorbis setup header
};

struct Seek {
    uint32_t sample, offset;
};

void put(std::vector<uint8_t> &out, uint64_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out.push_back(uint8_t(value >> (8 * i)));
}

uint32_t chunkHeader(uint32_t type, uint32_t size, bool more)
{
    return type << 25 | (size & 0xffffff) << 1 | uint32_t(more);
}

unsigned rateIndex(uint32_t rate)
{
    switch (rate) {
    case 8000: return 1;
    case 11000: return 2;
    case 11025: return 3;
    case 16000: return 4;
    case 22050: return 5;
    case 24000: return 6;
    case 32000: return 7;
    case 44100: return 8;
    case 48000: return 9;
    default: return 0;       // stored in a chunk of its own
    }
}

struct Ogg {
    ogg_sync_state sync;
    ogg_stream_state stream;

    Ogg() { ogg_sync_init(&sync); ogg_stream_init(&stream, 0); }
    ~Ogg() { ogg_stream_clear(&stream); ogg_sync_clear(&sync); }
    Ogg(const Ogg &) = delete;
    Ogg &operator=(const Ogg &) = delete;

    long fill(FILE *in)
    {
        char *buffer = ogg_sync_buffer(&sync, kReadSize);
        if (!buffer)
            throw Error("out of memory");
        const size_t got = fread(buffer, 1, kReadSize, in);
        if (ferror(in))
            throw Error("read error");
        ogg_sync_wrote(&sync, long(got));
        return long(got);
    }
};

void readIdentification(const ogg_packet &p, Format &format)
{
    if (p.bytes < 30 || p.packet[0] != 1 || memcmp(p.packet + 1, "vorbis", 6))
        throw Error("Ogg stream is not Vorbis");
    format.channels = p.packet[11];
    format.rate = uint32_t(p.packet[12]) | uint32_t(p.packet[13]) << 8
        | uint32_t(p.packet[14]) << 16 | uint32_t(p.packet[15]) << 24;
}

// Calls onPacket for every audio packet of the file.
template <typename F>
Format walk(const std::string &path, F onPacket)
{
    const File in = openFile(path, "rb");
    Ogg ogg;
    ogg_page page;
    ogg_packet packet;
    Format format;
    for (;;) {
        const long got = ogg.fill(in.get());
        if (ogg_sync_pageout(&ogg.sync, &page) != 1) {
            if (got == kReadSize)
                throw Error(path + ": not an Ogg file, or extra data after the end");
            if (!format.channels)
                throw Error(path + ": empty or cut short");
            return format;
        }
        ogg_stream_reset_serialno(&ogg.stream, ogg_page_serialno(&page));
        if (ogg_stream_pagein(&ogg.stream, &page) < 0
            || ogg_stream_packetout(&ogg.stream, &packet) != 1)
            throw Error(path + ": bad first Ogg page");
        readIdentification(packet, format);

        for (int headers = 0; headers < 2;) {
            const int result = ogg_sync_pageout(&ogg.sync, &page);
            if (!result && !ogg.fill(in.get()))
                throw Error(path + ": ends inside the Vorbis headers");
            if (result != 1)
                continue;
            ogg_stream_pagein(&ogg.stream, &page);
            while (headers < 2) {
                const int result = ogg_stream_packetout(&ogg.stream, &packet);
                if (result < 0)
                    throw Error(path + ": damaged Vorbis header");
                if (!result)
                    break;
                if (++headers == 2)
                    format.setupCrc = uint32_t(crc32(0, packet.packet, uInt(packet.bytes)));
            }
        }

        for (bool end = false; !end;) {
            const int result = ogg_sync_pageout(&ogg.sync, &page);
            if (!result)
                end = !ogg.fill(in.get());
            if (result != 1)
                continue;    // skips damaged data like the original; the MD5 list catches it
            ogg_stream_pagein(&ogg.stream, &page);
            while (const int gotPacket = ogg_stream_packetout(&ogg.stream, &packet))
                if (gotPacket > 0)
                    onPacket(packet);
            end = ogg_page_eos(&page);
        }
    }
}

std::vector<uint8_t> sampleHeader(const Format &format, const std::vector<Seek> &seeks,
                                  uint32_t samples)
{
    const unsigned index = rateIndex(format.rate);
    const bool channelChunk = format.channels != 1 && format.channels != 2;
    std::vector<uint8_t> out;
    // bit 0: chunks follow, 1-4: rate, 5: stereo, 6-33: data offset, 34-63: length in samples
    put(out, 1u | index << 1 | unsigned(format.channels == 2) << 5 | uint64_t(samples) << 34, 8);
    if (channelChunk) {
        put(out, chunkHeader(1, 1, true), 4);
        put(out, format.channels, 1);
    }
    if (!index) {
        put(out, chunkHeader(2, 4, true), 4);
        put(out, format.rate, 4);
    }
    put(out, chunkHeader(11, uint32_t(seeks.size() + 1) * 8, false), 4);
    put(out, format.setupCrc, 4);
    put(out, seeks.size() * 8, 4);
    for (const Seek &s : seeks) {
        put(out, s.sample, 4);
        put(out, s.offset, 4);
    }
    out.resize(out.size() + 16 - (kFileHeader + out.size()) % 16);  // always 1 to 16 bytes
    return out;
}

}  // namespace

void oggToFsb(const std::string &in, const std::string &out)
{
    // The header holds totals and a seek table, so read the packets once for it and once to copy.
    std::vector<Seek> seeks;
    uint64_t dataSize = 0;
    int32_t lastSample = 0;
    const Format format = walk(in, [&](const ogg_packet &p) {
        if (p.bytes > 0xffff)
            throw Error(in + ": packet too large for FSB5");
        if (p.granulepos != -1) {
            seeks.push_back({uint32_t(p.granulepos), uint32_t(dataSize)});
            if (p.granulepos > lastSample)
                lastSample = int32_t(p.granulepos);
        }
        dataSize += uint64_t(p.bytes) + 2;
    });
    if (dataSize > INT32_MAX - 32 || (seeks.size() + 1) * 8 >= 1u << 24)
        throw Error(in + ": too large for one FSB5 sample");
    const size_t padding = 32 - dataSize % 32;  // always 1 to 32 bytes

    const std::vector<uint8_t> sample = sampleHeader(format, seeks, uint32_t(lastSample));
    std::vector<uint8_t> header{'F', 'S', 'B', '5'};
    put(header, 1, 4);                         // version
    put(header, 1, 4);                         // samples
    put(header, sample.size(), 4);
    put(header, 0, 4);                         // name table
    put(header, dataSize + padding, 4);
    put(header, 15, 4);                        // Vorbis
    put(header, 1, 1);
    header.resize(kFileHeader);

    File file = openFile(out, "wb");
    writeAll(file.get(), header.data(), header.size());
    writeAll(file.get(), sample.data(), sample.size());
    walk(in, [&](const ogg_packet &p) {
        const uint8_t size[2] = {uint8_t(p.bytes), uint8_t(p.bytes >> 8)};
        writeAll(file.get(), size, 2);
        writeAll(file.get(), p.packet, size_t(p.bytes));
    });
    const uint8_t zeros[32] = {};
    writeAll(file.get(), zeros, padding);
    finish(std::move(file), out);
}
