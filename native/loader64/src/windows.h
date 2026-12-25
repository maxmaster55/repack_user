// The few Windows types and constants the emulated functions need.
#pragma once

#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t i32;
typedef int64_t i64;

// Everything Windows code calls, or that we call in it, uses its calling convention.
#define WINAPI __attribute__((ms_abi))

#define INVALID_HANDLE ((void *)-1)

enum {
    ERROR_FILE_NOT_FOUND = 2,
    ERROR_NOT_ENOUGH_MEMORY = 8,
    ERROR_NO_MORE_FILES = 18,
    ERROR_INVALID_PARAMETER = 87,
    ERROR_INSUFFICIENT_BUFFER = 122,
    ERROR_MOD_NOT_FOUND = 126,
    ERROR_PROC_NOT_FOUND = 127,
    ERROR_ENVVAR_NOT_FOUND = 203,
    ERROR_TOO_MANY_POSTS = 298,
};

enum { WAIT_TIMEOUT = 0x102, STILL_ACTIVE = 0x103, INFINITE = 0xffffffff };
enum { GENERIC_WRITE = 0x40000000 };
enum { CREATE_NEW = 1, CREATE_ALWAYS = 2, OPEN_EXISTING = 3 };
enum { DLL_PROCESS_ATTACH = 1, DLL_THREAD_ATTACH = 2, DLL_THREAD_DETACH = 3 };

// One function or variable a Windows program can import. Lists end with a NULL name.
typedef struct {
    const char *name;
    void *address;
} Export;

#define EXPORT(function) {#function, function}
