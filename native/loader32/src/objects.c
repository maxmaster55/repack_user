#include "objects.h"

#include "files.h"
#include "pe.h"

// entry.S
_Noreturn void run_on_stack(void *stack_top, void (*function)(void *), void *argument);
long start_thread(u32 flags, void *stack_top, void *thread_area, void (*function)(void *),
                  void *argument);
_Noreturn void free_stack_and_exit(void *stack, u32 size);

enum {
    CLONE_VM = 0x100,
    CLONE_FS = 0x200,
    CLONE_FILES = 0x400,
    CLONE_SIGHAND = 0x800,
    CLONE_THREAD = 0x10000,
    CLONE_SYSVSEM = 0x40000,
    CLONE_SETTLS = 0x80000,
};

enum { INFINITE = 0xffffffff, WAIT_OBJECT_0 = 0, WAIT_TIMEOUT = 0x102, WAIT_FAILED = 0xffffffff };
enum { STACK_SIZE_PARAM_IS_A_RESERVATION = 0x10000 };

// ---- Handles ----

typedef enum { FREE, EVENT, THREAD } Kind;

typedef struct {
    Kind kind;
    u32 references;
    u32 signaled; // futex word
    bool stays_signaled;
    ThreadFunction function; // threads only, from here
    void *argument;
    u8 *stack;
    u32 stack_size;
    Teb *teb;
} Object;

enum { OBJECTS = 1024, FIRST_HANDLE = 0x100 };
static Lock object_lock;
static Object objects[OBJECTS];

static Object *new_object(Kind kind, u32 references)
{
    lock(&object_lock);
    Object *object = objects;
    while (object < objects + OBJECTS && object->kind != FREE)
        object++;
    if (object == objects + OBJECTS)
        die("too many open handles");
    *object = (Object){.kind = kind, .references = references};
    unlock(&object_lock);
    return object;
}

static Handle handle_of(const Object *object) { return FIRST_HANDLE + 4 * (object - objects); }

static Object *object_of(Handle handle)
{
    u32 index = (handle - FIRST_HANDLE) / 4;
    if (handle % 4 || index >= OBJECTS || objects[index].kind == FREE)
        return NULL;
    return &objects[index];
}

static void release(Object *object)
{
    lock(&object_lock);
    if (!--object->references)
        object->kind = FREE;
    unlock(&object_lock);
}

u32 WINAPI CloseHandle(Handle handle)
{
    if (file_close(handle))
        return 1;
    Object *object = object_of(handle);
    if (!object)
        return fail(ERROR_INVALID_HANDLE);
    release(object);
    return 1;
}

static void signal(Object *object)
{
    __atomic_store_n(&object->signaled, 1, __ATOMIC_RELEASE);
    futex_wake(&object->signaled, object->stays_signaled ? 0x7fffffff : 1);
}

Handle WINAPI CreateEventA(void *security, u32 manual, u32 initial, const char *name)
{
    (void)security, (void)name;
    Object *event = new_object(EVENT, 1);
    event->stays_signaled = manual;
    event->signaled = !!initial;
    return handle_of(event);
}

u32 WINAPI SetEvent(Handle handle)
{
    Object *event = object_of(handle);
    if (!event || event->kind != EVENT)
        return fail(ERROR_INVALID_HANDLE);
    signal(event);
    return 1;
}

u32 WINAPI WaitForSingleObject(Handle handle, u32 milliseconds)
{
    Object *object = object_of(handle);
    if (!object) {
        fail(ERROR_INVALID_HANDLE);
        return WAIT_FAILED;
    }
    if (milliseconds && milliseconds != INFINITE)
        die("waiting with a time limit is not implemented");
    for (;;) {
        u32 one = 1;
        if (object->stays_signaled
                ? __atomic_load_n(&object->signaled, __ATOMIC_ACQUIRE)
                : __atomic_compare_exchange_n(&object->signaled, &one, 0, false, __ATOMIC_ACQUIRE,
                                              __ATOMIC_RELAXED))
            return WAIT_OBJECT_0;
        if (!milliseconds)
            return WAIT_TIMEOUT;
        futex_wait(&object->signaled, 0);
    }
}

// ---- Threads ----

// The kernel's struct user_desc: a segment for the fs register.
typedef struct {
    u32 entry;
    u32 base;
    u32 limit;
    u32 flags;
} ThreadArea;
enum { SEGMENT_32BIT = 1, LIMIT_IN_PAGES = 1 << 4, SEGMENT_USABLE = 1 << 6 };

static u32 thread_entry; // descriptor table slot, the same in every thread

// Process environment block. Zeros satisfy the C runtimes, except that they
// follow the pointer to the process parameters when the program exits.
static u32 process_parameters[256];
static struct {
    u32 reserved1[4];
    u32 *process_parameters;
    u32 reserved2[251];
} peb = {.process_parameters = process_parameters};
_Static_assert(offsetof(typeof(peb), process_parameters) == 0x10, "PEB layout");

static ThreadArea thread_area(const Teb *teb, u32 entry)
{
    return (ThreadArea){entry, (u32)teb, 0xfffff, SEGMENT_32BIT | LIMIT_IN_PAGES | SEGMENT_USABLE};
}

// Allocates a stack with a guard page below it and the TEB above it.
static Teb *new_stack(u32 size, u8 **stack, u32 *total)
{
    size = align_up(size, PAGE_SIZE);
    u32 teb_size = align_up(sizeof(Teb), PAGE_SIZE);
    *total = PAGE_SIZE + size + teb_size;
    *stack = map_memory(0, *total, PROT_READ | PROT_WRITE);
    if (!*stack)
        return NULL;
    SYS(NR_mprotect, *stack, PAGE_SIZE, 0, 0, 0, 0);
    Teb *teb = (Teb *)(*stack + PAGE_SIZE + size);
    teb->exception_list = 0xffffffff;
    teb->stack_base = (u32)teb;
    teb->stack_limit = (u32)*stack + PAGE_SIZE;
    teb->self = teb;
    teb->process_id = SYS(NR_getpid, 0, 0, 0, 0, 0, 0);
    teb->peb = &peb;
    return teb;
}

// Puts the thread in the state Windows starts threads with.
static void enter_windows_state(void)
{
    u32 selector = thread_entry << 3 | 3;
    __asm__ volatile("movl %0, %%fs" : : "r"(selector));
    // x87 with 53-bit precision (Linux uses 64): old compilers do their
    // arithmetic there, and other rounding would change decoded data.
    u16 control = 0x027f;
    u32 mxcsr = 0x1f80;
    __asm__ volatile("fninit; fldcw %0; ldmxcsr %1" : : "m"(control), "m"(mxcsr));
}

void run_main_thread(u32 stack_size, void (*function)(void *), void *argument)
{
    u8 *stack;
    u32 total;
    Teb *teb = new_stack(stack_size, &stack, &total);
    if (!teb)
        die("not enough memory for the stack");
    teb->thread_id = teb->process_id;
    ThreadArea area = thread_area(teb, -1); // let the kernel choose the entry
    if (sys_failed(SYS(NR_set_thread_area, &area, 0, 0, 0, 0, 0)))
        die("cannot set up thread data");
    thread_entry = area.entry;
    enter_windows_state();
    run_on_stack(teb, function, argument);
}

static Object *current_thread(void)
{
    for (Object *object = objects; object < objects + OBJECTS; object++)
        if (object->kind == THREAD && object->teb == current_teb())
            return object;
    die("the main thread cannot exit on its own");
}

void WINAPI ExitThread(u32 code)
{
    (void)code; // GetExitCodeThread is not implemented
    Object *thread = current_thread();
    u8 *stack = thread->stack;
    u32 size = thread->stack_size;
    // The object must no longer refer to this TEB: its address may be reused.
    thread->teb = NULL;
    signal(thread);
    release(thread);
    free_stack_and_exit(stack, size);
}

static void thread_main(void *argument)
{
    Object *thread = argument;
    enter_windows_state();
    ExitThread(thread->function(thread->argument));
}

Handle WINAPI CreateThread(void *security, u32 stack_size, ThreadFunction function, void *argument,
                           u32 flags, u32 *id)
{
    (void)security;
    static u32 last_id = 0x10000;
    if (flags & ~STACK_SIZE_PARAM_IS_A_RESERVATION)
        die("CreateThread flags %x are not supported", flags);
    if (pe_has_dll())
        die("threads together with DLLs are not supported"); // needs DLL_THREAD_ATTACH
    if (stack_size < pe_stack_size())
        stack_size = pe_stack_size();

    Object *thread = new_object(THREAD, 2); // the handle and the thread itself
    thread->stays_signaled = true;
    thread->function = function;
    thread->argument = argument;
    Teb *teb = new_stack(stack_size, &thread->stack, &thread->stack_size);
    if (!teb)
        die("not enough memory for a thread");
    thread->teb = teb;
    teb->thread_id = __atomic_add_fetch(&last_id, 4, __ATOMIC_RELAXED);
    if (id)
        *id = teb->thread_id;
    Handle handle = handle_of(thread);
    ThreadArea area = thread_area(teb, thread_entry);
    u32 clone_flags = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD |
                      CLONE_SYSVSEM | CLONE_SETTLS;
    if (sys_failed(start_thread(clone_flags, teb, &area, thread_main, thread)))
        die("cannot start a thread");
    return handle;
}

u32 WINAPI GetCurrentThreadId(void) { return current_teb()->thread_id; }

u32 WINAPI GetCurrentProcessId(void) { return current_teb()->process_id; }

// ---- Critical sections ----

void WINAPI InitializeCriticalSection(CriticalSection *section) { *section = (CriticalSection){0}; }

u32 WINAPI InitializeCriticalSectionAndSpinCount(CriticalSection *section, u32 spins)
{
    (void)spins;
    InitializeCriticalSection(section);
    return 1;
}

void WINAPI EnterCriticalSection(CriticalSection *section)
{
    u32 me = GetCurrentThreadId();
    // Only this thread ever stores its own id, so an unlocked read is safe.
    if (__atomic_load_n(&section->owner, __ATOMIC_RELAXED) != me) {
        lock(&section->lock);
        __atomic_store_n(&section->owner, me, __ATOMIC_RELAXED);
    }
    section->recursion++;
}

void WINAPI LeaveCriticalSection(CriticalSection *section)
{
    if (--section->recursion)
        return;
    __atomic_store_n(&section->owner, 0, __ATOMIC_RELAXED);
    unlock(&section->lock);
}

void WINAPI DeleteCriticalSection(CriticalSection *section) { InitializeCriticalSection(section); }

// ---- Thread-local storage ----

static u32 tls_used;

u32 WINAPI TlsAlloc(void)
{
    u32 slot = __atomic_fetch_add(&tls_used, 1, __ATOMIC_RELAXED);
    if (slot >= TLS_SLOTS)
        die("out of thread-local storage slots");
    return slot;
}

void *WINAPI TlsGetValue(u32 slot)
{
    if (slot >= TLS_SLOTS)
        return (void *)fail(ERROR_INVALID_PARAMETER);
    fail(0); // NULL is a valid value, so callers check the last error
    return current_teb()->tls[slot];
}

u32 WINAPI TlsSetValue(u32 slot, void *value)
{
    if (slot >= TLS_SLOTS)
        return fail(ERROR_INVALID_PARAMETER);
    current_teb()->tls[slot] = value;
    return 1;
}

// Slots are not reused, which would require clearing them in every thread.
u32 WINAPI TlsFree(u32 slot) { return slot < TLS_SLOTS ? 1 : fail(ERROR_INVALID_PARAMETER); }

i32 WINAPI InterlockedIncrement(i32 *value)
{
    return __atomic_add_fetch(value, 1, __ATOMIC_SEQ_CST);
}

i32 WINAPI InterlockedDecrement(i32 *value)
{
    return __atomic_sub_fetch(value, 1, __ATOMIC_SEQ_CST);
}
