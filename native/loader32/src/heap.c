#include "heap.h"

// All heaps share one allocator. Small blocks come from free lists of fixed
// sizes; large ones are separate mappings, so big buffers go back to the
// kernel at once and can grow without being copied.

enum { HEAP_ZERO_MEMORY = 8, HEAP_REALLOC_IN_PLACE_ONLY = 16 };
enum { THE_HEAP = 0x00420000 }; // an arbitrary handle value

enum {
    HEADER = 16,
    CLASSES = 28, // whole block sizes 32, 48, 64, 96, ... 256 KiB, 384 KiB
    CHUNK = 1 << 20,
    MAPPED = CLASSES, // size class of blocks with a mapping of their own
    LIVE = 0x4c495645,
    DEAD = 0x44454144,
    LARGEST = 0x7ff00000,
};

typedef struct Block {
    u32 size; // as requested
    u32 size_class;
    u32 state;          // LIVE or DEAD, to detect corruption and double frees
    struct Block *next; // in a free list
} Block;
_Static_assert(sizeof(Block) == HEADER, "block header");

static Lock heap_lock;
static Block *free_lists[CLASSES];
static u8 *chunk;
static u32 chunk_left;

static u32 class_bytes(u32 size_class) { return (size_class & 1 ? 48 : 32) << (size_class / 2); }

static u32 mapped_bytes(u32 size) { return align_up(size + HEADER, PAGE_SIZE); }

static u32 capacity(const Block *block)
{
    u32 bytes =
        block->size_class == MAPPED ? mapped_bytes(block->size) : class_bytes(block->size_class);
    return bytes - HEADER;
}

static Block *block_of(const void *memory)
{
    Block *block = (Block *)((const u8 *)memory - HEADER);
    if (block->state != LIVE || block->size_class > MAPPED)
        die("heap corruption at %x", (u32)memory);
    return block;
}

static Block *take_small(u32 size_class)
{
    u32 bytes = class_bytes(size_class);
    lock(&heap_lock);
    Block *block = free_lists[size_class];
    if (block) {
        free_lists[size_class] = block->next;
    } else {
        if (chunk_left < bytes) { // the rest of the old chunk is given up
            chunk = map_memory(0, CHUNK, PROT_READ | PROT_WRITE);
            chunk_left = chunk ? CHUNK : 0;
        }
        if (chunk) {
            block = (Block *)chunk;
            chunk += bytes;
            chunk_left -= bytes;
        }
    }
    unlock(&heap_lock);
    return block;
}

static void *allocate(u32 size, bool zero)
{
    if (size > LARGEST)
        return NULL;
    u32 size_class = 0;
    while (size_class < CLASSES && class_bytes(size_class) < size + HEADER)
        size_class++;
    Block *block = size_class == MAPPED ? map_memory(0, mapped_bytes(size), PROT_READ | PROT_WRITE)
                                        : take_small(size_class);
    if (!block)
        return NULL;
    *block = (Block){size, size_class, LIVE, NULL};
    if (zero && size_class != MAPPED)
        memset(block + 1, 0, size);
    return block + 1;
}

Handle WINAPI GetProcessHeap(void) { return THE_HEAP; }

Handle WINAPI HeapCreate(u32 options, u32 initial, u32 maximum)
{
    (void)options, (void)initial, (void)maximum;
    return THE_HEAP;
}

u32 WINAPI HeapDestroy(Handle heap)
{
    (void)heap; // only done on the way out; the kernel cleans up
    return 1;
}

void *WINAPI HeapAlloc(Handle heap, u32 flags, u32 size)
{
    (void)heap;
    void *memory = allocate(size, flags & HEAP_ZERO_MEMORY);
    if (!memory)
        fail(ERROR_NOT_ENOUGH_MEMORY);
    return memory;
}

u32 WINAPI HeapFree(Handle heap, u32 flags, void *memory)
{
    (void)heap, (void)flags;
    if (!memory)
        return 1;
    Block *block = block_of(memory);
    block->state = DEAD;
    if (block->size_class == MAPPED) {
        unmap_memory(block, mapped_bytes(block->size));
        return 1;
    }
    lock(&heap_lock);
    block->next = free_lists[block->size_class];
    free_lists[block->size_class] = block;
    unlock(&heap_lock);
    return 1;
}

void *WINAPI HeapReAlloc(Handle heap, u32 flags, void *memory, u32 size)
{
    Block *block = block_of(memory);
    u32 old_size = block->size;
    bool zero = flags & HEAP_ZERO_MEMORY;
    if (size > LARGEST)
        return (void *)fail(ERROR_NOT_ENOUGH_MEMORY);

    if (size <= capacity(block) &&
        (block->size_class != MAPPED || mapped_bytes(size) == mapped_bytes(old_size))) {
        block->size = size;
        if (zero && size > old_size)
            memset((u8 *)memory + old_size, 0, size - old_size);
        return memory;
    }
    if (block->size_class == MAPPED) {
        enum { MREMAP_MAYMOVE = 1 };
        u32 may_move = flags & HEAP_REALLOC_IN_PLACE_ONLY ? 0 : MREMAP_MAYMOVE;
        long moved =
            SYS(NR_mremap, block, mapped_bytes(old_size), mapped_bytes(size), may_move, 0, 0);
        if (sys_failed(moved))
            return (void *)fail(ERROR_NOT_ENOUGH_MEMORY);
        block = (Block *)moved;
        block->size = size;
        // New pages are zero, but the rest of the last old page may not be.
        if (zero && size > old_size) {
            u32 tail = mapped_bytes(old_size) - HEADER - old_size;
            memset((u8 *)(block + 1) + old_size, 0, tail);
        }
        return block + 1;
    }
    void *fresh = flags & HEAP_REALLOC_IN_PLACE_ONLY ? NULL : allocate(size, zero);
    if (!fresh)
        return (void *)fail(ERROR_NOT_ENOUGH_MEMORY);
    memcpy(fresh, memory, old_size < size ? old_size : size);
    HeapFree(heap, 0, memory);
    return fresh;
}

u32 WINAPI HeapSize(Handle heap, u32 flags, const void *memory)
{
    (void)heap, (void)flags;
    return block_of(memory)->size;
}

// ---- Virtual memory ----
// Reserved memory is mapped at once: the kernel only provides pages when they
// are touched, so a later MEM_COMMIT needs no work.

enum { MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000, MEM_DECOMMIT = 0x4000, MEM_RELEASE = 0x8000 };
enum { ALLOCATION_GRANULARITY = 0x10000, REGIONS = 256 };

static Lock region_lock;
static struct {
    u32 address, size;
} regions[REGIONS];

// Turns PAGE_* protection into PROT_*; -1 if it is not one we know.
static int linux_protection(u32 protection)
{
    switch (protection & 0xff) {
    case 0x01:
        return 0;
    case 0x02:
        return PROT_READ;
    case 0x04:
    case 0x08:
        return PROT_READ | PROT_WRITE;
    case 0x10:
    case 0x20:
        return PROT_READ | PROT_EXEC;
    case 0x40:
    case 0x80:
        return PROT_READ | PROT_WRITE | PROT_EXEC;
    }
    return -1;
}

// Returns the region that starts at an address (0 finds an unused entry), or -1.
static int find_region(u32 address)
{
    for (int i = 0; i < REGIONS; i++)
        if (regions[i].address == address)
            return i;
    return -1;
}

static void *reserve(u32 size, int prot)
{
    // mmap aligns to pages, Windows to 64 KiB: map more and trim the ends.
    u32 total = size + ALLOCATION_GRANULARITY;
    u32 start = (u32)map_memory(0, total, prot);
    if (!start)
        return NULL;
    u32 aligned = align_up(start, ALLOCATION_GRANULARITY);
    if (aligned != start)
        unmap_memory((void *)start, aligned - start);
    if (aligned + size != start + total)
        unmap_memory((void *)(aligned + size), start + total - aligned - size);
    lock(&region_lock);
    int i = find_region(0);
    if (i < 0)
        die("too many VirtualAlloc regions");
    regions[i].address = aligned;
    regions[i].size = size;
    unlock(&region_lock);
    return (void *)aligned;
}

void *WINAPI VirtualAlloc(void *address, u32 size, u32 type, u32 protection)
{
    int prot = linux_protection(protection);
    if (!size || size > LARGEST || prot < 0)
        return (void *)fail(ERROR_INVALID_PARAMETER);
    if (address && !(type & MEM_RESERVE)) {
        u32 start = (u32)address & -PAGE_SIZE;
        u32 length = align_up((u32)address + size, PAGE_SIZE) - start;
        if (!(type & MEM_COMMIT) || sys_failed(SYS(NR_mprotect, start, length, prot, 0, 0, 0)))
            return (void *)fail(ERROR_INVALID_PARAMETER);
        return (void *)start;
    }
    if (address) // no program here needs a particular address
        return (void *)fail(ERROR_INVALID_PARAMETER);
    // Uncommitted memory should fault, but nothing correct depends on that.
    void *memory = reserve(align_up(size, PAGE_SIZE), prot);
    if (!memory)
        fail(ERROR_NOT_ENOUGH_MEMORY);
    return memory;
}

u32 WINAPI VirtualFree(void *address, u32 size, u32 type)
{
    if (type == MEM_DECOMMIT) {
        enum { MADV_DONTNEED = 4 }; // the pages read as zero when next used
        u32 start = (u32)address & -PAGE_SIZE;
        u32 length = align_up((u32)address + size, PAGE_SIZE) - start;
        if (!size || sys_failed(SYS(NR_madvise, start, length, MADV_DONTNEED, 0, 0, 0)))
            return fail(ERROR_INVALID_PARAMETER);
        return 1;
    }
    if (type != MEM_RELEASE || size || !address)
        return fail(ERROR_INVALID_PARAMETER);
    lock(&region_lock);
    int i = find_region((u32)address);
    if (i >= 0) {
        unmap_memory(address, regions[i].size);
        regions[i].address = 0;
    }
    unlock(&region_lock);
    return i >= 0 ? 1 : fail(ERROR_INVALID_PARAMETER);
}

u32 WINAPI VirtualProtect(void *address, u32 size, u32 protection, u32 *old)
{
    int prot = linux_protection(protection);
    u32 start = (u32)address & -PAGE_SIZE;
    u32 length = align_up((u32)address + size, PAGE_SIZE) - start;
    if (prot < 0 || !old || sys_failed(SYS(NR_mprotect, start, length, prot, 0, 0, 0)))
        return fail(ERROR_INVALID_PARAMETER);
    *old = 0x04; // previous protections are not tracked: say PAGE_READWRITE
    return 1;
}
