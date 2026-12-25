// "pref" codec: Precomp files (PCF), restored by the original program, which is built next to
// this one (see ../CMakeLists.txt). It needs seekable files and keeps its own temporary files in
// the current folder, so it runs in a private one. It checks only the file header: damaged or
// truncated input can give wrong output and exit code 0.
#include "decoders.h"
#include "process.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& parent) {
        std::string name = parent + "/codecs-XXXXXX";
        if (!mkdtemp(name.data()))
            throw Error("pref: cannot create a folder in " + parent + ": " + std::system_category().message(errno));
        path = fs::absolute(name);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

}  // namespace

void decode_precomp(const Options& options, Reader& in, Writer& out) {
    if (options.tmp_dir.empty()) throw Error("pref: needs temporary files; pass --tmp DIR");
    fs::path program = fs::read_symlink("/proc/self/exe").replace_filename("precomp");
    if (!fs::exists(program)) throw Error("pref: " + program.string() + " is missing (built without PRECOMP?)");

    TempDir dir(options.tmp_dir);
    Buffer chunk(1 << 20);
    std::ofstream packed(dir.path / "packed", std::ios::binary);
    while (size_t n = in.read(chunk.data(), chunk.size())) packed.write(reinterpret_cast<char*>(chunk.data()), n);
    packed.close();
    if (!packed) throw Error("pref: cannot write to " + dir.path.string());

    run_command({program, "-ounpacked", "-r", "packed"}, dir.path);

    std::ifstream unpacked(dir.path / "unpacked", std::ios::binary);
    if (!unpacked) throw Error("pref: precomp made no output");
    while (unpacked.read(reinterpret_cast<char*>(chunk.data()), chunk.size()), unpacked.gcount())
        out.write(chunk.data(), unpacked.gcount());
    if (unpacked.bad()) throw Error("pref: cannot read from " + dir.path.string());
}
