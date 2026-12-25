#include "system.h"

#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "pe.h"
#include "text.h"

static char *command_line;
static u16 *command_line_wide;

void system_init(void)
{
    size_t size = 1;
    for (int i = 0; i < settings.argument_count; i++)
        size += strlen(settings.arguments[i]) + 1;
    command_line = calloc(1, size);
    if (!command_line)
        die("out of memory");
    for (int i = 0; i < settings.argument_count; i++) { // none of ours needs quotes
        if (i)
            strcat(command_line, " ");
        strcat(command_line, settings.arguments[i]);
    }
    command_line_wide = utf16_copy(command_line);
}

static WINAPI const char *GetCommandLineA(void)
{
    return command_line;
}

static WINAPI const u16 *GetCommandLineW(void)
{
    return command_line_wide;
}

static WINAPI u16 **CommandLineToArgvW(const u16 *line, i32 *count)
{
    if (line != command_line_wide)
        die("CommandLineToArgvW is only supported for the program's own command line");
    u16 **arguments = calloc(settings.argument_count + 1, sizeof *arguments);
    if (!arguments)
        die("out of memory");
    for (int i = 0; i < settings.argument_count; i++)
        arguments[i] = utf16_copy(settings.arguments[i]);
    *count = settings.argument_count;
    return arguments;
}

static WINAPI u32 GetModuleFileNameA(void *module, char *name, u32 capacity)
{
    (void)module;
    int size = snprintf(name, capacity, "C:\\%s", settings.exe_name);
    return (u32)size < capacity ? (u32)size : capacity;
}

static WINAPI void *GetModuleHandleW(const u16 *name)
{
    if (!name)
        return pe_base();
    last_error = ERROR_MOD_NOT_FOUND;
    return NULL;
}

static WINAPI int GetModuleHandleExW(u32 flags, const u16 *name, void **module)
{
    enum { FROM_ADDRESS = 4 };
    *module = GetModuleHandleW(flags & FROM_ADDRESS ? NULL : name);
    return *module != NULL;
}

// C libraries probe for newer Windows functions this way and manage without them.
static WINAPI void *LoadLibraryExW(const u16 *name, void *reserved, u32 flags)
{
    (void)name, (void)reserved, (void)flags;
    last_error = ERROR_MOD_NOT_FOUND;
    return NULL;
}

static WINAPI void *GetProcAddress(void *module, const char *name)
{
    (void)module;
    trace("GetProcAddress(%s)", (u64)name >> 16 ? name : "by number");
    last_error = ERROR_PROC_NOT_FOUND;
    return NULL;
}

static WINAPI void GetStartupInfo(u32 *info)
{
    enum { SIZE = 104 };
    memset(info, 0, SIZE);
    *info = SIZE;
}

static WINAPI u32 GetLastError(void)
{
    return last_error;
}

static WINAPI void SetLastError(u32 error)
{
    last_error = error;
}

static WINAPI u32 GetCurrentProcessId(void)
{
    return getpid();
}

static WINAPI void ExitProcess(u32 code)
{
    program_exit(code);
}

static WINAPI int TerminateProcess(void *process, u32 code)
{
    (void)process;
    program_exit(code);
}

static WINAPI int MessageBoxA(void *owner, const char *text, const char *title, u32 type)
{
    (void)owner, (void)title, (void)type;
    die("the program reported: %s", text);
}

static WINAPI u16 *GetEnvironmentStringsW(void)
{
    static u16 empty[2];
    return empty;
}

static WINAPI u32 GetEnvironmentVariableA(const char *name, char *value, u32 capacity)
{
    (void)name, (void)value, (void)capacity;
    last_error = ERROR_ENVVAR_NOT_FOUND;
    return 0;
}

static u64 processor_mask(void)
{
    return settings.threads >= 64 ? ~0ull : (1ull << settings.threads) - 1;
}

static WINAPI int GetProcessAffinityMask(void *process, u64 *process_mask, u64 *system_mask)
{
    (void)process;
    *process_mask = *system_mask = processor_mask();
    return 1;
}

typedef struct {
    u16 architecture, reserved;
    u32 page_size;
    u64 lowest_address, highest_address, processor_mask;
    u32 processor_count, processor_type, allocation_granularity;
    u16 processor_level, processor_revision;
} SystemInfo;

static WINAPI void GetSystemInfo(SystemInfo *info)
{
    *info = (SystemInfo){
        .architecture = 9, // x64
        .page_size = 4096,
        .lowest_address = 0x10000,
        .highest_address = 0x7ffffffeffff,
        .processor_mask = processor_mask(),
        .processor_count = settings.threads,
        .processor_type = 8664,
        .allocation_granularity = 0x10000,
    };
}

static WINAPI int IsProcessorFeaturePresent(u32 feature)
{
    enum { SSE = 6, SSE2 = 10 }; // part of every x64 processor
    return feature == SSE || feature == SSE2;
}

static u64 meminfo(const char *key)
{
    char line[128];
    unsigned long long kilobytes = 0;
    size_t size = strlen(key);
    FILE *file = fopen("/proc/meminfo", "r");
    if (!file)
        die("cannot read /proc/meminfo");
    while (fgets(line, sizeof line, file))
        if (!strncmp(line, key, size) && sscanf(line + size, ": %llu", &kilobytes) == 1)
            break;
    fclose(file);
    return kilobytes << 10;
}

typedef struct {
    u32 size, percent_used;
    u64 total, available, total_paged, available_paged, total_virtual, available_virtual;
    u64 available_extended; // not in the older structure
} MemoryStatus;

static WINAPI int GlobalMemoryStatusEx(MemoryStatus *status)
{
    u64 total = meminfo("MemTotal"), available = meminfo("MemAvailable");
    if (settings.memory && available > settings.memory)
        available = settings.memory;
    bool extended = status->size >= sizeof *status;
    status->percent_used = 100 - available * 100 / total;
    status->total = total;
    status->available = available;
    status->total_paged = total;
    status->available_paged = available;
    status->total_virtual = 1ull << 47;
    status->available_virtual = 1ull << 46;
    if (extended)
        status->available_extended = 0;
    return 1;
}

static WINAPI void GlobalMemoryStatus(MemoryStatus *status)
{
    status->size = offsetof(MemoryStatus, available_extended);
    GlobalMemoryStatusEx(status);
}

// Windows counts 100 ns steps, from the year 1601 for dates.
static u64 clock_ticks(clockid_t clock)
{
    struct timespec now;
    clock_gettime(clock, &now);
    return now.tv_sec * 10000000ull + now.tv_nsec / 100;
}

static const u64 TICKS_TO_1970 = 116444736000000000;

static WINAPI u32 GetTickCount(void)
{
    return clock_ticks(CLOCK_MONOTONIC) / 10000;
}

static WINAPI int QueryPerformanceCounter(u64 *ticks)
{
    *ticks = clock_ticks(CLOCK_MONOTONIC);
    return 1;
}

static WINAPI int QueryPerformanceFrequency(u64 *frequency)
{
    *frequency = 10000000;
    return 1;
}

static WINAPI void GetSystemTimeAsFileTime(u64 *time)
{
    *time = clock_ticks(CLOCK_REALTIME) + TICKS_TO_1970;
}

static WINAPI int GetProcessTimes(void *process, u64 *created, u64 *ended, u64 *kernel, u64 *user)
{
    (void)process;
    *created = *ended = *kernel = 0;
    *user = clock_ticks(CLOCK_PROCESS_CPUTIME_ID);
    return 1;
}

static WINAPI int FileTimeToLocalFileTime(const u64 *utc, u64 *local)
{
    *local = *utc;
    return 1;
}

static WINAPI int FileTimeToSystemTime(const u64 *time, u16 *parts)
{
    struct tm tm;
    time_t seconds = (i64)(*time - TICKS_TO_1970) / 10000000;
    if (!gmtime_r(&seconds, &tm))
        return 0;
    const u16 all[] = {tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_wday, tm.tm_mday,
                       tm.tm_hour,        tm.tm_min,     tm.tm_sec,  0};
    memcpy(parts, all, sizeof all);
    return 1;
}

static WINAPI void InitializeSListHead(void *list)
{
    memset(list, 0, 16);
}

static WINAPI u32 GetConsoleTitleA(char *title, u32 capacity)
{
    if (capacity)
        *title = 0;
    return 0;
}

// Calls whose honest answer here is "no", "none" or "failed".
static WINAPI u64 answer_zero(void)
{
    return 0;
}

// Calls we can accept without doing anything. Exception handlers are among them:
// the programs only raise exceptions for errors, and those end the process anyway.
static WINAPI u64 answer_one(void)
{
    return 1;
}

const Export system_exports[] = {
    EXPORT(GetCommandLineA),
    EXPORT(GetCommandLineW),
    EXPORT(CommandLineToArgvW),
    EXPORT(GetModuleFileNameA),
    EXPORT(GetModuleHandleW),
    EXPORT(GetModuleHandleExW),
    EXPORT(LoadLibraryExW),
    EXPORT(GetProcAddress),
    {"GetStartupInfoA", GetStartupInfo},
    {"GetStartupInfoW", GetStartupInfo},
    EXPORT(GetLastError),
    EXPORT(SetLastError),
    EXPORT(GetCurrentProcessId),
    EXPORT(ExitProcess),
    EXPORT(TerminateProcess),
    EXPORT(MessageBoxA),
    EXPORT(GetEnvironmentStringsW),
    EXPORT(GetEnvironmentVariableA),
    EXPORT(GetProcessAffinityMask),
    EXPORT(GetSystemInfo),
    EXPORT(IsProcessorFeaturePresent),
    EXPORT(GlobalMemoryStatus),
    EXPORT(GlobalMemoryStatusEx),
    EXPORT(GetTickCount),
    {"timeGetTime", GetTickCount},
    EXPORT(QueryPerformanceCounter),
    EXPORT(QueryPerformanceFrequency),
    EXPORT(GetSystemTimeAsFileTime),
    EXPORT(GetProcessTimes),
    EXPORT(FileTimeToLocalFileTime),
    EXPORT(FileTimeToSystemTime),
    EXPORT(InitializeSListHead),
    EXPORT(GetConsoleTitleA),
    {"GetConsoleMode", answer_zero},
    {"GetConsoleScreenBufferInfo", answer_zero},
    {"IsDebuggerPresent", answer_zero},
    {"SetUnhandledExceptionFilter", answer_zero},
    {"OutputDebugStringA", answer_zero},
    {"FreeEnvironmentStringsW", answer_one},
    {"FreeLibrary", answer_one},
    {"SetProcessAffinityMask", answer_one},
    {"RtlAddFunctionTable", answer_one},
    {"AddVectoredExceptionHandler", answer_one},
    {"RemoveVectoredExceptionHandler", answer_one},
    {0},
};
