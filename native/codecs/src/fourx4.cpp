// The "4x4" container of FreeArc (Compression/4x4/C_4x4.cpp, see ../THIRD_PARTY.md): data split
// into blocks that were packed independently, so they are unpacked in parallel here.
//
// Layout: version (0), then blocks of: unpacked size (-1: stored as is), packed size, data.
#include "decoders.h"
#include "process.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>

namespace {

constexpr uint32_t STORED = UINT32_MAX;
constexpr uint32_t MAX_BLOCK = 1 << 30;

// Inner codec: the parameters after 4x4's own ones, which contain a digit in the first two places
Spec inner_spec(const Spec& spec) {
    for (size_t i = 1; i < spec.size(); i++) {
        auto digit = [&](size_t at) { return at < spec[i].size() && isdigit(static_cast<unsigned char>(spec[i][at])); };
        if (!digit(0) && !digit(1)) return Spec(spec.begin() + i, spec.end());
    }
    return {"tor", "3", "1mb"};              // FreeArc's default
}

struct Job {
    Buffer packed, unpacked;
    bool done = false;
    uint64_t cost;                           // memory charged for this block
};

// The calling thread reads blocks; `threads` workers unpack them; one more thread writes them
// in order. Reading waits while the blocks in flight use the allowed memory; a single block is
// always let through.
class Pipeline {
public:
    Pipeline(Spec inner, const Options& options, Writer& out)
        : inner_(std::move(inner)), options_(options), out_(out) {
        unsigned count = options.threads ? options.threads : std::max(1u, std::thread::hardware_concurrency());
        threads_.emplace_back([this] { guarded([this] { write_all(); }); });
        for (unsigned i = 0; i < count; i++) threads_.emplace_back([this] { guarded([this] { work(); }); });
    }

    // To be called exactly once.
    void run(Reader& in) {
        guarded([&] { read_all(in); });
        for (std::thread& t : threads_) t.join();
        if (error_) std::rethrow_exception(error_);
    }

private:
    using Lock = std::unique_lock<std::mutex>;

    template <class F>
    void guarded(F body) {
        try {
            body();
        } catch (...) {
            fail(std::current_exception());
        }
    }
    void fail(std::exception_ptr error) {
        Lock lock(mutex_);
        if (!failed_) error_ = error;
        failed_ = true;
        changed_.notify_all();
    }

    void read_all(Reader& in) {
        uint32_t size;
        while (in.u32_or_end(size)) {
            uint32_t packed_size = in.u32();
            bool stored = size == STORED;
            if (packed_size > MAX_BLOCK || (!stored && size > MAX_BLOCK)) throw Error("4x4: corrupt block header");
            auto job = std::make_shared<Job>();
            job->cost = stored ? packed_size : uint64_t(packed_size) + size;
            {
                Lock lock(mutex_);
                changed_.wait(lock, [&] { return failed_ || used_ == 0 || used_ + job->cost <= options_.memory; });
                if (failed_) return;
                used_ += job->cost;
            }
            Buffer data(packed_size);
            in.read_exact(data.data(), packed_size);
            Lock lock(mutex_);
            to_write_.push_back(job);
            if (stored) {
                job->unpacked = std::move(data);
                job->done = true;
            } else {
                job->packed = std::move(data);
                job->unpacked = Buffer(size);
                to_unpack_.push_back(job);
            }
            changed_.notify_all();
        }
        Lock lock(mutex_);
        finished_ = true;
        changed_.notify_all();
    }

    // Next queue item, or null when there will be no more
    template <class Ready>
    std::shared_ptr<Job> take(std::deque<std::shared_ptr<Job>>& queue, Ready ready) {
        Lock lock(mutex_);
        changed_.wait(lock, [&] { return failed_ || (queue.empty() ? finished_ : ready(*queue.front())); });
        if (failed_ || queue.empty()) return nullptr;
        auto job = queue.front();
        queue.pop_front();
        return job;
    }

    void work() {
        while (auto job = take(to_unpack_, [](Job&) { return true; })) {
            unpack(*job);
            Lock lock(mutex_);
            used_ -= job->packed.size();
            job->cost -= job->packed.size();
            job->packed = Buffer();
            job->done = true;
            changed_.notify_all();
        }
    }

    void unpack(Job& job) {
        MemoryWriter out(job.unpacked.data(), job.unpacked.size());
        if (options_.inner.empty()) {
            MemoryReader in(job.packed.data(), job.packed.size());
            decode(inner_, options_, in, out);
        } else {
            run_filter(options_.inner, job.packed.data(), job.packed.size(), out, failed_);
        }
        if (out.left()) throw Error("4x4: block unpacks to less than its declared size");
    }

    void write_all() {
        while (auto job = take(to_write_, [](Job& j) { return j.done; })) {
            out_.write(job->unpacked.data(), job->unpacked.size());
            job->unpacked = Buffer();
            Lock lock(mutex_);
            used_ -= job->cost;
            changed_.notify_all();
        }
    }

    const Spec inner_;
    const Options& options_;
    Writer& out_;

    std::mutex mutex_;                       // guards everything below
    std::condition_variable changed_;
    std::deque<std::shared_ptr<Job>> to_unpack_, to_write_;
    uint64_t used_ = 0;
    bool finished_ = false;
    std::atomic<bool> failed_ = false;       // also polled without the lock by run_filter()
    std::exception_ptr error_;
    std::vector<std::thread> threads_;
};

}  // namespace

void decode_4x4(const Spec& spec, const Options& options, Reader& in, Writer& out) {
    uint32_t version;
    if (!in.u32_or_end(version)) return;
    if (version != 0) throw Error("4x4: unknown format version");
    Spec inner = inner_spec(spec);
    if (options.inner.empty() && inner[0] == "4x4") throw Error("4x4: nested 4x4 is not supported");
    Pipeline(std::move(inner), options, out).run(in);
}
