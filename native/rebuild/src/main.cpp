// Native stand-ins for the installer's helper programs. rebuild.py runs them in order.
#include "ops.h"

#include <cerrno>
#include <cstring>
#include <iostream>

File openFile(const std::string &path, const char *mode)
{
    File f(fopen(path.c_str(), mode));
    if (!f)
        throw Error(path + ": " + strerror(errno));
    return f;
}

uint64_t fileSize(FILE *f)
{
    if (fseeko(f, 0, SEEK_END))
        throw Error(std::string("cannot seek: ") + strerror(errno));
    const off_t size = ftello(f);
    rewind(f);
    return uint64_t(size);
}

void writeAll(FILE *f, const void *data, size_t size)
{
    if (size && fwrite(data, 1, size, f) != size)
        throw Error(std::string("cannot write: ") + strerror(errno));
}

void finish(File file, const std::string &path)
{
    if (fclose(file.release()))
        throw Error(path + ": " + strerror(errno));
}

int main(int argc, char **argv)
{
    const std::vector<std::string> args(argv + 1, argv + argc);
    const std::string op = args.empty() ? "" : args[0];
    try {
        if (op == "ogg2fsb" && args.size() == 3)
            oggToFsb(args[1], args[2]);
        else if (op == "hdiff" && args.size() >= 4)
            applyHdiff(args[1], args[2], {args.begin() + 3, args.end()});
        else if (op == "lzma" && args.size() >= 3)
            encodeLzma(args[args.size() - 2], args.back(), {args.begin() + 1, args.end() - 2});
        else {
            std::cerr << "usage: repack-rebuild ogg2fsb IN OUT\n"
                         "       repack-rebuild hdiff DIFF OUT OLD...\n"
                         "       repack-rebuild lzma [-dN -fbN -lcN -lpN -pbN] IN OUT\n";
            return 2;
        }
    } catch (const std::exception &e) {
        std::cerr << "repack-rebuild: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
