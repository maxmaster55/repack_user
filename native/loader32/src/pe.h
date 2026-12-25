// Loads 32-bit Windows programs and DLLs into memory.
#pragma once

#include "windows.h"

// Maps the program and binds its imports. DLLs come from the same directory.
void pe_load_program(const char *path);

u32 pe_stack_size(void);
bool pe_has_dll(void);
const char *pe_program_name(void); // file name without the directory

// Runs the program's entry point; does not return.
_Noreturn void pe_run_program(void *unused);

// Names the module and offset of an address, for crash messages.
const char *pe_describe(u32 address, u32 *offset);

Handle WINAPI LoadLibraryA(const char *name);
Handle WINAPI LoadLibraryExA(const char *name, Handle file, u32 flags);
Handle WINAPI LoadLibraryExW(const u16 *name, Handle file, u32 flags);
u32 WINAPI FreeLibrary(Handle module);
Handle WINAPI GetModuleHandleA(const char *name);
Handle WINAPI GetModuleHandleW(const u16 *name);
u32 WINAPI GetModuleHandleExA(u32 flags, const char *name, Handle *module);
u32 WINAPI GetModuleHandleExW(u32 flags, const u16 *name, Handle *module);
void *WINAPI GetProcAddress(Handle module, const char *name);
u32 WINAPI GetModuleFileNameA(Handle module, char *name, u32 size);
_Noreturn void WINAPI ExitProcess(u32 code);
u32 WINAPI TerminateProcess(Handle process, u32 code);
