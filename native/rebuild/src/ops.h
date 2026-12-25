#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct CloseFile {
    void operator()(FILE *f) const { fclose(f); }
};
using File = std::unique_ptr<FILE, CloseFile>;

File openFile(const std::string &path, const char *mode);
uint64_t fileSize(FILE *f);                                  // leaves the position at 0
void writeAll(FILE *f, const void *data, size_t size);
void finish(File file, const std::string &path);             // reports write errors held back until close

// Wrap one Ogg Vorbis file as a single-sample FMOD FSB5 bank (the installer's fsb.exe).
void oggToFsb(const std::string &in, const std::string &out);

// Apply an uncompressed HDIFF13 patch. `olds` are read as if joined into one file.
void applyHdiff(const std::string &diff, const std::string &out, const std::vector<std::string> &olds);

// `lzma.exe e` from LZMA SDK 19.00; `switches` are its command-line switches.
void encodeLzma(const std::string &in, const std::string &out, const std::vector<std::string> &switches);
