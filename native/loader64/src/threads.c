#include "threads.h"

#include <asm/prctl.h>
#include <errno.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include "pe.h"

_Thread_local Object *current_thread;
static _Thread_local jmp_buf *thread_exit_point;

enum { MIN_STACK = 1 << 20, OUR_STACK = 256 << 10 }; // room for the emulated functions
enum { THREAD_SUSPENDED = 4 };

// Windows code finds this block, the TEB, through the GS register, which Linux
// leaves alone. Only the fields compilers and C libraries read are filled in.
typedef struct {
    u64 exception_list, stack_base, stack_limit, subsystem_tib, fiber, user;
    void *self;
    u64 environment, process_id, thread_id, rpc;
    void **tls; // one entry per module; ours is the only one
    void *process_block;
    u8 rest[8192 - 13 * 8];
} ThreadBlock;
_Static_assert(offsetof(ThreadBlock, tls) == 0x58, "TEB layout");
_Static_assert(offsetof(ThreadBlock, process_block) == 0x60, "TEB layout");

typedef struct {
    u64 flags, mutant;
    void *image_base, *loader_data, *parameters;
    u8 rest[4096 - 5 * 8];
} ProcessBlock;

typedef struct {
    ThreadBlock block;
    u8 signal_stack[64 << 10];
    void *tls;
    _Alignas(16) u8 tls_data[];
} ThreadMemory;

static size_t thread_memory_size(void)
{
    return sizeof(ThreadMemory) + pe_tls_size();
}

static ThreadMemory *enter_windows_thread(void)
{
    static u8 process_parameters[4096];
    static ProcessBlock process_block;
    process_block.image_base = pe_base();
    process_block.parameters = process_parameters;

    ThreadMemory *memory = mmap(NULL, thread_memory_size(), PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
        die("cannot allocate a thread block: %s", strerror(errno));
    memory->tls = memory->tls_data;
    pe_tls_copy(memory->tls_data);

    void *stack;
    size_t stack_size;
    pthread_attr_t attributes;
    if (pthread_getattr_np(pthread_self(), &attributes) ||
        pthread_attr_getstack(&attributes, &stack, &stack_size))
        die("cannot find the thread's stack");
    pthread_attr_destroy(&attributes);

    ThreadBlock *block = &memory->block;
    block->stack_base = (u64)stack + stack_size;
    block->stack_limit = (u64)stack;
    block->self = block;
    block->process_id = getpid();
    block->thread_id = current_thread->thread.id;
    block->tls = &memory->tls;
    block->process_block = &process_block;
    if (syscall(SYS_arch_prctl, ARCH_SET_GS, block))
        die("cannot set up the thread block: %s", strerror(errno));

    stack_t signal_stack = {.ss_sp = memory->signal_stack, .ss_size = sizeof memory->signal_stack};
    sigaltstack(&signal_stack, NULL);

    // Windows starts threads with x87 rounding to 53 bits, Linux with 64.
    u16 x87_control = 0x27f;
    __asm__ volatile("fldcw %0" : : "m"(x87_control));
    return memory;
}

static void leave_windows_thread(ThreadMemory *memory)
{
    stack_t disable = {.ss_flags = SS_DISABLE};
    sigaltstack(&disable, NULL);
    syscall(SYS_arch_prctl, ARCH_SET_GS, 0);
    munmap(memory, thread_memory_size());
}

static pthread_cond_t resumed = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t resume_lock = PTHREAD_MUTEX_INITIALIZER;

static void *thread_main(void *argument)
{
    Object *thread = argument;
    current_thread = thread;
    pthread_mutex_lock(&resume_lock);
    while (thread->thread.suspended)
        pthread_cond_wait(&resumed, &resume_lock);
    pthread_mutex_unlock(&resume_lock);

    ThreadMemory *memory = enter_windows_thread();
    if (!thread->thread.start)
        pe_run();
    jmp_buf exit_point;
    thread_exit_point = &exit_point;
    if (!setjmp(exit_point)) {
        pe_notify(DLL_THREAD_ATTACH);
        thread->thread.exit_code = thread->thread.start(thread->thread.argument);
    }
    pe_notify(DLL_THREAD_DETACH);
    leave_windows_thread(memory);

    object_lock();
    thread->signals = 1;
    object_signal_locked(thread);
    object_unlock();
    object_release(thread);
    return NULL;
}

// The object starts with two references: the caller's handle and the running thread.
static Object *start_thread(WINAPI u32 (*start)(void *), void *argument, size_t stack,
                            bool suspended)
{
    static u32 last_id = 0x100;
    Object *thread = object_new(OBJECT_THREAD, NULL);
    thread->references = 2;
    thread->thread.id = __atomic_add_fetch(&last_id, 4, __ATOMIC_RELAXED);
    thread->thread.exit_code = STILL_ACTIVE;
    thread->thread.start = start;
    thread->thread.argument = argument;
    thread->thread.suspended = suspended;

    if (stack < pe_stack_size())
        stack = pe_stack_size();
    if (stack < MIN_STACK)
        stack = MIN_STACK;
    stack = (stack + OUR_STACK + 4095) & ~(size_t)4095;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t id;
    if (pthread_attr_setstacksize(&attributes, stack) ||
        pthread_create(&id, &attributes, thread_main, thread))
        die("cannot start a thread");
    pthread_attr_destroy(&attributes);
    return thread;
}

void threads_start_program(void)
{
    start_thread(NULL, NULL, 0, false);
}

static void report_crash(int signal, siginfo_t *info, void *context)
{
    char at[64];
    pe_describe_address(((ucontext_t *)context)->uc_mcontext.gregs[REG_RIP], at, sizeof at);
    die("the program crashed: %s at %s, address %p", strsignal(signal), at, info->si_addr);
}

void threads_catch_crashes(void)
{
    struct sigaction action = {.sa_sigaction = report_crash, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    static const int signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP};
    for (size_t i = 0; i < sizeof signals / sizeof *signals; i++)
        sigaction(signals[i], &action, NULL);
}

static WINAPI void *CreateThread(void *security, u64 stack, WINAPI u32 (*start)(void *),
                                 void *argument, u32 flags, u32 *id)
{
    (void)security;
    Object *thread = start_thread(start, argument, stack, flags & THREAD_SUSPENDED);
    if (id)
        *id = thread->thread.id; // our caller still owns a reference
    return thread;
}

static WINAPI void *beginthreadex(void *security, u32 stack, WINAPI u32 (*start)(void *),
                                  void *argument, u32 flags, u32 *id)
{
    return CreateThread(security, stack, start, argument, flags, id);
}

static WINAPI void ExitThread(u32 code)
{
    if (!thread_exit_point)
        die("the program ended its main thread but not the process");
    current_thread->thread.exit_code = code;
    longjmp(*thread_exit_point, 1);
}

static WINAPI u32 ResumeThread(void *handle)
{
    Object *thread = object_from_handle(handle, OBJECT_THREAD);
    pthread_mutex_lock(&resume_lock);
    bool was_suspended = thread->thread.suspended;
    thread->thread.suspended = false;
    pthread_cond_broadcast(&resumed);
    pthread_mutex_unlock(&resume_lock);
    return was_suspended;
}

static WINAPI u32 GetCurrentThreadId(void)
{
    return current_thread->thread.id;
}

// Priorities only matter between programs, and ours is run with nice as a whole.
static WINAPI int GetThreadPriority(void *thread)
{
    (void)thread;
    return 0;
}

static WINAPI int SetThreadPriority(void *thread, int priority)
{
    (void)thread, (void)priority;
    return 1;
}

static WINAPI void Sleep(u32 milliseconds)
{
    if (!milliseconds) {
        sched_yield();
        return;
    }
    struct timespec left = {milliseconds / 1000, milliseconds % 1000 * 1000000L};
    while (nanosleep(&left, &left) && errno == EINTR)
        ;
}

static WINAPI u32 TlsAlloc(void)
{
    pthread_key_t key;
    return pthread_key_create(&key, NULL) ? 0xffffffff : key;
}

static WINAPI int TlsFree(u32 key)
{
    return !pthread_key_delete(key);
}

static WINAPI void *TlsGetValue(u32 key)
{
    last_error = 0;
    return pthread_getspecific(key);
}

static WINAPI int TlsSetValue(u32 key, void *value)
{
    return !pthread_setspecific(key, value);
}

// A CRITICAL_SECTION is 40 bytes the program owns, and a glibc mutex just fits.
typedef pthread_mutex_t CriticalSection;
_Static_assert(sizeof(CriticalSection) <= 40, "a mutex must fit in a CRITICAL_SECTION");

static WINAPI void InitializeCriticalSection(CriticalSection *section)
{
    pthread_mutexattr_t attributes;
    pthread_mutexattr_init(&attributes);
    pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(section, &attributes);
    pthread_mutexattr_destroy(&attributes);
}

static WINAPI int InitializeCriticalSectionAndSpinCount(CriticalSection *section, u32 spins)
{
    (void)spins;
    InitializeCriticalSection(section);
    return 1;
}

static WINAPI void EnterCriticalSection(CriticalSection *section)
{
    pthread_mutex_lock(section);
}

static WINAPI int TryEnterCriticalSection(CriticalSection *section)
{
    return !pthread_mutex_trylock(section);
}

static WINAPI void LeaveCriticalSection(CriticalSection *section)
{
    pthread_mutex_unlock(section);
}

static WINAPI void DeleteCriticalSection(CriticalSection *section)
{
    pthread_mutex_destroy(section);
}

const Export threads_exports[] = {
    EXPORT(CreateThread),
    {"_beginthreadex", beginthreadex},
    EXPORT(ExitThread),
    {"_endthreadex", ExitThread},
    EXPORT(ResumeThread),
    EXPORT(GetCurrentThreadId),
    EXPORT(GetThreadPriority),
    EXPORT(SetThreadPriority),
    EXPORT(Sleep),
    EXPORT(TlsAlloc),
    EXPORT(TlsFree),
    EXPORT(TlsGetValue),
    EXPORT(TlsSetValue),
    EXPORT(InitializeCriticalSection),
    EXPORT(InitializeCriticalSectionAndSpinCount),
    EXPORT(EnterCriticalSection),
    EXPORT(TryEnterCriticalSection),
    EXPORT(LeaveCriticalSection),
    EXPORT(DeleteCriticalSection),
    {0},
};
