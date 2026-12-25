// Freestanding base layer: system calls, strings, messages and a lock.
//
// Why no C library: the decoders are 32-bit, so their code needs a 32-bit
// process (or a 64-bit one that switches code segments on every call). NixOS
// has no 32-bit glibc or libgcc installed, and fetching a multilib toolchain is
// a large download. The normal gcc can however emit and link i386 code, and the
// kernel runs it, so the loader is a static ELF that talks to the kernel
// directly. It needs a kernel with 32-bit emulation (CONFIG_IA32_EMULATION).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t i32;
typedef int64_t i64;

// Raw system call; returns a negative errno value on failure (entry.S).
long sys_call(long number, long a, long b, long c, long d, long e, long f);
#define SYS(number, a, b, c, d, e, f)                                                              \
    sys_call(number, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))

static inline bool sys_failed(long result) { return (unsigned long)result > -4096UL; }

// i386 system call numbers.
enum {
    NR_exit = 1,
    NR_read = 3,
    NR_write = 4,
    NR_open = 5,
    NR_close = 6,
    NR_unlink = 10,
    NR_getpid = 20,
    NR_munmap = 91,
    NR_clone = 120,
    NR_mprotect = 125,
    NR_llseek = 140,
    NR_mremap = 163,
    NR_rt_sigaction = 174,
    NR_sigaltstack = 186,
    NR_mmap2 = 192,
    NR_ftruncate64 = 194,
    NR_fstat64 = 197,
    NR_madvise = 219,
    NR_futex = 240,
    NR_set_thread_area = 243,
    NR_exit_group = 252,
    NR_clock_gettime64 = 403,
};

enum { PROT_READ = 1, PROT_WRITE = 2, PROT_EXEC = 4 };

enum { PAGE_SIZE = 4096 };

// Anonymous zeroed memory, or NULL. `at` is an exact address, or 0 for anywhere.
void *map_memory(u32 at, u32 size, int prot);
void unmap_memory(void *address, u32 size);

static inline u32 align_up(u32 value, u32 alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

void *memcpy(void *restrict to, const void *restrict from, size_t size);
void *memset(void *to, int value, size_t size);
int memcmp(const void *a, const void *b, size_t size);
size_t strlen(const char *text);
int strcmp(const char *a, const char *b);
bool equal_ignoring_case(const char *a, const char *b);
const char *file_name_of(const char *path); // after the last / or backslash

// Copies text, always terminated; false if it did not fit.
bool copy_text(char *to, size_t capacity, const char *from);

// Ends the loader with exit code 1: prints the message on stderr and removes the
// output file. Formats: %s, %d (signed), %u, %x.
_Noreturn void die(const char *format, ...);

struct timespec64 {
    i64 seconds;
    i64 nanoseconds;
};
enum { CLOCK_REALTIME = 0, CLOCK_MONOTONIC = 1 };
struct timespec64 clock_now(int clock);

// Futex lock: 0 free, 1 held, 2 held with waiters.
typedef u32 Lock;
void lock(Lock *l);
bool try_lock(Lock *l);
void unlock(Lock *l);
void futex_wait(u32 *word, u32 expected);
void futex_wake(u32 *word, u32 count);
