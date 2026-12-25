// Process information, time, text conversion and other small functions that
// the C runtimes inside the programs call while starting up.
#pragma once

#include "windows.h"

void system_set_command_line(const char *command_line);

const char *WINAPI GetCommandLineA(void);
const u16 *WINAPI GetCommandLineW(void);
const char *WINAPI GetEnvironmentStringsA(void);
const u16 *WINAPI GetEnvironmentStringsW(void);
u32 WINAPI FreeEnvironmentStrings(void *strings);
u32 WINAPI GetEnvironmentVariableA(const char *name, char *value, u32 size);
void WINAPI GetStartupInfo(u32 *info);
u32 WINAPI GetVersion(void);
u32 WINAPI GetVersionExA(u32 *info);
void WINAPI GetSystemInfo(u8 *info);
Handle WINAPI GetCurrentProcess(void);
u32 WINAPI GetLastError(void);
void WINAPI SetLastError(u32 error);
u32 WINAPI SetHandleCount(u32 count);
u32 WINAPI IsProcessorFeaturePresent(u32 feature);
u32 WINAPI IsDebuggerPresent(void);
void *WINAPI SetUnhandledExceptionFilter(void *filter);
_Noreturn u32 WINAPI UnhandledExceptionFilter(u32 **pointers);
_Noreturn void WINAPI RaiseException(u32 code, u32 flags, u32 count, const u32 *arguments);
void WINAPI InitializeSListHead(u32 *head);
u32 WINAPI IsBadPointer(const void *address, u32 size);
u32 WINAPI IsBadCodePtr(const void *address);
u32 WINAPI QueryPerformanceCounter(i64 *count);
void WINAPI GetSystemTimeAsFileTime(i64 *time);
u32 WINAPI GetConsoleMode(Handle console, u32 *mode);
u32 WINAPI GetConsoleCP(void);
u32 WINAPI GetCodePage(void);
u32 WINAPI IsValidCodePage(u32 code_page);
u32 WINAPI GetCPInfo(u32 code_page, u32 *info);
u32 WINAPI GetThreadLocale(void);
u32 WINAPI GetLocaleInfoA(u32 locale, u32 type, char *data, i32 size);
i32 WINAPI MultiByteToWideChar(u32 code_page, u32 flags, const char *from, i32 length, u16 *to,
                               i32 capacity);
i32 WINAPI WideCharToMultiByte(u32 code_page, u32 flags, const u16 *from, i32 length, char *to,
                               i32 capacity, const char *replacement, u32 *replaced);
u32 WINAPI GetStringTypeA(u32 locale, u32 type, const char *text, i32 length, u16 *classes);
u32 WINAPI GetStringTypeW(u32 type, const u16 *text, i32 length, u16 *classes);
i32 WINAPI LCMapStringA(u32 locale, u32 flags, const char *from, i32 length, char *to,
                        i32 capacity);
i32 WINAPI LCMapStringW(u32 locale, u32 flags, const u16 *from, i32 length, u16 *to, i32 capacity);
