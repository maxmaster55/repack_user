// Windows heap and virtual memory functions on top of mmap.
#pragma once

#include "windows.h"

Handle WINAPI GetProcessHeap(void);
Handle WINAPI HeapCreate(u32 options, u32 initial, u32 maximum);
u32 WINAPI HeapDestroy(Handle heap);
void *WINAPI HeapAlloc(Handle heap, u32 flags, u32 size);
void *WINAPI HeapReAlloc(Handle heap, u32 flags, void *memory, u32 size);
u32 WINAPI HeapFree(Handle heap, u32 flags, void *memory);
u32 WINAPI HeapSize(Handle heap, u32 flags, const void *memory);
void *WINAPI VirtualAlloc(void *address, u32 size, u32 type, u32 protection);
u32 WINAPI VirtualFree(void *address, u32 size, u32 type);
u32 WINAPI VirtualProtect(void *address, u32 size, u32 protection, u32 *old);
