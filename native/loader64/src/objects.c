#include "objects.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "threads.h"

#define CURRENT_PROCESS INVALID_HANDLE
#define CURRENT_THREAD ((void *)-2)

// A thread blocked on some objects; it wakes only when one of them is signalled.
typedef struct Waiter {
    void *const *handles;
    u32 count;
    pthread_cond_t wake;
    struct Waiter *next;
} Waiter;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; // guards everything below
static Waiter *waiters;
static Object *named_objects;

void object_lock(void)
{
    pthread_mutex_lock(&lock);
}

void object_unlock(void)
{
    pthread_mutex_unlock(&lock);
}

// Session prefixes make no difference inside one process.
static const char *plain_name(const char *name)
{
    if (!strncmp(name, "Global\\", 7))
        return name + 7;
    return strncmp(name, "Local\\", 6) ? name : name + 6;
}

Object *object_new(ObjectType type, const char *name)
{
    Object *object = calloc(1, sizeof *object);
    if (!object)
        die("out of memory");
    object->type = type;
    object->references = 1;
    if (name) {
        object->name = strdup(plain_name(name));
        if (!object->name)
            die("out of memory");
        object_lock();
        object->next_named = named_objects;
        named_objects = object;
        object_unlock();
    }
    return object;
}

Object *object_open(ObjectType type, const char *name)
{
    name = plain_name(name);
    object_lock();
    Object *object = named_objects;
    while (object && (object->type != type || strcmp(object->name, name)))
        object = object->next_named;
    if (object)
        object->references++;
    object_unlock();
    trace("open object %s: %s", name, object ? "found" : "missing");
    if (!object)
        last_error = ERROR_FILE_NOT_FOUND;
    return object;
}

Object *object_from_handle(void *handle, ObjectType type)
{
    if (handle == CURRENT_THREAD)
        handle = current_thread;
    Object *object = handle;
    if (!object || handle == INVALID_HANDLE || (type != OBJECT_ANY && object->type != type))
        die("the program used an invalid handle");
    return object;
}

void object_retain(Object *object)
{
    object_lock();
    object->references++;
    object_unlock();
}

void object_release(Object *object)
{
    object_lock();
    bool last = --object->references == 0;
    if (last && object->name) {
        Object **link = &named_objects;
        while (*link != object)
            link = &(*link)->next_named;
        *link = object->next_named;
    }
    object_unlock();
    if (!last)
        return;
    if (object->type == OBJECT_FILE && object->file.kind == FILE_SEEKABLE)
        close(object->file.fd);
    if (object->type == OBJECT_MAPPING)
        munmap(object->mapping.memory, object->mapping.size);
    free(object->name);
    free(object);
}

void object_signal_locked(Object *object)
{
    for (Waiter *waiter = waiters; waiter; waiter = waiter->next)
        for (u32 i = 0; i < waiter->count; i++)
            if (object_from_handle(waiter->handles[i], OBJECT_ANY) == object) {
                pthread_cond_signal(&waiter->wake);
                break;
            }
}

// A successful wait uses up one signal of a semaphore or automatic event.
static void consume_signal(Object *object)
{
    if (object->type == OBJECT_SEMAPHORE)
        object->signals--;
    else if (object->type == OBJECT_EVENT && !object->event.manual_reset)
        object->signals = 0;
}

static bool try_wait(u32 count, void *const *handles, bool all, u32 *result)
{
    u32 ready = 0, first = 0;
    for (u32 i = 0; i < count; i++)
        if (object_from_handle(handles[i], OBJECT_ANY)->signals > 0 && !ready++)
            first = i;
    if (ready < (all ? count : 1))
        return false;
    for (u32 i = 0; i < count; i++)
        if (all || i == first)
            consume_signal(object_from_handle(handles[i], OBJECT_ANY));
    *result = first;
    return true;
}

static struct timespec deadline_after(u32 milliseconds)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    time.tv_sec += milliseconds / 1000;
    time.tv_nsec += milliseconds % 1000 * 1000000L;
    if (time.tv_nsec >= 1000000000L) {
        time.tv_sec++;
        time.tv_nsec -= 1000000000L;
    }
    return time;
}

static WINAPI u32 WaitForMultipleObjects(u32 count, void *const *handles, int all, u32 milliseconds)
{
    u32 result = WAIT_TIMEOUT;
    object_lock();
    if (try_wait(count, handles, all, &result) || !milliseconds) {
        object_unlock();
        return result;
    }

    Waiter self = {.handles = handles, .count = count, .next = waiters};
    waiters = &self;
    pthread_condattr_t clock;
    pthread_condattr_init(&clock);
    pthread_condattr_setclock(&clock, CLOCK_MONOTONIC);
    pthread_cond_init(&self.wake, &clock);
    struct timespec deadline = deadline_after(milliseconds);
    do {
        if (milliseconds == INFINITE)
            pthread_cond_wait(&self.wake, &lock);
        else if (pthread_cond_timedwait(&self.wake, &lock, &deadline) == ETIMEDOUT) {
            try_wait(count, handles, all, &result);
            break;
        }
    } while (!try_wait(count, handles, all, &result));

    Waiter **link = &waiters;
    while (*link != &self)
        link = &(*link)->next;
    *link = self.next;
    object_unlock();
    pthread_cond_destroy(&self.wake);
    return result;
}

static WINAPI u32 WaitForSingleObject(void *handle, u32 milliseconds)
{
    return WaitForMultipleObjects(1, &handle, false, milliseconds);
}

static void set_signals(Object *object, i32 signals)
{
    object_lock();
    object->signals = signals;
    if (signals)
        object_signal_locked(object);
    object_unlock();
}

void event_set(Object *event)
{
    set_signals(event, 1);
}

void event_wait(Object *event)
{
    WaitForSingleObject(event, INFINITE);
}

static WINAPI void *CreateEventA(void *security, int manual_reset, int signalled, const char *name)
{
    (void)security;
    if (name)
        trace("create event %s", name);
    Object *event = object_new(OBJECT_EVENT, name);
    event->event.manual_reset = manual_reset;
    event->signals = signalled != 0;
    return event;
}

static WINAPI void *OpenEventA(u32 access, int inherit, const char *name)
{
    (void)access, (void)inherit;
    return object_open(OBJECT_EVENT, name);
}

static WINAPI int SetEvent(void *handle)
{
    event_set(object_from_handle(handle, OBJECT_EVENT));
    return 1;
}

static WINAPI int ResetEvent(void *handle)
{
    set_signals(object_from_handle(handle, OBJECT_EVENT), 0);
    return 1;
}

static WINAPI void *CreateSemaphoreA(void *security, i32 initial, i32 maximum, const char *name)
{
    (void)security;
    Object *semaphore = object_new(OBJECT_SEMAPHORE, name);
    semaphore->semaphore.maximum = maximum;
    semaphore->signals = initial;
    return semaphore;
}

static WINAPI int ReleaseSemaphore(void *handle, i32 count, i32 *previous)
{
    Object *semaphore = object_from_handle(handle, OBJECT_SEMAPHORE);
    object_lock();
    bool fits = count > 0 && count <= semaphore->semaphore.maximum - semaphore->signals;
    if (previous)
        *previous = semaphore->signals;
    if (fits) {
        semaphore->signals += count;
        object_signal_locked(semaphore);
    } else {
        last_error = ERROR_TOO_MANY_POSTS;
    }
    object_unlock();
    return fits;
}

static WINAPI int CloseHandle(void *handle)
{
    if (handle != CURRENT_THREAD && handle != CURRENT_PROCESS)
        object_release(object_from_handle(handle, OBJECT_ANY));
    return 1;
}

static WINAPI int DuplicateHandle(void *from_process, void *handle, void *to_process, void **copy,
                                  u32 access, int inherit, u32 options)
{
    (void)from_process, (void)to_process, (void)access, (void)inherit;
    enum { DUPLICATE_CLOSE_SOURCE = 1 };
    *copy = object_from_handle(handle, OBJECT_ANY); // turns CURRENT_THREAD into a real handle
    if (!(options & DUPLICATE_CLOSE_SOURCE) || handle == CURRENT_THREAD)
        object_retain(*copy);
    return 1;
}

static WINAPI int GetHandleInformation(void *handle, u32 *flags)
{
    *flags = 0;
    return handle && handle != INVALID_HANDLE;
}

static WINAPI void *GetCurrentProcess(void)
{
    return CURRENT_PROCESS;
}

static WINAPI void *GetCurrentThread(void)
{
    return CURRENT_THREAD;
}

const Export objects_exports[] = {
    EXPORT(WaitForMultipleObjects),
    EXPORT(WaitForSingleObject),
    EXPORT(CreateEventA),
    EXPORT(OpenEventA),
    EXPORT(SetEvent),
    EXPORT(ResetEvent),
    EXPORT(CreateSemaphoreA),
    EXPORT(ReleaseSemaphore),
    EXPORT(CloseHandle),
    EXPORT(DuplicateHandle),
    EXPORT(GetHandleInformation),
    EXPORT(GetCurrentProcess),
    EXPORT(GetCurrentThread),
    {0},
};
