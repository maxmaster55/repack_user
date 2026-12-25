// Threads, events, critical sections and thread-local storage.
#pragma once

#include "windows.h"

// Runs `function` as the main thread on a stack of the size the program asks for.
_Noreturn void run_main_thread(u32 stack_size, void (*function)(void *), void *argument);

typedef struct {
    void *debug_info;
    Lock lock; // Windows calls this LockCount; programs only use the functions
    u32 recursion;
    u32 owner;
    u32 reserved[2];
} CriticalSection;
_Static_assert(sizeof(CriticalSection) == 24, "CRITICAL_SECTION layout");

typedef u32(WINAPI *ThreadFunction)(void *argument);

Handle WINAPI CreateThread(void *security, u32 stack_size, ThreadFunction function, void *argument,
                           u32 flags, u32 *id);
_Noreturn void WINAPI ExitThread(u32 code);
Handle WINAPI CreateEventA(void *security, u32 manual, u32 initial, const char *name);
u32 WINAPI SetEvent(Handle event);
u32 WINAPI WaitForSingleObject(Handle object, u32 milliseconds);
u32 WINAPI CloseHandle(Handle handle);
void WINAPI InitializeCriticalSection(CriticalSection *section);
u32 WINAPI InitializeCriticalSectionAndSpinCount(CriticalSection *section, u32 spins);
void WINAPI EnterCriticalSection(CriticalSection *section);
void WINAPI LeaveCriticalSection(CriticalSection *section);
void WINAPI DeleteCriticalSection(CriticalSection *section);
u32 WINAPI TlsAlloc(void);
void *WINAPI TlsGetValue(u32 slot);
u32 WINAPI TlsSetValue(u32 slot, void *value);
u32 WINAPI TlsFree(u32 slot);
u32 WINAPI GetCurrentThreadId(void);
u32 WINAPI GetCurrentProcessId(void);
i32 WINAPI InterlockedIncrement(i32 *value);
i32 WINAPI InterlockedDecrement(i32 *value);
