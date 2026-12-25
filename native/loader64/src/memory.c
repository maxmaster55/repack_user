#include "memory.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "objects.h"

enum { MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000, MEM_DECOMMIT = 0x4000, MEM_RELEASE = 0x8000 };
enum { MEM_LARGE_PAGES = 0x20000000 };
enum { PAGE = 4096, GRANULARITY = 64 << 10 };

// VirtualFree is not told the size, so every allocation is on this list.
typedef struct Allocation {
    u8 *address;
    u64 size;
    struct Allocation *next;
} Allocation;

static Allocation *allocations;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

int unix_protection(u32 protection)
{
    switch (protection & 0xff) {
    case PAGE_NOACCESS:
        return PROT_NONE;
    case PAGE_READONLY:
        return PROT_READ;
    case PAGE_READWRITE:
        return PROT_READ | PROT_WRITE;
    case PAGE_EXECUTE:
    case PAGE_EXECUTE_READ:
        return PROT_READ | PROT_EXEC;
    case PAGE_EXECUTE_READWRITE:
        return PROT_READ | PROT_WRITE | PROT_EXEC;
    default:
        die("unsupported memory protection 0x%x", protection);
    }
}

// Windows aligns allocations to 64 KB. (Asking for huge pages did not help lolz.)
static u8 *map_aligned(u64 size, int protection)
{
    u8 *start = mmap(NULL, size + GRANULARITY, protection,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (start == MAP_FAILED)
        return NULL;
    u8 *aligned = (u8 *)(((u64)start + GRANULARITY - 1) & ~(u64)(GRANULARITY - 1));
    if (aligned > start)
        munmap(start, aligned - start);
    munmap(aligned + size, start + GRANULARITY - aligned);
    return aligned;
}

static Allocation **find_allocation(const u8 *address)
{
    Allocation **link = &allocations;
    while (*link && (u64)(address - (*link)->address) >= (*link)->size)
        link = &(*link)->next;
    return link;
}

static void *allocate(u64 size, u32 type, u32 protection)
{
    int access = type & MEM_COMMIT ? unix_protection(protection) : PROT_NONE;
    Allocation *allocation = malloc(sizeof *allocation);
    u8 *address = allocation ? map_aligned(size, access) : NULL;
    if (!address) {
        free(allocation);
        return NULL;
    }
    *allocation = (Allocation){address, size, allocations};
    allocations = allocation;
    return address;
}

static void *commit(u8 *address, u64 size, u32 protection)
{
    const Allocation *allocation = *find_allocation(address);
    if (!allocation || size > allocation->size - (address - allocation->address) ||
        mprotect(address, size, unix_protection(protection)))
        return NULL;
    return address;
}

static WINAPI void *VirtualAlloc(u8 *address, u64 size, u32 type, u32 protection)
{
    void *result = NULL;
    // Locked large pages need a privilege ordinary users lack, so refusing is normal.
    if (size && size < 1ull << 46 && !(type & MEM_LARGE_PAGES)) {
        u64 offset = (u64)address % PAGE;
        size = (size + offset + PAGE - 1) & ~(u64)(PAGE - 1);
        pthread_mutex_lock(&lock);
        if (!address)
            result = allocate(size, type, protection);
        else if (type & MEM_COMMIT)
            result = commit(address - offset, size, protection);
        pthread_mutex_unlock(&lock);
    }
    trace("VirtualAlloc(%p, %llu, 0x%x) = %p", (void *)address, (unsigned long long)size, type,
          result);
    if (!result)
        last_error = ERROR_NOT_ENOUGH_MEMORY;
    return result;
}

static WINAPI int VirtualFree(u8 *address, u64 size, u32 type)
{
    pthread_mutex_lock(&lock);
    Allocation **link = find_allocation(address);
    Allocation *allocation = address ? *link : NULL;
    if (allocation && type == MEM_RELEASE) {
        munmap(allocation->address, allocation->size);
        *link = allocation->next;
        free(allocation);
    } else if (allocation && type == MEM_DECOMMIT) {
        if (!size)
            size = allocation->size - (address - allocation->address);
        madvise(address, size, MADV_DONTNEED);
        mprotect(address, size, PROT_NONE);
    }
    pthread_mutex_unlock(&lock);
    if (!allocation)
        last_error = ERROR_INVALID_PARAMETER;
    return allocation != NULL;
}

// Heap blocks carry their exact size, which HeapSize must return.
typedef struct {
    _Alignas(16) u64 size;
} HeapBlock;

enum { HEAP_ZERO_MEMORY = 8 };

static WINAPI void *GetProcessHeap(void)
{
    static int heap;
    return &heap;
}

static WINAPI void *HeapReAlloc(void *heap, u32 flags, void *memory, u64 size)
{
    (void)heap;
    HeapBlock *block = memory ? (HeapBlock *)memory - 1 : NULL;
    u64 old_size = block ? block->size : 0;
    block = size < 1ull << 46 ? realloc(block, sizeof *block + size) : NULL;
    if (!block)
        return NULL;
    block->size = size;
    if (flags & HEAP_ZERO_MEMORY && size > old_size)
        memset((u8 *)(block + 1) + old_size, 0, size - old_size);
    return block + 1;
}

static WINAPI void *HeapAlloc(void *heap, u32 flags, u64 size)
{
    return HeapReAlloc(heap, flags, NULL, size);
}

static WINAPI int HeapFree(void *heap, u32 flags, void *memory)
{
    (void)heap, (void)flags;
    if (memory)
        free((HeapBlock *)memory - 1);
    return 1;
}

static WINAPI u64 HeapSize(void *heap, u32 flags, void *memory)
{
    (void)heap, (void)flags;
    return ((HeapBlock *)memory - 1)->size;
}

static WINAPI void *CreateFileMappingA(void *file, void *security, u32 protection, u32 size_high,
                                       u32 size_low, const char *name)
{
    (void)security, (void)protection;
    u64 size = (u64)size_high << 32 | size_low;
    if (file != INVALID_HANDLE || !size)
        die("memory-mapped files are not supported");
    trace("create mapping %s, %llu bytes", name ? name : "", (unsigned long long)size);
    void *memory = mmap(NULL, size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (memory == MAP_FAILED) {
        last_error = ERROR_NOT_ENOUGH_MEMORY;
        return NULL;
    }
    Object *mapping = object_new(OBJECT_MAPPING, name);
    mapping->mapping.memory = memory;
    mapping->mapping.size = size;
    return mapping;
}

static WINAPI void *OpenFileMappingA(u32 access, int inherit, const char *name)
{
    (void)access, (void)inherit;
    return object_open(OBJECT_MAPPING, name);
}

// All views share the one mapping. It must outlive the handle, so a view keeps a
// reference that is never given back: the few there are last as long as the process.
static WINAPI void *MapViewOfFile(void *handle, u32 access, u32 offset_high, u32 offset_low,
                                  u64 size)
{
    (void)access;
    Object *mapping = object_from_handle(handle, OBJECT_MAPPING);
    u64 offset = (u64)offset_high << 32 | offset_low;
    if (offset > mapping->mapping.size || size > mapping->mapping.size - offset) {
        last_error = ERROR_INVALID_PARAMETER;
        return NULL;
    }
    object_retain(mapping);
    return (u8 *)mapping->mapping.memory + offset;
}

static WINAPI int UnmapViewOfFile(const void *address)
{
    (void)address;
    return 1;
}

const Export memory_exports[] = {
    EXPORT(VirtualAlloc),  EXPORT(VirtualFree),        EXPORT(GetProcessHeap),
    EXPORT(HeapAlloc),     EXPORT(HeapReAlloc),        EXPORT(HeapFree),
    EXPORT(HeapSize),      EXPORT(CreateFileMappingA), EXPORT(OpenFileMappingA),
    EXPORT(MapViewOfFile), EXPORT(UnmapViewOfFile),    {0},
};
