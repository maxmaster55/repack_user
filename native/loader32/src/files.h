// Files and console as seen by the Windows program.
//
// The program can reach exactly two files: the input and the output, which it
// knows by fixed names. Nothing else in the file system can be opened, so
// parallel instances never share a path and no temporary files are needed.
#pragma once

#include "windows.h"

// Opens the real files. The names are what the program will use for them.
void files_open(const char *input_path, const char *input_name, const char *output_path,
                const char *output_name);

// Deletes a partly written output; does nothing before files_open.
void output_discard(void);

// Exits: checks that the program really produced output.
_Noreturn void files_finish(u32 exit_code);

// Prints the end of what the program wrote to its console.
void console_dump(void);

u32 WINAPI CreateFileA(const char *name, u32 access, u32 share, void *security, u32 disposition,
                       u32 flags, Handle template);
u32 WINAPI CreateFileW(const u16 *name, u32 access, u32 share, void *security, u32 disposition,
                       u32 flags, Handle template);
u32 WINAPI DeleteFileA(const char *name);
u32 WINAPI FindFirstFileExA(const char *name, u32 level, void *data, u32 op, void *filter,
                            u32 flags);
u32 WINAPI ReadFile(Handle file, void *buffer, u32 size, u32 *done, void *overlapped);
u32 WINAPI WriteFile(Handle file, const void *buffer, u32 size, u32 *done, void *overlapped);
u32 WINAPI SetFilePointer(Handle file, i32 low, i32 *high, u32 origin);
u32 WINAPI SetFilePointerEx(Handle file, i64 distance, i64 *position, u32 origin);
u32 WINAPI SetEndOfFile(Handle file);
u32 WINAPI FlushFileBuffers(Handle file);
u32 WINAPI GetFileType(Handle file);
u32 WINAPI GetStdHandle(u32 which);
u32 WINAPI SetStdHandle(u32 which, Handle file);
bool file_close(Handle file); // false if this is not a file handle
