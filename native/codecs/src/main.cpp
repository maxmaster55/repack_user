// codecs CODEC_SPEC [options] <packed >unpacked       See ../README.md
#include "decoders.h"

#include <atomic>
#include <cerrno>
#include <charconv>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <mutex>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace {

constexpr char USAGE[] =
    "usage: codecs CODEC_SPEC [--tmp DIR] [--mem MB] [--threads N] [--inner CMD ARG...] <packed >unpacked\n"
    "codecs: delta, dispack070, tor, srep, 4x4, pref, xt3u\n";

class FileReader : public Reader {
public:
    size_t read(void* data, size_t size) override {
        size_t done = 0;
        while (done < size) {
            ssize_t n = ::read(STDIN_FILENO, static_cast<Byte*>(data) + done, size - done);
            if (n == 0) break;
            if (n > 0) done += n;
            else if (errno != EINTR) throw Error("cannot read input: " + std::system_category().message(errno));
        }
        return done;
    }
};

class FileWriter : public Writer {
public:
    std::atomic<uint64_t> written = 0;

    void write(const void* data, size_t size) override {
        auto p = static_cast<const Byte*>(data);
        while (size) {
            ssize_t n = ::write(STDOUT_FILENO, p, size);
            if (n < 0) {
                if (errno == EINTR) continue;
                throw Error("cannot write output: " + std::system_category().message(errno));
            }
            p += n, size -= n;
            written += n;
        }
    }
};

// Prints "progress <bytes written>" once a second and at the end.
class Progress {
public:
    explicit Progress(const FileWriter& out) : out_(out), thread_([this] { run(); }) {}
    ~Progress() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        changed_.notify_one();
        thread_.join();
    }

private:
    void run() {
        std::unique_lock lock(mutex_);
        while (!changed_.wait_for(lock, std::chrono::seconds(1), [this] { return stop_; })) print();
        print();
    }
    void print() { fprintf(stderr, "progress %llu\n", static_cast<unsigned long long>(out_.written)); }

    const FileWriter& out_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool stop_ = false;
    std::thread thread_;                     // last, so that it starts after the rest is ready
};

struct UsageError : Error {
    using Error::Error;
};

uint64_t parse_number(const std::string& option, const std::string& text, uint64_t max) {
    uint64_t n = 0;
    const char* end = text.data() + text.size();
    auto [p, bad] = std::from_chars(text.data(), end, n);
    if (bad != std::errc() || p != end || n < 1 || n > max) throw UsageError("bad value for " + option + ": " + text);
    return n;
}

Options parse_options(const std::vector<std::string>& args) {
    Options options;
    for (size_t i = 1; i < args.size(); i++) {
        const std::string& arg = args[i];
        if (i + 1 == args.size()) throw UsageError("unknown option or missing value: " + arg);
        if (arg == "--inner") {
            options.inner.assign(args.begin() + i + 1, args.end());
            break;
        }
        const std::string& value = args[++i];
        if (arg == "--tmp") options.tmp_dir = value;
        else if (arg == "--mem") options.memory = parse_number(arg, value, 1 << 20) << 20;
        else if (arg == "--threads") options.threads = parse_number(arg, value, 1024);
        else throw UsageError("unknown option: " + arg);
    }
    return options;
}

}  // namespace

void decode(const Spec& spec, const Options& options, Reader& in, Writer& out) {
    const std::string& name = spec[0];
    if (name == "delta") decode_delta(in, out);
    else if (name == "dispack070" || name == "dispack") decode_dispack(spec, in, out);
    else if (name == "tor") decode_tornado(in, out);
    else if (name == "srep") decode_srep(options, in, out);
    else if (name == "4x4") decode_4x4(spec, options, in, out);
    else if (name == "pref" || name == "precomp") decode_precomp(options, in, out);
    else if (name == "xt3u") decode_xtool(options, in, out);
    else throw UsageError("no decoder for " + name);
}

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);                // report it as a write error instead
    std::vector<std::string> args(argv + 1, argv + argc);
    try {
        if (args.empty()) throw UsageError("no codec given");
        Options options = parse_options(args);
        FileReader in;
        FileWriter out;
        Progress progress(out);
        decode(split_spec(args[0]), options, in, out);
        return 0;
    } catch (const UsageError& e) {
        fprintf(stderr, "codecs: %s\n%s", e.what(), USAGE);
        return 2;
    } catch (const std::bad_alloc&) {
        fprintf(stderr, "codecs: out of memory\n");
    } catch (const std::exception& e) {
        fprintf(stderr, "codecs: %s\n", e.what());
    }
    return 1;
}
