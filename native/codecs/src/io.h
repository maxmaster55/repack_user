// Byte streams, errors and small parsing helpers shared by all decoders.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

static_assert(std::endian::native == std::endian::little, "all formats here are little-endian");

using Byte = unsigned char;

// Thrown for corrupt input, bad arguments and I/O failures; main() prints it and exits non-zero.
struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Reader {
public:
    virtual ~Reader() = default;
    // Up to `size` bytes; fewer (possibly 0) only at the end of the stream.
    virtual size_t read(void* data, size_t size) = 0;

    void read_exact(void* data, size_t size);
    uint32_t u32();
    // False at a clean end of stream; throws if the stream ends inside the number.
    bool u32_or_end(uint32_t& value);
};

class Writer {
public:
    virtual ~Writer() = default;
    virtual void write(const void* data, size_t size) = 0;
};

class MemoryReader : public Reader {
public:
    MemoryReader(const Byte* data, size_t size) : pos_(data), left_(size) {}
    size_t read(void* data, size_t size) override;
    size_t left() const { return left_; }

private:
    const Byte* pos_;
    size_t left_;
};

// Fails instead of growing: the caller always knows how much to expect.
class MemoryWriter : public Writer {
public:
    MemoryWriter(Byte* data, size_t size) : pos_(data), left_(size) {}
    void write(const void* data, size_t size) override;
    size_t left() const { return left_; }

private:
    Byte* pos_;
    size_t left_;
};

// Uninitialised heap block, so large buffers cost nothing until they are used.
class Buffer {
public:
    Buffer() = default;
    explicit Buffer(size_t size) : data_(std::make_unique_for_overwrite<Byte[]>(size)), size_(size) {}
    Byte* data() { return data_.get(); }
    size_t size() const { return size_; }
    Byte* end() { return data_.get() + size_; }
    // Contents are lost when it has to grow.
    void reserve(size_t size) {
        if (size > size_) {
            *this = Buffer();
            *this = Buffer(size);
        }
    }

private:
    std::unique_ptr<Byte[]> data_;
    size_t size_ = 0;
};

template <class T>
T load(const void* p) {
    T value;
    std::memcpy(&value, p, sizeof value);
    return value;
}

template <class T>
void store(void* p, T value) {
    std::memcpy(p, &value, sizeof value);
}

// Splits "a:b:c".
std::vector<std::string> split_spec(const std::string& spec);

// Parses "8mb", "64k", "100b"; a plain number is taken as a power of two, as FreeArc does.
bool parse_size(const std::string& text, uint64_t& bytes);
