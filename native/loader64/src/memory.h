// Windows memory: VirtualAlloc, the process heap and named shared memory.
#pragma once

#include "runtime.h"

enum {
    PAGE_NOACCESS = 0x01,
    PAGE_READONLY = 0x02,
    PAGE_READWRITE = 0x04,
    PAGE_EXECUTE = 0x10,
    PAGE_EXECUTE_READ = 0x20,
    PAGE_EXECUTE_READWRITE = 0x40,
    PAGE_EXECUTE_WRITECOPY = 0x80,
};

// The PROT_* bits for a PAGE_* value.
int unix_protection(u32 protection);

extern const Export memory_exports[];
