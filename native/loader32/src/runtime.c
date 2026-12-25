#include "runtime.h"

#include <stdarg.h>

#include "files.h"

enum { MAP_PRIVATE = 2, MAP_ANONYMOUS = 0x20, MAP_NORESERVE = 0x4000 };
enum { MAP_FIXED_NOREPLACE = 0x100000 };
enum { FUTEX_WAIT_PRIVATE = 128, FUTEX_WAKE_PRIVATE = 129 };

void *map_memory(u32 at, u32 size, int prot)
{
    int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
    if (at)
        flags |= MAP_FIXED_NOREPLACE;
    long result = SYS(NR_mmap2, at, size, prot, flags, -1, 0);
    if (sys_failed(result))
        return NULL;
    if (at && (u32)result != at) { // kernels before 4.17 treat the address as a hint
        unmap_memory((void *)result, size);
        return NULL;
    }
    return (void *)result;
}

void unmap_memory(void *address, u32 size) { SYS(NR_munmap, address, size, 0, 0, 0, 0); }

// The compiler may emit calls to these four, so they must exist. They are
// written with string instructions so it cannot turn them into calls to themselves.
void *memcpy(void *restrict to, const void *restrict from, size_t size)
{
    void *out = to;
    __asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(size) : : "memory");
    return out;
}

void *memset(void *to, int value, size_t size)
{
    void *out = to;
    __asm__ volatile("rep stosb" : "+D"(to), "+c"(size) : "a"(value) : "memory");
    return out;
}

int memcmp(const void *a, const void *b, size_t size)
{
    const u8 *x = a, *y = b;
    for (; size; size--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

size_t strlen(const char *text)
{
    size_t length = 0;
    while (text[length]) {
        length++;
        __asm__ volatile(""); // keep this loop from becoming a call to strlen
    }
    return length;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return (u8)*a - (u8)*b;
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool equal_ignoring_case(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b))
        a++, b++;
    return lower(*a) == lower(*b);
}

const char *file_name_of(const char *path)
{
    const char *name = path;
    for (; *path; path++)
        if (*path == '/' || *path == '\\')
            name = path + 1;
    return name;
}

bool copy_text(char *to, size_t capacity, const char *from)
{
    size_t length = strlen(from);
    bool fits = length < capacity;
    if (!fits)
        length = capacity - 1;
    memcpy(to, from, length);
    to[length] = 0;
    return fits;
}

static void print(const char *format, va_list args)
{
    char line[1024];
    size_t used = 0;
#define PUT(c)                                                                                     \
    do {                                                                                           \
        if (used < sizeof line)                                                                    \
            line[used++] = (c);                                                                    \
    } while (0)
    for (const char *p = "loader32: "; *p; p++)
        PUT(*p);
    for (; *format; format++) {
        if (*format != '%') {
            PUT(*format);
            continue;
        }
        char kind = *++format;
        if (kind == 's') {
            for (const char *p = va_arg(args, const char *); *p; p++)
                PUT(*p);
            continue;
        }
        u32 value = va_arg(args, u32), base = kind == 'x' ? 16 : 10;
        if (kind == 'd' && (i32)value < 0) {
            PUT('-');
            value = -value;
        }
        char digits[10];
        int count = 0;
        do
            digits[count++] = "0123456789abcdef"[value % base];
        while (value /= base);
        while (count)
            PUT(digits[--count]);
    }
#undef PUT
    if (used == sizeof line)
        used--;
    line[used++] = '\n';
    SYS(NR_write, 2, line, used, 0, 0, 0);
}

void die(const char *format, ...)
{
    console_dump(); // first, so that the last line on stderr is our reason
    va_list args;
    va_start(args, format);
    print(format, args);
    va_end(args);
    output_discard();
    SYS(NR_exit_group, 1, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}

struct timespec64 clock_now(int clock)
{
    struct timespec64 now = {0, 0};
    SYS(NR_clock_gettime64, clock, &now, 0, 0, 0, 0);
    return now;
}

void futex_wait(u32 *word, u32 expected)
{
    SYS(NR_futex, word, FUTEX_WAIT_PRIVATE, expected, 0, 0, 0);
}

void futex_wake(u32 *word, u32 count) { SYS(NR_futex, word, FUTEX_WAKE_PRIVATE, count, 0, 0, 0); }

bool try_lock(Lock *l)
{
    u32 free = 0;
    return __atomic_compare_exchange_n(l, &free, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void lock(Lock *l)
{
    if (try_lock(l))
        return;
    // Mark it contended before sleeping, so the holder knows to wake someone.
    while (__atomic_exchange_n(l, 2, __ATOMIC_ACQUIRE))
        futex_wait(l, 2);
}

void unlock(Lock *l)
{
    if (__atomic_exchange_n(l, 0, __ATOMIC_RELEASE) == 2)
        futex_wake(l, 1);
}
