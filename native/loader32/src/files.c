#include "files.h"

enum { O_RDONLY = 0, O_RDWR = 2, O_CREAT = 0100, O_LARGEFILE = 0100000, O_CLOEXEC = 02000000 };
enum { FROM_START = 0, FROM_CURRENT = 1, FROM_END = 2 };
enum { S_IFMT = 0170000, S_IFREG = 0100000 };

// CreateFile arguments.
#define GENERIC_WRITE 0x40000000u
#define GENERIC_ALL 0x10000000u
enum { FILE_WRITE_DATA = 2, FILE_APPEND_DATA = 4 };
enum { CREATE_NEW = 1, CREATE_ALWAYS, OPEN_EXISTING, OPEN_ALWAYS, TRUNCATE_EXISTING };

enum { FILE_TYPE_DISK = 1, FILE_TYPE_PIPE = 3 };

// File handles are fixed values; objects.c uses values above these.
enum {
    HANDLE_STDIN = 4,
    HANDLE_STDOUT = 8,
    HANDLE_STDERR = 12,
    HANDLE_INPUT = 16,
    HANDLE_OUTPUT = 20
};

typedef struct {
    const char *name; // what the Windows program calls it
    int fd;
    bool exists; // from the program's point of view
    bool open;
} File;

static File input = {.fd = -1}, output = {.fd = -1};
static const char *output_path;
static bool output_is_regular;
static bool output_failed;

// The last part of the program's console output, for error messages.
static struct {
    Lock lock;
    u32 used;
    char text[2048];
} console;

// The kernel's struct stat64 for i386.
struct stat64 {
    uint64_t device;
    u32 reserved1[2];
    u32 mode;
    u32 reserved2[3];
    uint64_t special_device;
    u32 reserved3;
    i64 size;
    u32 reserved4[9];
    uint64_t inode;
} __attribute__((packed));
_Static_assert(sizeof(struct stat64) == 96 && offsetof(struct stat64, size) == 44, "stat64 layout");

static struct stat64 file_status(int fd, const char *path)
{
    struct stat64 status;
    if (sys_failed(SYS(NR_fstat64, fd, &status, 0, 0, 0, 0)))
        die("cannot examine %s", path);
    return status;
}

void files_open(const char *input_path, const char *input_name, const char *path,
                const char *output_name)
{
    input.name = input_name;
    input.exists = true;
    input.fd = SYS(NR_open, input_path, O_RDONLY | O_LARGEFILE | O_CLOEXEC, 0, 0, 0, 0);
    if (input.fd < 0)
        die("cannot open %s (error %d)", input_path, -input.fd);
    output.name = output_name;
    output.fd = SYS(NR_open, path, O_RDWR | O_CREAT | O_LARGEFILE | O_CLOEXEC, 0644, 0, 0, 0);
    if (output.fd < 0)
        die("cannot create %s (error %d)", path, -output.fd);

    struct stat64 in = file_status(input.fd, input_path), out = file_status(output.fd, path);
    if (in.device == out.device && in.inode == out.inode)
        die("input and output are the same file: %s", path);
    if (sys_failed(SYS(NR_ftruncate64, output.fd, 0, 0, 0, 0, 0)))
        die("cannot empty %s", path);
    output_is_regular = (out.mode & S_IFMT) == S_IFREG;
    output_path = path;
}

void output_discard(void)
{
    if (output_path && output_is_regular)
        SYS(NR_unlink, output_path, 0, 0, 0, 0, 0);
}

void files_finish(u32 exit_code)
{
    if (exit_code)
        die("the program failed with exit code %d", exit_code);
    if (output_failed)
        die("writing the output failed (disk full?)");
    // The programs also exit with 0 after an error, so look at the result.
    if (!file_status(output.fd, output_path).size)
        die("the program produced no output");
    SYS(NR_exit_group, 0, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}

static void console_write(const char *text, u32 size)
{
    lock(&console.lock);
    if (size > sizeof console.text) {
        text += size - sizeof console.text;
        size = sizeof console.text;
    }
    u32 room = sizeof console.text - console.used;
    if (size > room) { // drop the oldest text
        u32 drop = size - room;
        memcpy(console.text, console.text + drop, console.used - drop); // forward copy
        console.used -= drop;
    }
    memcpy(console.text + console.used, text, size);
    console.used += size;
    unlock(&console.lock);
}

void console_dump(void)
{
    if (!console.used)
        return;
    SYS(NR_write, 2, console.text, console.used, 0, 0, 0);
    SYS(NR_write, 2, "\n", 1, 0, 0, 0);
}

static File *file_of(Handle handle)
{
    File *file = handle == HANDLE_INPUT ? &input : handle == HANDLE_OUTPUT ? &output : NULL;
    return file && file->open ? file : NULL;
}

static i64 seek(int fd, i64 distance, u32 origin)
{
    i64 position;
    long result = SYS(NR_llseek, fd, distance >> 32, distance, &position, origin, 0);
    return sys_failed(result) ? -1 : position;
}

u32 WINAPI CreateFileA(const char *name, u32 access, u32 share, void *security, u32 disposition,
                       u32 flags, Handle template)
{
    (void)share, (void)security, (void)flags, (void)template;
    u32 error = 0;
    File *file = equal_ignoring_case(name, input.name)    ? &input
                 : equal_ignoring_case(name, output.name) ? &output
                                                          : NULL;
    bool writes = access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA);
    if (!file)
        error = ERROR_FILE_NOT_FOUND;
    else if (!file->exists && (disposition == OPEN_EXISTING || disposition == TRUNCATE_EXISTING))
        error = ERROR_FILE_NOT_FOUND;
    else if (file->exists && disposition == CREATE_NEW)
        error = ERROR_FILE_EXISTS;
    else if (file == &input && (writes || disposition != OPEN_EXISTING))
        error = ERROR_ACCESS_DENIED;
    else if (file->open)
        die("the program opened %s twice, which is not supported", name);
    if (error) {
        fail(error);
        return INVALID_HANDLE;
    }
    if ((disposition == CREATE_ALWAYS || disposition == TRUNCATE_EXISTING) &&
        sys_failed(SYS(NR_ftruncate64, file->fd, 0, 0, 0, 0, 0)))
        die("cannot empty the output file");
    if (seek(file->fd, 0, FROM_START) < 0)
        die("%s must be a seekable file", file == &input ? "INPUT_FILE" : "OUTPUT_FILE");
    file->exists = file->open = true;
    fail(0);
    return file == &input ? HANDLE_INPUT : HANDLE_OUTPUT;
}

u32 WINAPI CreateFileW(const u16 *name, u32 access, u32 share, void *security, u32 disposition,
                       u32 flags, Handle template)
{
    char narrow[64]; // longer names cannot match either file
    u32 i = 0;
    for (; name[i] && i < sizeof narrow - 1; i++)
        narrow[i] = name[i] < 0x80 ? name[i] : '?';
    narrow[i] = 0;
    return CreateFileA(narrow, access, share, security, disposition, flags, template);
}

u32 WINAPI DeleteFileA(const char *name)
{
    if (!equal_ignoring_case(name, output.name) || !output.exists)
        return fail(ERROR_FILE_NOT_FOUND);
    if (output.open || sys_failed(SYS(NR_ftruncate64, output.fd, 0, 0, 0, 0, 0)))
        return fail(ERROR_ACCESS_DENIED);
    output.exists = false;
    return 1;
}

// Only used to expand wildcards on the command line, which we never pass.
u32 WINAPI FindFirstFileExA(const char *name, u32 level, void *data, u32 op, void *filter,
                            u32 flags)
{
    (void)name, (void)level, (void)data, (void)op, (void)filter, (void)flags;
    fail(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE;
}

u32 WINAPI ReadFile(Handle handle, void *buffer, u32 size, u32 *done, void *overlapped)
{
    if (overlapped)
        die("overlapped input is not supported");
    if (done)
        *done = 0;
    if (handle == HANDLE_STDIN) // always at its end
        return 1;
    File *file = file_of(handle);
    if (!file)
        return fail(ERROR_INVALID_HANDLE);
    u32 total = 0;
    while (total < size) {
        long count = SYS(NR_read, file->fd, (u8 *)buffer + total, size - total, 0, 0, 0);
        if (sys_failed(count))
            return fail(ERROR_READ_FAULT);
        if (!count)
            break;
        total += count;
    }
    if (done)
        *done = total;
    return 1;
}

u32 WINAPI WriteFile(Handle handle, const void *buffer, u32 size, u32 *done, void *overlapped)
{
    if (overlapped)
        die("overlapped output is not supported");
    if (done)
        *done = 0;
    u32 total = 0;
    if (handle == HANDLE_STDOUT || handle == HANDLE_STDERR) {
        console_write(buffer, size);
        total = size;
    } else {
        if (handle != HANDLE_OUTPUT || !output.open)
            return fail(ERROR_INVALID_HANDLE);
        while (total < size) {
            long count =
                SYS(NR_write, output.fd, (const u8 *)buffer + total, size - total, 0, 0, 0);
            if (sys_failed(count) || !count) {
                output_failed = true; // remembered in case the program ignores it
                return fail(ERROR_WRITE_FAULT);
            }
            total += count;
        }
    }
    if (done)
        *done = total;
    return 1;
}

u32 WINAPI SetFilePointerEx(Handle handle, i64 distance, i64 *position, u32 origin)
{
    File *file = file_of(handle);
    if (!file)
        return fail(ERROR_INVALID_HANDLE);
    if (origin > FROM_END)
        return fail(ERROR_INVALID_PARAMETER);
    i64 result = seek(file->fd, distance, origin);
    if (result < 0)
        return fail(ERROR_NEGATIVE_SEEK);
    if (position)
        *position = result;
    return 1;
}

u32 WINAPI SetFilePointer(Handle handle, i32 low, i32 *high, u32 origin)
{
    i64 distance = high ? (i64)*high << 32 | (u32)low : low;
    i64 position;
    if (!SetFilePointerEx(handle, distance, &position, origin))
        return 0xffffffff;
    if (high)
        *high = position >> 32;
    fail(0); // 0xffffffff is also a valid position, so callers check the last error
    return position;
}

u32 WINAPI SetEndOfFile(Handle handle)
{
    if (handle != HANDLE_OUTPUT || !output.open)
        return fail(ERROR_INVALID_HANDLE);
    i64 size = seek(output.fd, 0, FROM_CURRENT);
    if (size < 0 || sys_failed(SYS(NR_ftruncate64, output.fd, size, size >> 32, 0, 0, 0))) {
        output_failed = true;
        return fail(ERROR_WRITE_FAULT);
    }
    return 1;
}

u32 WINAPI FlushFileBuffers(Handle handle)
{
    (void)handle; // nothing is buffered here
    return 1;
}

u32 WINAPI GetFileType(Handle handle)
{
    if (file_of(handle))
        return FILE_TYPE_DISK;
    // Not a console: the C runtimes then use WriteFile instead of console calls.
    if (handle >= HANDLE_STDIN && handle <= HANDLE_STDERR)
        return FILE_TYPE_PIPE;
    return fail(ERROR_INVALID_HANDLE);
}

u32 WINAPI GetStdHandle(u32 which)
{
    switch ((i32)which) {
    case -10:
        return HANDLE_STDIN;
    case -11:
        return HANDLE_STDOUT;
    case -12:
        return HANDLE_STDERR;
    }
    fail(ERROR_INVALID_HANDLE);
    return INVALID_HANDLE;
}

// The C runtimes call this when descriptors 0 to 2 are reopened; nothing here
// starts another process, so there is no one to pass the handle on to.
u32 WINAPI SetStdHandle(u32 which, Handle handle)
{
    (void)which, (void)handle;
    return 1;
}

bool file_close(Handle handle)
{
    File *file = file_of(handle);
    if (file)
        file->open = false; // the descriptor stays, in case it is opened again
    return file || (handle >= HANDLE_STDIN && handle <= HANDLE_STDERR);
}
