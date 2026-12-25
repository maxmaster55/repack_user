#include "magic2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "objects.h"

// Host and decoder share three memory blocks and two events, all named after the
// decoder plus a two-digit instance number:
//
//   IO_MapFile_     the request below; made by the host
//   IOEvent_        a request is ready; made by the host
//   IOCompleteEvent_  the answer is ready; made by the host
//   Read_MapFile_   packed data for the decoder; made by the decoder
//   Write_MapFile_  decoded data from the decoder; made by the decoder
//
// The first request only announces that the decoder has made its two blocks.
#define INSTANCE "00"

enum { REQUEST_READ = 1, REQUEST_WRITE = 2, REQUEST_FINISHED = 3 };

typedef struct {
    i32 kind;   // REQUEST_*; at first, the size of the host's own buffer
    i32 value;  // bytes to read or write, or the final result
    i32 answer; // bytes transferred, or a negative error
} Request;

static Object *request_ready, *answer_ready, *request_mapping;
static bool finished;
static i32 result;

char *magic2_arguments[] = {"", "d", "-", "-", "-idx=" INSTANCE, NULL};

static void make_name(char *name, size_t size, const char *prefix)
{
    // cls-magic2_x64.exe belongs to cls-magic2.dll and uses that name.
    size_t length = strlen(settings.exe_name);
    static const char suffix[] = "_x64.exe";
    if (length > strlen(suffix) && !strcasecmp(settings.exe_name + length - strlen(suffix), suffix))
        length -= strlen(suffix);
    snprintf(name, size, "%s%.*s" INSTANCE, prefix, (int)length, settings.exe_name);
}

void magic2_prepare(void)
{
    char name[300];
    make_name(name, sizeof name, "IOEvent_");
    request_ready = object_new(OBJECT_EVENT, name);
    make_name(name, sizeof name, "IOCompleteEvent_");
    answer_ready = object_new(OBJECT_EVENT, name);
    make_name(name, sizeof name, "IO_MapFile_");
    request_mapping = object_new(OBJECT_MAPPING, name);
    request_mapping->mapping.size = 256;
    request_mapping->mapping.memory = calloc(1, request_mapping->mapping.size);
    if (!request_mapping->mapping.memory)
        die("out of memory");
}

static Object *open_mapping(const char *prefix)
{
    char name[300];
    make_name(name, sizeof name, prefix);
    Object *mapping = object_open(OBJECT_MAPPING, name);
    if (!mapping)
        die("the decoder did not create %s", name);
    return mapping;
}

static void check_size(const Request *request, const Object *mapping)
{
    if (request->value < 0 || (u64)request->value > mapping->mapping.size)
        die("the decoder asked to transfer %d bytes at once", request->value);
}

// The original host answers a request it can only partly fill with 0 and any
// after that with -1, so the decoder never sees a partial block.
static i32 read_packed(void *to, i32 size)
{
    static bool ended;
    if (ended)
        return -1;
    ended = input_read(to, size) != (size_t)size;
    return ended ? 0 : size;
}

void magic2_serve(void)
{
    Request *request = request_mapping->mapping.memory;
    event_wait(request_ready);
    trace("decoder ready: buffers of %d, %d and %d bytes", request->kind, request->value,
          request->answer);
    Object *packed = open_mapping("Read_MapFile_");
    Object *decoded = open_mapping("Write_MapFile_");
    event_set(answer_ready);

    for (;;) {
        event_wait(request_ready);
        trace("request %d, %d bytes", request->kind, request->value);
        switch (request->kind) {
        case REQUEST_READ:
            check_size(request, packed);
            request->answer = read_packed(packed->mapping.memory, request->value);
            break;
        case REQUEST_WRITE:
            check_size(request, decoded);
            output_write(decoded->mapping.memory, request->value);
            request->answer = request->value;
            break;
        case REQUEST_FINISHED:
            result = request->value;
            finished = true;
            request->answer = 0;
            break;
        default:
            die("the decoder sent an unknown request: %d", request->kind);
        }
        event_set(answer_ready);
    }
}

const char *magic2_check_result(u32 exit_code)
{
    if (!finished || exit_code)
        return "the lolz decoder stopped early";
    if (result)
        return "the lolz decoder reported an error";
    char extra;
    if (input_read(&extra, 1))
        return "the lolz decoder finished before the end of the packed data";
    return NULL;
}

// The decoder's settings, which the installer keeps in CLS.ini.
static WINAPI u32 GetPrivateProfileStringA(const char *section, const char *key,
                                           const char *fallback, char *value, u32 capacity,
                                           const char *file)
{
    char number[24];
    const char *answer = fallback ? fallback : "";
    if (!strcasecmp(key, "MaxThreadsUsage"))
        snprintf(number, sizeof number, "%d", settings.threads);
    else if (!strcasecmp(key, "MaxMemoryUsage") && settings.memory)
        snprintf(number, sizeof number, "%lluk", (unsigned long long)settings.memory >> 10);
    else
        *number = 0;
    if (*number)
        answer = number;
    trace("%s: [%s] %s = %s", file, section, key, answer);
    if (!capacity)
        return 0;
    snprintf(value, capacity, "%s", answer);
    return strlen(value);
}

const Export magic2_exports[] = {EXPORT(GetPrivateProfileStringA), {0}};
