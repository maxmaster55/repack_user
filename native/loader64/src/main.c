// loader64: runs one of two x64 Windows decoders as part of a Linux pipeline.
//
//   loader64 rzs|rzwb|magic2 --exe PROGRAM [--threads N] [--memory BYTES] <packed >decoded
//
// The program is mapped into this process and its imports are connected to our own
// versions of the Windows functions it needs. It sees no files, folders or network
// except what files.c offers. That is no security boundary: its code runs with our
// rights, so run the loader in a sandbox. LOADER64_TRACE=1 logs the calls.

#include <errno.h>
#include <getopt.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "files.h"
#include "magic2.h"
#include "msvcrt.h"
#include "pe.h"
#include "runtime.h"
#include "system.h"
#include "threads.h"

static const char usage[] =
    "usage: loader64 rzs|rzwb|magic2 --exe PROGRAM [--threads N] [--memory BYTES] "
    "<packed-block >decoded\n";

static char *razor_arguments[] = {"", "e", "-y", ARCHIVE_NAME, "*", NULL};

static struct {
    bool size_known;
    u64 size; // what the archive should unpack to
} razor;

// A Razor archive written to a pipe. The 16 bytes before it hold the unpacked size
// and, less 3 bytes, the archive's length.
static void prepare_rzs(void)
{
    enum { UNCOUNTED = 3 };
    u64 sizes[2];
    input_expect(sizes, sizeof sizes, "the block header");
    if (sizes[1] > INT64_MAX - UNCOUNTED)
        die("the block header is damaged");
    razor.size_known = true;
    razor.size = sizes[0];
    files_set_archive(FILE_SEQUENTIAL, -1, sizes[1] + UNCOUNTED);
}

// An ordinary Razor archive, read out of order, so it is first copied to a scratch
// file. The 4 bytes before it hold the low half of the whole block's size.
static void prepare_rzwb(void)
{
    u32 block_size;
    input_expect(&block_size, sizeof block_size, "the block header");
    int fd = files_open_scratch();
    u64 size = 0;
    for (;;) {
        static u8 buffer[1 << 20];
        size_t got = input_read(buffer, sizeof buffer);
        for (size_t done = 0; done < got;) {
            ssize_t put = write(fd, buffer + done, got - done);
            if (put < 0 && errno != EINTR)
                die("cannot write a scratch file: %s", strerror(errno));
            done += put > 0 ? put : 0;
        }
        size += got;
        if (got < sizeof buffer)
            break;
    }
    if ((u32)(size + sizeof block_size) != block_size)
        die("the packed data is incomplete: %llu bytes, which do not match the header",
            (unsigned long long)(size + sizeof block_size));
    files_set_archive(FILE_SEEKABLE, fd, size);
}

static const char *check_razor_result(u32 exit_code)
{
    if (exit_code)
        return "Razor reported an error";
    if (razor.size_known && output_total() != razor.size)
        return "Razor wrote the wrong amount of data";
    if (razor.size_known && files_archive_left())
        return "Razor finished before the end of the archive";
    char extra;
    if (input_read(&extra, 1))
        return "there is more data after the archive";
    if (!output_total())
        return "Razor wrote nothing";
    return NULL;
}

static u64 parse_number(const char *text, const char *option, u64 low, u64 high)
{
    char *end;
    errno = 0;
    unsigned long long value = strtoull(text, &end, 10);
    if (errno || *text < '0' || *text > '9' || *end || value < low || value > high) {
        fprintf(stderr, "loader64: bad value for --%s: %s\n", option, text);
        exit(2);
    }
    return value;
}

static int usable_processors(void)
{
    cpu_set_t set;
    return sched_getaffinity(0, sizeof set, &set) ? 1 : CPU_COUNT(&set);
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"exe", required_argument, NULL, 'e'},
        {"threads", required_argument, NULL, 't'},
        {"memory", required_argument, NULL, 'm'},
        {0},
    };
    char *exe = NULL;
    settings.threads = usable_processors();
    settings.trace = getenv("LOADER64_TRACE") != NULL;
    for (int option; (option = getopt_long(argc, argv, "", options, NULL)) != -1;) {
        switch (option) {
        case 'e':
            exe = optarg;
            break;
        case 't':
            settings.threads = parse_number(optarg, "threads", 1, 64);
            break;
        case 'm':
            settings.memory = parse_number(optarg, "memory", 1 << 20, INT64_MAX);
            break;
        default:
            fputs(usage, stderr);
            return 2;
        }
    }
    const char *mode = argc - optind == 1 ? argv[optind] : "";
    bool is_magic2 = !strcmp(mode, "magic2");
    void (*prepare)(void) = is_magic2               ? magic2_prepare
                            : !strcmp(mode, "rzs")  ? prepare_rzs
                            : !strcmp(mode, "rzwb") ? prepare_rzwb
                                                    : NULL;
    if (!exe || !prepare) {
        fputs(usage, stderr);
        return 2;
    }

    signal(SIGPIPE, SIG_IGN); // a closed output is reported like any write error
    threads_catch_crashes();
    settings.exe_name = strrchr(exe, '/') ? strrchr(exe, '/') + 1 : exe;
    settings.arguments = is_magic2 ? magic2_arguments : razor_arguments;
    settings.arguments[0] = (char *)settings.exe_name;
    while (settings.arguments[settings.argument_count])
        settings.argument_count++;
    settings.check_result = is_magic2 ? magic2_check_result : check_razor_result;
    system_init();
    msvcrt_init();
    pe_load(exe);
    prepare();
    progress_start();
    threads_start_program();
    if (is_magic2)
        magic2_serve();
    for (;;) // whichever thread ends the program ends the process
        pause();
}
