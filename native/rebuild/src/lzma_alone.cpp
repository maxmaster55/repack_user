// Same output as `lzma.exe e` of LZMA SDK 19.00, which the installer uses to recompress Unity
// bundles. Other LZMA encoders give valid but different data that the next patch step rejects.
#include "ops.h"

#include <Alloc.h>
#include <LzmaEnc.h>

namespace {

struct InStream : ISeqInStream {
    FILE *file;
};
struct OutStream : ISeqOutStream {
    FILE *file;
};

SRes readIn(const ISeqInStream *self, void *buffer, size_t *size)
{
    FILE *f = static_cast<const InStream *>(self)->file;
    *size = fread(buffer, 1, *size, f);
    return ferror(f) ? SZ_ERROR_READ : SZ_OK;
}

size_t writeOut(const ISeqOutStream *self, const void *data, size_t size)
{
    return fwrite(data, 1, size, static_cast<const OutStream *>(self)->file);
}

CLzmaEncProps parse(const std::vector<std::string> &switches)
{
    CLzmaEncProps props;
    LzmaEncProps_Init(&props);
    props.fb = 128;            // default of lzma.exe, which differs from the library's
    props.numThreads = 1;
    for (const std::string &s : switches) {
        const size_t digits = s.find_first_of("0123456789");
        const std::string name = s.substr(0, digits);
        const int value = digits == std::string::npos ? -1 : std::stoi(s.substr(digits));
        if (name == "-d" && value >= 0 && value <= 30)
            props.dictSize = 1u << value;
        else if (name == "-fb" && value >= 0)
            props.fb = value;
        else if (name == "-lc" && value >= 0)
            props.lc = value;
        else if (name == "-lp" && value >= 0)
            props.lp = value;
        else if (name == "-pb" && value >= 0)
            props.pb = value;
        else
            throw Error("unsupported LZMA switch " + s);
    }
    if (!props.dictSize)
        throw Error("LZMA dictionary size (-dN) is required");
    return props;
}

void check(SRes result)
{
    if (result != SZ_OK)
        throw Error("LZMA encoder failed with code " + std::to_string(result));
}

}  // namespace

void encodeLzma(const std::string &in, const std::string &out, const std::vector<std::string> &switches)
{
    const CLzmaEncProps props = parse(switches);
    const File input = openFile(in, "rb");
    const uint64_t size = fileSize(input.get());
    File output = openFile(out, "wb");

    const std::unique_ptr<void, void (*)(void *)> encoder(LzmaEnc_Create(&g_Alloc), [](void *p) {
        LzmaEnc_Destroy(p, &g_Alloc, &g_BigAlloc);
    });
    if (!encoder)
        throw Error("out of memory");
    check(LzmaEnc_SetProps(encoder.get(), &props));
    Byte header[LZMA_PROPS_SIZE + 8];
    SizeT propsSize = LZMA_PROPS_SIZE;
    check(LzmaEnc_WriteProperties(encoder.get(), header, &propsSize));
    for (int i = 0; i < 8; ++i)
        header[LZMA_PROPS_SIZE + i] = Byte(size >> (8 * i));
    writeAll(output.get(), header, sizeof header);

    InStream source{{readIn}, input.get()};
    OutStream sink{{writeOut}, output.get()};
    check(LzmaEnc_Encode(encoder.get(), &sink, &source, nullptr, &g_Alloc, &g_BigAlloc));
    finish(std::move(output), out);
}
