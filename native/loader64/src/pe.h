// Loads one x64 Windows program into this process.
#pragma once

#include "runtime.h"

// Map the program, connect its imports and protect its sections.
void pe_load(const char *path);

// Run the program on the calling thread, which must be one from threads.h.
_Noreturn void pe_run(void);

void *pe_base(void);
u32 pe_stack_size(void);

// Static thread-local storage, and the calls Windows makes as threads come and go.
size_t pe_tls_size(void);
void pe_tls_copy(void *to);
void pe_notify(u32 reason);

// "RVA 0x1234" or "outside the program", for crash messages.
void pe_describe_address(u64 address, char *text, size_t size);

extern const Export pe_exports[];
