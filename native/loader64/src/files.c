#include "files.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "text.h"

#define SCRATCH_NAME "scratch-"
#define DRIVE "C:\\"

enum { ATTRIBUTE_DIRECTORY = 0x10, ATTRIBUTE_ARCHIVE = 0x20 };
enum { MAX_NAME = 260 };

static struct {
    bool present;
    FileKind kind;
    int fd;
    u64 size;
    Object *open; // for FILE_SEQUENTIAL, which can only be opened once
} archive;

static bool output_created;

void files_set_archive(FileKind kind, int fd, u64 size)
{
    archive.present = true;
    archive.kind = kind;
    archive.fd = fd;
    archive.size = size;
}

u64 files_archive_left(void)
{
    return archive.open ? archive.size - archive.open->file.position : archive.size;
}

int files_open_scratch(void)
{
    char name[] = "loader64-XXXXXX";
    int fd = mkostemp(name, O_CLOEXEC);
    if (fd < 0)
        die("cannot create a scratch file in the current directory: %s", strerror(errno));
    unlink(name);
    return fd;
}

// The part of a path below the program's only folder, C:\, in UTF-8. It is empty
// for the folder itself, however that is written.
static void plain_name(const u16 *path, char *name)
{
    char text[4 * MAX_NAME];
    size_t size = utf8_from_utf16(path, utf16_length(path), text, sizeof text - 1);
    text[size] = 0;
    const char *start = text;
    if (!strncmp(start, "\\\\?\\", 4))
        start += 4;
    if (start[0] && start[1] == ':')
        start += 2;
    while (*start == '\\' || *start == '/' ||
           (*start == '.' && (!start[1] || start[1] == '\\' || start[1] == '/')))
        start++;
    if (strlen(start) >= MAX_NAME)
        die("the program used a path that is too long");
    strcpy(name, start);
}

static Object *new_file(FileKind kind, int fd, u64 size)
{
    Object *file = object_new(OBJECT_FILE, NULL);
    file->file.kind = kind;
    file->file.fd = fd;
    file->file.size = size;
    return file;
}

static Object *open_archive(void)
{
    if (archive.kind == FILE_SEEKABLE) {
        int fd = dup(archive.fd);
        if (fd < 0)
            die("cannot open the archive: %s", strerror(errno));
        return new_file(FILE_SEEKABLE, fd, archive.size);
    }
    if (archive.open)
        die("the program opened the archive twice, which a stream cannot do");
    archive.open = new_file(FILE_SEQUENTIAL, -1, archive.size);
    object_retain(archive.open); // files_archive_left still needs it after CloseHandle
    return archive.open;
}

static WINAPI void *CreateFileW(const u16 *path, u32 access, u32 sharing, void *security, u32 mode,
                                u32 flags, void *template)
{
    (void)sharing, (void)security, (void)flags, (void)template;
    char name[MAX_NAME];
    plain_name(path, name);
    trace("open file %s, access 0x%x, mode %u", name, access, mode);
    if (mode == OPEN_EXISTING && archive.present && !strcmp(name, ARCHIVE_NAME))
        return open_archive();
    if (mode == CREATE_NEW || mode == CREATE_ALWAYS) {
        if (!strncmp(name, SCRATCH_NAME, strlen(SCRATCH_NAME)))
            return new_file(FILE_SEEKABLE, files_open_scratch(), 0);
        if (!archive.present || output_created)
            die("the program created an unexpected file: %s", name);
        output_created = true;
        return new_file(FILE_OUTPUT, -1, 0);
    }
    last_error = ERROR_FILE_NOT_FOUND;
    return INVALID_HANDLE;
}

static WINAPI int ReadFile(void *handle, u8 *to, u32 size, u32 *done, void *overlapped)
{
    if (overlapped)
        die("overlapped file access is not supported");
    Object *file = object_from_handle(handle, OBJECT_FILE);
    u32 got = 0;
    switch (file->file.kind) {
    case FILE_CONSOLE: // no one is there to type anything
        break;
    case FILE_OUTPUT:
        die("the program tried to read its output back");
    case FILE_SEQUENTIAL:
        if (size > file->file.size - file->file.position)
            size = file->file.size - file->file.position;
        got = size;
        input_expect(to, size, "the archive");
        break;
    case FILE_SEEKABLE:
        while (got < size) {
            ssize_t part = pread(file->file.fd, to + got, size - got, file->file.position + got);
            if (part < 0 && errno == EINTR)
                continue;
            if (part < 0)
                die("cannot read a scratch file: %s", strerror(errno));
            if (part == 0)
                break;
            got += part;
        }
        break;
    }
    file->file.position += got;
    if (done)
        *done = got;
    return 1;
}

static WINAPI int WriteFile(void *handle, const u8 *from, u32 size, u32 *done, void *overlapped)
{
    if (overlapped)
        die("overlapped file access is not supported");
    Object *file = object_from_handle(handle, OBJECT_FILE);
    switch (file->file.kind) {
    case FILE_CONSOLE:
        console_write((const char *)from, size);
        break;
    case FILE_OUTPUT:
        output_write(from, size);
        break;
    case FILE_SEQUENTIAL:
        die("the program tried to change its archive");
    case FILE_SEEKABLE:
        for (u32 put = 0; put < size;) {
            ssize_t part = pwrite(file->file.fd, from + put, size - put, file->file.position + put);
            if (part < 0 && errno == EINTR)
                continue;
            if (part < 0)
                die("cannot write a scratch file: %s", strerror(errno));
            put += part;
        }
        break;
    }
    file->file.position += size;
    if (done)
        *done = size;
    return 1;
}

static WINAPI u32 SetFilePointer(void *handle, i32 low, i32 *high, u32 origin)
{
    enum { FROM_START = 0, FROM_CURRENT = 1 };
    Object *file = object_from_handle(handle, OBJECT_FILE);
    i64 offset = high ? (i64)((u64)*high << 32 | (u32)low) : low;
    i64 target = origin == FROM_CURRENT ? (i64)file->file.position + offset : offset;
    if (origin > FROM_CURRENT || target < 0)
        die("unsupported seek: %lld from origin %u", (long long)offset, origin);
    switch (file->file.kind) {
    case FILE_SEQUENTIAL: // written to a pipe, so its parts are in reading order already
        break;
    case FILE_SEEKABLE:
        file->file.position = target;
        break;
    default:
        if ((u64)target != file->file.position)
            die("the program tried to rewrite its output, which is already on its way");
    }
    last_error = 0;
    if (high)
        *high = target >> 32;
    return target;
}

static WINAPI void *GetStdHandle(u32 which)
{
    static Object console = {.type = OBJECT_FILE, .references = 1 << 30};
    (void)which;
    return &console;
}

static WINAPI u32 GetFileType(void *handle)
{
    enum { TYPE_DISK = 1, TYPE_CHARACTER = 2 };
    return object_from_handle(handle, OBJECT_FILE)->file.kind == FILE_CONSOLE ? TYPE_CHARACTER
                                                                              : TYPE_DISK;
}

static WINAPI int WriteConsoleA(void *handle, const u8 *text, u32 size, u32 *done, void *reserved)
{
    (void)reserved;
    return WriteFile(handle, text, size, done, NULL);
}

typedef struct {
    u32 attributes, times[6];
    u32 size_high, size_low, reserved[2];
    u16 name[MAX_NAME], short_name[14];
} FindData;
_Static_assert(sizeof(FindData) == 592, "WIN32_FIND_DATAW layout");

static WINAPI void *FindFirstFileW(const u16 *pattern, FindData *found)
{
    char name[MAX_NAME];
    plain_name(pattern, name);
    trace("find file %s", name);
    if (!archive.present || strcmp(name, ARCHIVE_NAME)) {
        last_error = ERROR_FILE_NOT_FOUND;
        return INVALID_HANDLE;
    }
    *found = (FindData){
        .attributes = ATTRIBUTE_ARCHIVE,
        .size_high = archive.size >> 32,
        .size_low = archive.size,
    };
    utf16_from_utf8(ARCHIVE_NAME, sizeof ARCHIVE_NAME, found->name, MAX_NAME);
    return object_new(OBJECT_FIND, NULL);
}

static WINAPI int FindNextFileW(void *handle, FindData *found)
{
    (void)handle, (void)found;
    last_error = ERROR_NO_MORE_FILES;
    return 0;
}

static WINAPI int FindClose(void *handle)
{
    object_release(object_from_handle(handle, OBJECT_FIND));
    return 1;
}

static WINAPI u32 GetFileAttributesW(const u16 *path)
{
    char name[MAX_NAME];
    plain_name(path, name);
    if (!*name)
        return ATTRIBUTE_DIRECTORY;
    if (archive.present && !strcmp(name, ARCHIVE_NAME))
        return ATTRIBUTE_ARCHIVE;
    last_error = ERROR_FILE_NOT_FOUND;
    return 0xffffffff;
}

// Folders stored with the output are accepted and dropped: only its bytes matter.
static WINAPI int CreateDirectoryW(const u16 *path, void *security)
{
    (void)path, (void)security;
    return 1;
}

static WINAPI int SetCurrentDirectoryW(const u16 *path)
{
    char name[MAX_NAME];
    plain_name(path, name);
    return !*name;
}

// Copy text the way GetFullPathName and friends report it: the length without the
// terminator, or the space needed including it.
static u32 return_text(const char *text, u16 *to, u32 capacity)
{
    size_t size = utf16_from_utf8(text, strlen(text) + 1, NULL, 0);
    if (size > capacity)
        return size;
    return utf16_from_utf8(text, strlen(text) + 1, to, capacity) - 1;
}

static WINAPI u32 GetFullPathNameW(const u16 *path, u32 capacity, u16 *full, u16 **file_part)
{
    char name[MAX_NAME], text[MAX_NAME + sizeof DRIVE];
    plain_name(path, name);
    snprintf(text, sizeof text, DRIVE "%s", name);
    u32 size = return_text(text, full, capacity);
    if (file_part && size < capacity) {
        *file_part = full + size;
        while (*file_part > full && (*file_part)[-1] != '\\')
            (*file_part)--;
    }
    return size;
}

static WINAPI u32 GetTempPathW(u32 capacity, u16 *path)
{
    return return_text(DRIVE, path, capacity);
}

static WINAPI u32 GetTempFileNameW(const u16 *folder, const u16 *prefix, u32 unique, u16 *name)
{
    static u32 last;
    (void)folder, (void)prefix;
    if (!unique)
        unique = __atomic_add_fetch(&last, 1, __ATOMIC_RELAXED);
    char text[64];
    snprintf(text, sizeof text, DRIVE SCRATCH_NAME "%u", unique);
    return_text(text, name, MAX_NAME);
    return unique;
}

// File times and attributes, console settings: accepted, nothing to do.
static WINAPI int accept(void)
{
    return 1;
}

const Export files_exports[] = {
    EXPORT(CreateFileW),
    EXPORT(ReadFile),
    EXPORT(WriteFile),
    EXPORT(SetFilePointer),
    EXPORT(GetStdHandle),
    EXPORT(GetFileType),
    EXPORT(WriteConsoleA),
    EXPORT(FindFirstFileW),
    EXPORT(FindNextFileW),
    EXPORT(FindClose),
    EXPORT(GetFileAttributesW),
    EXPORT(CreateDirectoryW),
    EXPORT(SetCurrentDirectoryW),
    EXPORT(GetFullPathNameW),
    EXPORT(GetTempPathW),
    EXPORT(GetTempFileNameW),
    {"SetFileAttributesW", accept},
    {"SetFileTime", accept},
    {"SetConsoleTitleA", accept},
    {0},
};
