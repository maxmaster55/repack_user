#include "io.h"

#include <algorithm>
#include <charconv>

void Reader::read_exact(void* data, size_t size) {
    if (read(data, size) != size) throw Error("packed data ends early");
}

uint32_t Reader::u32() {
    uint32_t value;
    read_exact(&value, sizeof value);
    return value;
}

bool Reader::u32_or_end(uint32_t& value) {
    size_t got = read(&value, sizeof value);
    if (got && got != sizeof value) throw Error("packed data ends early");
    return got != 0;
}

size_t MemoryReader::read(void* data, size_t size) {
    size = std::min(size, left_);
    if (size) std::memcpy(data, pos_, size);
    pos_ += size;
    left_ -= size;
    return size;
}

void MemoryWriter::write(const void* data, size_t size) {
    if (size > left_) throw Error("block unpacks to more than its declared size");
    if (size) std::memcpy(pos_, data, size);
    pos_ += size;
    left_ -= size;
}

std::vector<std::string> split_spec(const std::string& spec) {
    std::vector<std::string> parts;
    for (size_t at = 0;;) {
        size_t colon = spec.find(':', at);
        parts.push_back(spec.substr(at, colon - at));
        if (colon == std::string::npos) return parts;
        at = colon + 1;
    }
}

bool parse_size(const std::string& text, uint64_t& bytes) {
    uint64_t n;
    const char* end = text.data() + text.size();
    auto [p, bad] = std::from_chars(text.data(), end, n);
    if (bad != std::errc() || p == text.data()) return false;
    std::string unit(p, end);
    int shift;
    if (unit == "b") shift = 0;
    else if (unit == "k" || unit == "kb") shift = 10;
    else if (unit == "m" || unit == "mb") shift = 20;
    else if (unit == "g" || unit == "gb") shift = 30;
    else if (unit.empty() && n < 63) { bytes = uint64_t(1) << n; return true; }
    else return false;
    if (n > (UINT64_MAX >> 1 >> shift)) return false;
    bytes = n << shift;
    return true;
}
