#include "system.h"

// ---- Process ----

static char command_a[512];
static u16 command_w[512];

void system_set_command_line(const char *command_line)
{
    if (!copy_text(command_a, sizeof command_a, command_line))
        die("the options are too long");
    for (u32 i = 0; command_a[i]; i++)
        command_w[i] = (u8)command_a[i];
}

const char *WINAPI GetCommandLineA(void) { return command_a; }

const u16 *WINAPI GetCommandLineW(void) { return command_w; }

// An empty environment: nothing about the host leaks in.
const char *WINAPI GetEnvironmentStringsA(void) { return "\0"; }

const u16 *WINAPI GetEnvironmentStringsW(void)
{
    static const u16 empty[2];
    return empty;
}

u32 WINAPI FreeEnvironmentStrings(void *strings)
{
    (void)strings;
    return 1;
}

u32 WINAPI GetEnvironmentVariableA(const char *name, char *value, u32 size)
{
    (void)name, (void)value, (void)size;
    enum { ERROR_ENVVAR_NOT_FOUND = 203 };
    return fail(ERROR_ENVVAR_NOT_FOUND);
}

// STARTUPINFO has the same size for A and W; zeros mean "nothing special".
void WINAPI GetStartupInfo(u32 *info)
{
    enum { STARTUPINFO_SIZE = 68 };
    memset(info, 0, STARTUPINFO_SIZE);
    info[0] = STARTUPINFO_SIZE;
}

// Windows 7 SP1.
enum { MAJOR = 6, MINOR = 1, BUILD = 7601, PLATFORM_NT = 2 };

u32 WINAPI GetVersion(void) { return (u32)BUILD << 16 | MINOR << 8 | MAJOR; }

u32 WINAPI GetVersionExA(u32 *info)
{
    enum { OSVERSIONINFO_SIZE = 148, OSVERSIONINFOEX_SIZE = 156 };
    u32 size = info[0];
    if (size != OSVERSIONINFO_SIZE && size != OSVERSIONINFOEX_SIZE)
        return fail(ERROR_INSUFFICIENT_BUFFER);
    memset(info, 0, size);
    info[0] = size;
    info[1] = MAJOR;
    info[2] = MINOR;
    info[3] = BUILD;
    info[4] = PLATFORM_NT;
    return 1;
}

void WINAPI GetSystemInfo(u8 *info)
{
    struct {
        u32 architecture, page_size, lowest, highest, processor_mask, processors, type, granularity;
        u16 level, revision;
    } data = {0, PAGE_SIZE, 0x10000, 0x7ffeffff, 1, 1, 586, 0x10000, 6, 0};
    memcpy(info, &data, sizeof data);
}

Handle WINAPI GetCurrentProcess(void) { return CURRENT_PROCESS; }

u32 WINAPI GetLastError(void) { return current_teb()->last_error; }

void WINAPI SetLastError(u32 error) { current_teb()->last_error = error; }

u32 WINAPI SetHandleCount(u32 count) { return count; }

u32 WINAPI IsProcessorFeaturePresent(u32 feature)
{
    enum { PF_COMPARE_EXCHANGE_DOUBLE = 2, PF_MMX = 3, PF_XMMI = 6, PF_RDTSC = 8, PF_XMMI64 = 10 };
    // Every processor that runs this loader is 64-bit, so it has all of these.
    return feature == PF_COMPARE_EXCHANGE_DOUBLE || feature == PF_MMX || feature == PF_XMMI ||
           feature == PF_RDTSC || feature == PF_XMMI64;
}

u32 WINAPI IsDebuggerPresent(void) { return 0; }

// Crashes are reported by the signal handler in main.c instead.
void *WINAPI SetUnhandledExceptionFilter(void *filter)
{
    (void)filter;
    return NULL;
}

u32 WINAPI UnhandledExceptionFilter(u32 **pointers)
{
    die("the program failed with exception %x", pointers[0][0]);
}

void WINAPI RaiseException(u32 code, u32 flags, u32 count, const u32 *arguments)
{
    (void)flags, (void)count, (void)arguments;
    die("the program raised exception %x; exceptions are not implemented", code);
}

void WINAPI InitializeSListHead(u32 *head) { head[0] = head[1] = 0; }

// Reports only null pointers. Programs use these as a sanity check; a really
// bad pointer then stops the program with the crash message.
u32 WINAPI IsBadPointer(const void *address, u32 size) { return size && !address; }

u32 WINAPI IsBadCodePtr(const void *address) { return !address; }

// ---- Time ----

u32 WINAPI QueryPerformanceCounter(i64 *count)
{
    struct timespec64 now = clock_now(CLOCK_MONOTONIC);
    *count = now.seconds * 1000000000 + now.nanoseconds;
    return 1;
}

void WINAPI GetSystemTimeAsFileTime(i64 *time)
{
    const i64 seconds_1601_to_1970 = 11644473600;
    struct timespec64 now = clock_now(CLOCK_REALTIME);
    *time = (now.seconds + seconds_1601_to_1970) * 10000000 + (u32)now.nanoseconds / 100;
}

// ---- Console ----

// The standard handles are pipes, so console functions fail as on Windows.
u32 WINAPI GetConsoleMode(Handle console, u32 *mode)
{
    (void)console, (void)mode;
    return fail(ERROR_INVALID_HANDLE);
}

u32 WINAPI GetConsoleCP(void) { return fail(ERROR_INVALID_HANDLE); }

// ---- Text ----
// Text here is only file names we chose and progress messages, so one simple
// code page is enough: each byte is the character with that number (Latin-1).

enum { CODE_PAGE = 1252 };

u32 WINAPI GetCodePage(void) { return CODE_PAGE; }

u32 WINAPI IsValidCodePage(u32 code_page) { return code_page == CODE_PAGE; }

u32 WINAPI GetCPInfo(u32 code_page, u32 *info)
{
    if (code_page != CODE_PAGE && code_page > 1) // 0 and 1 are the defaults
        return fail(ERROR_INVALID_PARAMETER);
    enum { CPINFO_SIZE = 20 };
    memset(info, 0, CPINFO_SIZE);
    info[0] = 1; // bytes per character
    ((char *)info)[4] = '?';
    return 1;
}

u32 WINAPI GetThreadLocale(void)
{
    return 0x409; // English (US)
}

u32 WINAPI GetLocaleInfoA(u32 locale, u32 type, char *data, i32 size)
{
    (void)locale, (void)type, (void)data, (void)size;
    return fail(ERROR_INVALID_PARAMETER);
}

static i32 wide_length(const u16 *text)
{
    i32 length = 0;
    while (text[length])
        length++;
    return length;
}

// Converts between any two of char and u16. `f` maps one character `c`.
#define CONVERT(from, length, to, capacity, f)                                                     \
    do {                                                                                           \
        if (!(capacity))                                                                           \
            return length;                                                                         \
        if ((capacity) < (length))                                                                 \
            return fail(ERROR_INSUFFICIENT_BUFFER);                                                \
        for (i32 i = 0; i < (length); i++) {                                                       \
            u32 c = (from)[i];                                                                     \
            (to)[i] = (f);                                                                         \
        }                                                                                          \
        return length;                                                                             \
    } while (0)

i32 WINAPI MultiByteToWideChar(u32 code_page, u32 flags, const char *from, i32 length, u16 *to,
                               i32 capacity)
{
    (void)code_page, (void)flags;
    if (length < 0)
        length = strlen(from) + 1;
    CONVERT((const u8 *)from, length, to, capacity, c);
}

i32 WINAPI WideCharToMultiByte(u32 code_page, u32 flags, const u16 *from, i32 length, char *to,
                               i32 capacity, const char *replacement, u32 *replaced)
{
    (void)code_page, (void)flags, (void)replacement;
    if (length < 0)
        length = wide_length(from) + 1;
    if (replaced)
        *replaced = 0;
    CONVERT(from, length, to, capacity, c < 0x100 ? c : '?');
}

// CT_CTYPE1 classes, for ASCII; other characters have none.
static u16 classify(u32 c)
{
    enum { UPPER = 1, LOWER = 2, DIGIT = 4, SPACE = 8, PUNCT = 16, CNTRL = 32, BLANK = 64 };
    enum { XDIGIT = 128, ALPHA = 256 };
    if (c >= '0' && c <= '9')
        return DIGIT | XDIGIT;
    if (c >= 'A' && c <= 'Z')
        return UPPER | ALPHA | (c <= 'F' ? XDIGIT : 0);
    if (c >= 'a' && c <= 'z')
        return LOWER | ALPHA | (c <= 'f' ? XDIGIT : 0);
    if (c == ' ')
        return SPACE | BLANK;
    if (c >= 9 && c <= 13)
        return CNTRL | SPACE | (c == 9 ? BLANK : 0);
    if (c < 32 || c == 127)
        return CNTRL;
    return c < 127 ? PUNCT : 0;
}

enum { CT_CTYPE1 = 1 };

u32 WINAPI GetStringTypeA(u32 locale, u32 type, const char *text, i32 length, u16 *classes)
{
    (void)locale;
    if (type != CT_CTYPE1)
        return fail(ERROR_INVALID_PARAMETER);
    if (length < 0)
        length = strlen(text) + 1;
    for (i32 i = 0; i < length; i++)
        classes[i] = classify((u8)text[i]);
    return 1;
}

u32 WINAPI GetStringTypeW(u32 type, const u16 *text, i32 length, u16 *classes)
{
    if (type != CT_CTYPE1)
        return fail(ERROR_INVALID_PARAMETER);
    if (length < 0)
        length = wide_length(text) + 1;
    for (i32 i = 0; i < length; i++)
        classes[i] = classify(text[i]);
    return 1;
}

static u32 map_case(u32 c, u32 flags)
{
    enum { LCMAP_LOWERCASE = 0x100, LCMAP_UPPERCASE = 0x200 };
    if ((flags & LCMAP_LOWERCASE) && c >= 'A' && c <= 'Z')
        return c + 32;
    if ((flags & LCMAP_UPPERCASE) && c >= 'a' && c <= 'z')
        return c - 32;
    return c;
}

i32 WINAPI LCMapStringA(u32 locale, u32 flags, const char *from, i32 length, char *to, i32 capacity)
{
    (void)locale;
    if (length < 0)
        length = strlen(from) + 1;
    CONVERT((const u8 *)from, length, to, capacity, map_case(c, flags));
}

i32 WINAPI LCMapStringW(u32 locale, u32 flags, const u16 *from, i32 length, u16 *to, i32 capacity)
{
    (void)locale;
    if (length < 0)
        length = wide_length(from) + 1;
    CONVERT(from, length, to, capacity, map_case(c, flags));
}
