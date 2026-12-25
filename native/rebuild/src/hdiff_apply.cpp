// Applies an HDiffPatch "HDIFF13" patch with HDiffPatch's own library.
#include "ops.h"

#include <algorithm>
#include <patch.h>

namespace {

constexpr size_t kCache = 64 << 20;

struct Input {
    struct Part {
        File file;
        uint64_t begin, end;
    };
    std::vector<Part> parts;
    uint64_t size = 0;

    explicit Input(const std::vector<std::string> &paths)
    {
        for (const std::string &path : paths) {
            File f = openFile(path, "rb");
            const uint64_t length = fileSize(f.get());
            parts.push_back({std::move(f), size, size + length});
            size += length;
        }
    }

    hpatch_TStreamInput stream() { return {this, size, read}; }

    static long read(void *self, hpatch_StreamPos_t pos, unsigned char *out, unsigned char *outEnd)
    {
        const long wanted = long(outEnd - out);
        for (Part &part : static_cast<Input *>(self)->parts) {
            if (out == outEnd)
                break;
            if (pos >= part.end)
                continue;
            const size_t n = std::min<uint64_t>(uint64_t(outEnd - out), part.end - pos);
            if (fseeko(part.file.get(), off_t(pos - part.begin), SEEK_SET)
                || fread(out, 1, n, part.file.get()) != n)
                return -1;
            out += n;
            pos += n;
        }
        return out == outEnd ? wanted : -1;
    }
};

long writeOut(void *file, hpatch_StreamPos_t, const unsigned char *data, const unsigned char *end)
{
    const size_t size = size_t(end - data);  // the library writes strictly in order
    return fwrite(data, 1, size, static_cast<FILE *>(file)) == size ? long(size) : -1;
}

}  // namespace

void applyHdiff(const std::string &diffPath, const std::string &out, const std::vector<std::string> &olds)
{
    Input diff({diffPath}), old(olds);
    const hpatch_TStreamInput diffStream = diff.stream(), oldStream = old.stream();
    hpatch_compressedDiffInfo info;
    if (!getCompressedDiffInfo(&info, &diffStream))
        throw Error(diffPath + ": not an HDIFF13 patch");
    if (info.compressedCount)
        throw Error(diffPath + ": patch compressed with " + info.compressType + " is not supported");
    if (info.oldDataSize != old.size)
        throw Error(diffPath + ": patch is for " + std::to_string(info.oldDataSize)
                    + " bytes of old data, but there are " + std::to_string(old.size));

    File file = openFile(out, "wb");
    const hpatch_TStreamOutput newStream{file.get(), info.newDataSize, writeOut};
    std::vector<unsigned char> cache(kCache);
    if (!patch_decompress_with_cache(&newStream, &oldStream, &diffStream, nullptr,
                                     cache.data(), cache.data() + cache.size()))
        throw Error(diffPath + ": damaged patch, or a read or write failed");
    finish(std::move(file), out);
}
