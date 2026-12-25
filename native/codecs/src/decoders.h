// One entry point per codec. All of them read the packed stream to its end and throw Error
// on corrupt data. `spec` is the codec string from the archive, already split at ':'.
#pragma once

#include "io.h"

struct Options {
    std::vector<std::string> inner;    // command that decodes one 4x4 block, stdin to stdout
    std::string tmp_dir;               // for data that does not fit in memory (srep) or needs files (pref)
    uint64_t memory = uint64_t(1) << 30;
    unsigned threads = 0;              // 0: one per CPU
};

using Spec = std::vector<std::string>;

void decode_delta(Reader& in, Writer& out);
void decode_dispack(const Spec& spec, Reader& in, Writer& out);
void decode_tornado(Reader& in, Writer& out);
void decode_srep(const Options& options, Reader& in, Writer& out);
void decode_4x4(const Spec& spec, const Options& options, Reader& in, Writer& out);
void decode_precomp(const Options& options, Reader& in, Writer& out);
void decode_xtool(const Options& options, Reader& in, Writer& out);

// Runs the decoder named by spec[0]; throws for unknown names.
void decode(const Spec& spec, const Options& options, Reader& in, Writer& out);
