// Handles: reference-counted objects, their names, and waiting on them.
#pragma once

#include <dirent.h>
#include <pthread.h>

#include "runtime.h"

typedef enum {
    OBJECT_ANY,
    OBJECT_FILE,
    OBJECT_FIND,
    OBJECT_EVENT,
    OBJECT_SEMAPHORE,
    OBJECT_THREAD,
    OBJECT_MAPPING,
} ObjectType;

typedef enum {
    FILE_CONSOLE,
    FILE_SEEKABLE,   // `fd` read and written at `position`
    FILE_SEQUENTIAL, // the packed data as it arrives; seeks change nothing
    FILE_OUTPUT,     // the decoded data
} FileKind;

typedef struct Object {
    ObjectType type;
    int references;
    char *name; // NULL for unnamed objects
    struct Object *next_named;
    union {
        struct {
            FileKind kind;
            int fd;
            u64 position, size;
        } file;
        struct {
            bool manual_reset;
        } event;
        struct {
            i32 maximum;
        } semaphore;
        struct {
            u32 id, exit_code;
            bool suspended;
            WINAPI u32 (*start)(void *);
            void *argument;
        } thread;
        struct {
            void *memory;
            size_t size;
        } mapping;
    };
    i32 signals; // waits succeed while this is above zero
} Object;

// A new object with one reference. A name makes it visible to object_open.
Object *object_new(ObjectType type, const char *name);

// The named object with one more reference, or NULL.
Object *object_open(ObjectType type, const char *name);

// The object behind a handle; an invalid one is a loader bug, so it is fatal.
Object *object_from_handle(void *handle, ObjectType type);

void object_retain(Object *object);
void object_release(Object *object);

void object_lock(void);
void object_unlock(void);
void object_signal_locked(Object *object); // wake waiters after changing `signals`

void event_set(Object *event);
void event_wait(Object *event);

extern const Export objects_exports[];
