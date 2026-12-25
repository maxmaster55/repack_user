// The Windows ABI pieces shared by the API implementation files.
#pragma once

#include "runtime.h"

#define WINAPI __attribute__((stdcall))

typedef u32 Handle;
#define INVALID_HANDLE 0xffffffffu
#define CURRENT_PROCESS 0xffffffffu

enum {
    ERROR_FILE_NOT_FOUND = 2,
    ERROR_ACCESS_DENIED = 5,
    ERROR_INVALID_HANDLE = 6,
    ERROR_NOT_ENOUGH_MEMORY = 8,
    ERROR_WRITE_FAULT = 29,
    ERROR_READ_FAULT = 30,
    ERROR_NOT_SUPPORTED = 50,
    ERROR_FILE_EXISTS = 80,
    ERROR_INVALID_PARAMETER = 87,
    ERROR_INSUFFICIENT_BUFFER = 122,
    ERROR_MOD_NOT_FOUND = 126,
    ERROR_PROC_NOT_FOUND = 127,
    ERROR_NEGATIVE_SEEK = 131,
};

enum { TLS_SLOTS = 64 };

// Thread environment block. Windows code reads it through the fs segment;
// structured exception handling keeps its handler chain in the first field.
typedef struct Teb {
    u32 exception_list;
    u32 stack_base;  // highest address
    u32 stack_limit; // lowest address
    u32 reserved1[3];
    struct Teb *self;
    u32 reserved2;
    u32 process_id;
    u32 thread_id;
    u32 reserved3;
    void *static_tls;
    void *peb;
    u32 last_error;
    u8 reserved4[0xe10 - 0x38];
    void *tls[TLS_SLOTS];
} Teb;
_Static_assert(offsetof(Teb, self) == 0x18, "TEB layout");
_Static_assert(offsetof(Teb, thread_id) == 0x24, "TEB layout");
_Static_assert(offsetof(Teb, last_error) == 0x34, "TEB layout");
_Static_assert(offsetof(Teb, tls) == 0xe10, "TEB layout");

static inline Teb *current_teb(void)
{
    Teb *teb;
    __asm__("movl %%fs:0x18, %0" : "=r"(teb));
    return teb;
}

// Records an error and returns 0, which is FALSE or NULL for most functions.
static inline u32 fail(u32 error)
{
    current_teb()->last_error = error;
    return 0;
}

typedef struct {
    const char *name;
    void *function;
} Export;

// Looks up an implemented KERNEL32 function; NULL if there is none (exports.c).
void *find_export(const char *name);
