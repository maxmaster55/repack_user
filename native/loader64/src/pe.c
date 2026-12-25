#include "pe.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "files.h"
#include "magic2.h"
#include "memory.h"
#include "msvcrt.h"
#include "objects.h"
#include "system.h"
#include "text.h"
#include "threads.h"

enum { PAGE = 4096, MAX_SECTIONS = 96, DIR_IMPORT = 1, DIR_TLS = 9, DIR_COUNT = 16 };
enum { SCN_EXECUTE = 0x20000000, SCN_READ = 0x40000000, SCN_WRITE = 0x80000000 };
enum { MEM_COMMITTED = 0x1000, MEM_IMAGE = 0x1000000 };

// Programs may store these structures at any address, aligned or not.
#define UNALIGNED __attribute__((packed))
typedef u64 UnalignedU64 __attribute__((aligned(1)));

typedef struct UNALIGNED {
    u16 machine, section_count;
    u32 timestamp, symbols, symbol_count;
    u16 optional_size, characteristics;
} FileHeader;

typedef struct UNALIGNED {
    u16 magic;
    u8 linker_version[2];
    u32 code_size, data_size, bss_size, entry, code_base;
    u64 image_base;
    u32 section_alignment, file_alignment;
    u16 versions[6];
    u32 win32_version, image_size, headers_size, checksum;
    u16 subsystem, dll_characteristics;
    u64 stack_reserve, stack_commit, heap_reserve, heap_commit;
    u32 loader_flags, directory_count;
    struct {
        u32 rva, size;
    } directories[DIR_COUNT];
} OptionalHeader;
_Static_assert(sizeof(OptionalHeader) == 240, "PE32+ optional header layout");

typedef struct UNALIGNED {
    char name[8];
    u32 virtual_size, rva, raw_size, raw_offset;
    u32 relocations, line_numbers;
    u16 relocation_count, line_number_count;
    u32 characteristics;
} SectionHeader;
_Static_assert(sizeof(SectionHeader) == 40, "PE section header layout");

typedef struct UNALIGNED {
    u32 names, timestamp, forwarder, library, addresses;
} ImportDescriptor;

typedef void(WINAPI *TlsCallback)(void *module, u32 reason, void *reserved);

typedef struct UNALIGNED {
    u64 data_start, data_end;
    u32 *index;
    TlsCallback *callbacks;
    u32 zero_fill, characteristics;
} TlsDirectory;

typedef struct {
    u32 rva, size, protection; // page-aligned; Windows PAGE_* value
} Region;

static struct {
    u8 *base;
    u32 size;
    u32 entry;
    u64 stack_size;
    TlsDirectory *tls;
    Region regions[MAX_SECTIONS + 1];
    int region_count;
    pthread_mutex_t lock;
} image = {.lock = PTHREAD_MUTEX_INITIALIZER};

static const Export *const export_lists[] = {
    pe_exports,     objects_exports, threads_exports, memory_exports, files_exports,
    system_exports, text_exports,    msvcrt_exports,  magic2_exports,
};

// Check that a range lies inside the image before following a pointer into it.
static void *image_at(u32 rva, u64 size)
{
    if ((u64)rva + size > image.size)
        die("damaged program: address 0x%x is outside the image", rva);
    return image.base + rva;
}

static const char *image_string(u32 rva)
{
    const char *text = image_at(rva, 1);
    if (!memchr(text, 0, image.size - rva))
        die("damaged program: unterminated name");
    return text;
}

static _Noreturn void missing_function(const char *name)
{
    die("the program called a Windows function this loader does not implement: %s", name);
}

// Imports we lack are only an error once called; each gets a stub that knows its name.
static void *make_stub(const char *name)
{
    static u8 *page;
    static size_t used;
    static const u8 code[] = {
        0x48, 0xbf, 0,    0,    0, 0, 0, 0, 0, 0, // mov rdi, name (argument of missing_function)
        0x48, 0xb8, 0,    0,    0, 0, 0, 0, 0, 0, // mov rax, missing_function
        0x48, 0x83, 0xe4, 0xf0,                   // and rsp, -16
        0xff, 0xd0,                               // call rax
    };
    enum { STUBS_SIZE = 16 * PAGE, STUB_SIZE = 32 };

    if (!page) {
        page = mmap(NULL, STUBS_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED)
            die("cannot allocate import stubs: %s", strerror(errno));
    }
    if (!name) { // all imports connected: make the stubs runnable
        if (mprotect(page, STUBS_SIZE, PROT_READ | PROT_EXEC))
            die("cannot protect import stubs: %s", strerror(errno));
        return NULL;
    }
    if (used + STUB_SIZE > STUBS_SIZE)
        die("the program imports too many unknown functions");
    u8 *stub = page + used;
    used += STUB_SIZE;
    void *target = missing_function;
    memcpy(stub, code, sizeof code);
    memcpy(stub + 2, &name, 8);
    memcpy(stub + 12, &target, 8);
    return stub;
}

static void *find_export(const char *name)
{
    for (size_t i = 0; i < sizeof export_lists / sizeof *export_lists; i++)
        for (const Export *item = export_lists[i]; item->name; item++)
            if (!strcmp(item->name, name))
                return item->address;
    return NULL;
}

static void connect_imports(u32 rva)
{
    for (;; rva += sizeof(ImportDescriptor)) {
        const ImportDescriptor *library = image_at(rva, sizeof *library);
        if (!library->library)
            break;
        u32 names = library->names ? library->names : library->addresses;
        for (u32 i = 0;; i++) {
            u64 entry = *(const UnalignedU64 *)image_at(names + 8 * i, 8);
            UnalignedU64 *slot = image_at(library->addresses + 8 * i, 8);
            if (!entry)
                break;
            if (entry >> 63)
                die("the program imports %s by number, which is not supported",
                    image_string(library->library));
            const char *name = image_string((u32)entry + 2); // after a 16-bit hint
            void *address = find_export(name);
            if (!address) {
                trace("not implemented: %s", name);
                address = make_stub(name);
            }
            *slot = (u64)address;
        }
    }
    make_stub(NULL);
}

static u32 page_protection(u32 characteristics)
{
    bool write = characteristics & SCN_WRITE;
    if (characteristics & SCN_EXECUTE)
        return write ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    return write ? PAGE_READWRITE : PAGE_READONLY;
}

static void protect(Region *region, u32 protection)
{
    if (mprotect(image.base + region->rva, region->size, unix_protection(protection)))
        die("cannot protect the program's memory: %s", strerror(errno));
    region->protection = protection;
}

static u32 round_to_page(u32 size)
{
    return (size + PAGE - 1) & ~(PAGE - 1);
}

static void load_sections(const u8 *file, size_t file_size, const SectionHeader *section, int count)
{
    for (; count; count--, section++) {
        u32 size = section->virtual_size ? section->virtual_size : section->raw_size;
        u32 stored = section->raw_size < size ? section->raw_size : size;
        void *to = image_at(section->rva, size);
        if (!size)
            continue;
        if (stored) {
            if ((u64)section->raw_offset + stored > file_size)
                die("damaged program: section data is outside the file");
            memcpy(to, file + section->raw_offset, stored);
        }
        image.regions[image.region_count++] =
            (Region){section->rva, round_to_page(size), page_protection(section->characteristics)};
    }
}

void pe_load(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat info;
    if (fd < 0 || fstat(fd, &info))
        die("cannot open %s: %s", path, strerror(errno));
    size_t file_size = info.st_size;
    if (file_size < PAGE / 4)
        die("%s is not a Windows program", path);
    const u8 *file = mmap(NULL, file_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (file == MAP_FAILED)
        die("cannot read %s: %s", path, strerror(errno));
    close(fd);

    u32 new_header;
    memcpy(&new_header, file + 60, sizeof new_header);
    u64 at = new_header;
    size_t fixed = 4 + sizeof(FileHeader) + sizeof(OptionalHeader);
    if (memcmp(file, "MZ", 2) || at + fixed > file_size || memcmp(file + at, "PE\0\0", 4))
        die("%s is not a Windows program", path);
    const FileHeader *header = (const FileHeader *)(file + at + 4);
    const OptionalHeader *optional = (const OptionalHeader *)(header + 1);
    if (header->machine != 0x8664 || optional->magic != 0x20b ||
        header->optional_size < sizeof *optional || optional->directory_count < DIR_COUNT)
        die("%s is not an x64 Windows program", path);
    const u8 *sections = (const u8 *)optional + header->optional_size;
    if (header->section_count > MAX_SECTIONS || optional->headers_size > file_size ||
        optional->headers_size > optional->image_size ||
        sections + header->section_count * sizeof(SectionHeader) > file + file_size)
        die("damaged program: bad header sizes");

    // The programs we run carry no relocations, so only their own address will do.
    image.size = round_to_page(optional->image_size);
    image.base = mmap((void *)optional->image_base, image.size, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (image.base != (u8 *)optional->image_base)
        die("cannot load the program at its address 0x%llx",
            (unsigned long long)optional->image_base);
    memcpy(image.base, file, optional->headers_size);
    image.regions[image.region_count++] =
        (Region){0, round_to_page(optional->headers_size), PAGE_READONLY};
    load_sections(file, file_size, (const SectionHeader *)sections, header->section_count);

    image.entry = optional->entry;
    image_at(image.entry, 1);
    image.stack_size = optional->stack_reserve;
    if (optional->directories[DIR_IMPORT].rva)
        connect_imports(optional->directories[DIR_IMPORT].rva);
    if (optional->directories[DIR_TLS].rva) {
        image.tls = image_at(optional->directories[DIR_TLS].rva, sizeof *image.tls);
        if (image.tls->index)
            *image.tls->index = 0; // we are the only module, so it gets the first slot
    }
    munmap((void *)file, file_size);
    for (int i = 0; i < image.region_count; i++)
        protect(&image.regions[i], image.regions[i].protection);
}

void pe_run(void)
{
    pe_notify(DLL_PROCESS_ATTACH);
    u32 code = ((u32(WINAPI *)(void))(image.base + image.entry))();
    program_exit(code);
}

void *pe_base(void)
{
    return image.base;
}

u32 pe_stack_size(void)
{
    return image.stack_size;
}

size_t pe_tls_size(void)
{
    return image.tls ? image.tls->data_end - image.tls->data_start + image.tls->zero_fill : 0;
}

void pe_tls_copy(void *to)
{
    if (image.tls)
        memcpy(to, (void *)image.tls->data_start, image.tls->data_end - image.tls->data_start);
}

void pe_notify(u32 reason)
{
    if (!image.tls || !image.tls->callbacks)
        return;
    for (TlsCallback *callback = image.tls->callbacks; *callback; callback++)
        (*callback)(image.base, reason, NULL);
}

void pe_describe_address(u64 address, char *text, size_t size)
{
    u64 rva = address - (u64)image.base;
    if (rva < image.size)
        snprintf(text, size, "RVA 0x%llx", (unsigned long long)rva);
    else
        snprintf(text, size, "0x%llx, outside the program", (unsigned long long)address);
}

static Region *find_region(const void *address, const char *caller)
{
    u64 rva = (u64)address - (u64)image.base;
    for (int i = 0; i < image.region_count; i++)
        if (rva - image.regions[i].rva < image.regions[i].size)
            return &image.regions[i];
    die("%s was used on memory outside the program, which is not supported", caller);
}

typedef struct {
    void *base, *allocation_base;
    u32 allocation_protection, partition;
    u64 size;
    u32 state, protection, type, padding;
} MemoryInformation;

// Start-up code of MinGW programs asks for a section's protection, then changes it.
static WINAPI u64 VirtualQuery(const void *address, MemoryInformation *info, u64 size)
{
    if (size < sizeof *info)
        return 0;
    pthread_mutex_lock(&image.lock);
    const Region *region = find_region(address, "VirtualQuery");
    u32 offset = ((u64)address - (u64)image.base - region->rva) & ~(u64)(PAGE - 1);
    *info = (MemoryInformation){
        .base = image.base + region->rva + offset,
        .allocation_base = image.base,
        .allocation_protection = PAGE_EXECUTE_WRITECOPY,
        .size = region->size - offset,
        .state = MEM_COMMITTED,
        .protection = region->protection,
        .type = MEM_IMAGE,
    };
    pthread_mutex_unlock(&image.lock);
    return sizeof *info;
}

// Applies to the whole section, which is all those programs need.
static WINAPI int VirtualProtect(void *address, u64 size, u32 protection, u32 *old)
{
    pthread_mutex_lock(&image.lock);
    Region *region = find_region(address, "VirtualProtect");
    if (size > region->size)
        die("VirtualProtect across sections is not supported");
    *old = region->protection;
    protect(region, protection);
    pthread_mutex_unlock(&image.lock);
    return 1;
}

const Export pe_exports[] = {EXPORT(VirtualQuery), EXPORT(VirtualProtect), {0}};
