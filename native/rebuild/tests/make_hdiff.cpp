// Makes an uncompressed HDIFF13 patch for the tests: make-hdiff OLD NEW DIFF
#include <diff.h>

#include <fstream>
#include <iterator>

static std::vector<unsigned char> read(const char *path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    const auto old = read(argv[1]), now = read(argv[2]);
    std::vector<unsigned char> diff;
    create_compressed_diff(now.data(), now.data() + now.size(), old.data(), old.data() + old.size(), diff);
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<char *>(diff.data()), long(diff.size()));
}
