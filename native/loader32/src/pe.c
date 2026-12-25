#include "pe.h"

#include "files.h"

typedef struct {
    u32 rva, size;
} Directory;

enum { DIR_EXPORT = 0, DIR_IMPORT = 1, DIR_TLS = 9, DIRECTORIES = 16 };

typedef struct {
    char signature[4]; // "PE\0\0"
    u16 machine, section_count;
    u32 timestamp, symbols, symbol_count;
    u16 optional_size, characteristics;
    // Optional header, PE32
    u16 magic;
    u8 linker[2];
    u32 code_size, data_size, bss_size;
    u32 entry, code_base, data_base, image_base;
    u32 section_alignment, file_alignment;
    u16 versions[6];
    u32 win32_version, image_size, headers_size, checksum;
    u16 subsystem, dll_characteristics;
    u32 stack_reserve, stack_commit, heap_reserve, heap_commit;
    u32 loader_flags, directory_count;
    Directory directories[DIRECTORIES];
} PeHeader;
_Static_assert(offsetof(PeHeader, directories) == 24 + 96, "PE32 header layout");

typedef struct {
    char name[8];
    u32 memory_size, rva, file_size, file_offset;
    u32 unused[3];
    u32 characteristics;
} Section;
enum { SECTION_EXECUTE = 0x20000000, SECTION_WRITE = (int)0x80000000 };

typedef struct {
    u32 names, timestamp, forwarder, dll_name, addresses;
} ImportEntry;

typedef struct {
    u32 flags, timestamp, version, dll_name, ordinal_base;
    u32 address_count, name_count;
    u32 addresses, names, ordinals;
} ExportTable;

typedef struct {
    char name[64];
    u8 *base; // also its Windows handle
    PeHeader *header;
} Module;

enum { PROGRAM = 0, MAX_MODULES = 4 };
static Module modules[MAX_MODULES];
static u32 module_count;
static char directory[4096]; // of the program, with a trailing slash

// The handle for the DLL that exports.c implements.
enum { KERNEL32 = 0x7b800000 };

enum { DLL_PROCESS_DETACH = 0, DLL_PROCESS_ATTACH = 1 };
typedef u32(WINAPI *DllEntry)(Handle module, u32 reason, void *reserved);

// ---- Loading ----

// Checks that an RVA range lies in the image; the headers are untrusted.
static void *at(const Module *module, u32 rva, u32 size)
{
    if (size > module->header->image_size || rva > module->header->image_size - size)
        die("%s is damaged", module->name);
    return module->base + rva;
}

// A zero-terminated string inside the image.
static const char *text_at(const Module *module, u32 rva)
{
    const char *text = at(module, rva, 1);
    for (u32 i = rva; *(char *)at(module, i, 1); i++)
        ;
    return text;
}

static void read_at(int fd, u32 offset, void *to, u32 size, const char *name)
{
    i64 position;
    if (sys_failed(SYS(NR_llseek, fd, 0, offset, &position, 0, 0)))
        die("cannot read %s", name);
    while (size) {
        long count = SYS(NR_read, fd, to, size, 0, 0, 0);
        if (sys_failed(count) || !count)
            die("%s is truncated or unreadable", name);
        to = (u8 *)to + count;
        size -= count;
    }
}

// Called by the stubs that stand in for functions we do not have (entry.S).
_Noreturn void missing_import(const char *name)
{
    die("the program called %s, which is not implemented", name);
}

static u32 make_stub(const char *name)
{
    extern const char missing_import_entry[];
    static u8 *next;
    static u32 left;
    enum { STUB = 10 };
    if (left < STUB) {
        next = map_memory(0, PAGE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC);
        if (!next)
            die("out of memory");
        left = PAGE_SIZE;
    }
    u8 *stub = next;
    u32 name_address = (u32)name, distance = (u32)missing_import_entry - (u32)(stub + STUB);
    stub[0] = 0x68; // push name
    memcpy(stub + 1, &name_address, 4);
    stub[5] = 0xe9; // jmp missing_import_entry
    memcpy(stub + 6, &distance, 4);
    next += STUB;
    left -= STUB;
    return (u32)stub;
}

static void bind_imports(const Module *module)
{
    Directory imports = module->header->directories[DIR_IMPORT];
    if (!imports.rva)
        return;
    for (u32 rva = imports.rva;; rva += sizeof(ImportEntry)) {
        const ImportEntry *entry = at(module, rva, sizeof *entry);
        if (!entry->dll_name)
            return;
        const char *dll = text_at(module, entry->dll_name);
        if (!equal_ignoring_case(dll, "KERNEL32.dll"))
            die("%s needs %s, which is not supported", module->name, dll);
        u32 names = entry->names ? entry->names : entry->addresses;
        for (u32 i = 0;; i += 4) {
            u32 name_rva = *(u32 *)at(module, names + i, 4);
            if (!name_rva)
                break;
            if (name_rva >> 31)
                die("%s imports a function by number, which is not supported", module->name);
            const char *name = text_at(module, name_rva + 2); // skip the hint
            void *function = find_export(name);
            *(u32 *)at(module, entry->addresses + i, 4) =
                function ? (u32)function : make_stub(name);
        }
    }
}

static void protect_sections(const Module *module, const Section *sections)
{
    for (u32 i = 0; i < module->header->section_count; i++) {
        const Section *s = &sections[i];
        u32 used = s->memory_size > s->file_size ? s->memory_size : s->file_size;
        int prot = PROT_READ;
        if (s->characteristics & SECTION_WRITE)
            prot |= PROT_WRITE;
        if (s->characteristics & SECTION_EXECUTE)
            prot |= PROT_EXEC;
        u32 length = align_up(used, PAGE_SIZE);
        if (used && sys_failed(SYS(NR_mprotect, module->base + s->rva, length, prot, 0, 0, 0)))
            die("cannot protect a section of %s", module->name);
    }
}

// Loads a file from the program's directory; NULL if it does not exist.
static Module *load(const char *name)
{
    char path[sizeof directory + 64];
    copy_text(path, sizeof path, directory);
    if (!copy_text(path + strlen(path), 64, name))
        return NULL;
    enum { O_CLOEXEC = 02000000 };
    int fd = SYS(NR_open, path, O_CLOEXEC, 0, 0, 0, 0);
    if (fd < 0)
        return NULL;
    if (module_count == MAX_MODULES)
        die("too many DLLs");

    u32 pe_offset;
    PeHeader header;
    read_at(fd, 0x3c, &pe_offset, 4, name);
    read_at(fd, pe_offset, &header, sizeof header, name);
    if (memcmp(header.signature, "PE\0", 4) || header.machine != 0x14c || header.magic != 0x10b)
        die("%s is not a 32-bit Windows program", name);
    if (header.image_base % PAGE_SIZE || header.section_alignment != PAGE_SIZE ||
        header.headers_size > header.image_size || pe_offset > header.headers_size ||
        header.headers_size - pe_offset < sizeof header + header.section_count * sizeof(Section) ||
        header.directory_count != DIRECTORIES || header.optional_size != sizeof header - 24)
        die("%s has an unusual layout, which is not supported", name);

    // The preferred address is always used: this process has a fixed layout
    // that keeps it free (see CMakeLists.txt), so relocation is not needed.
    u8 *base = map_memory(header.image_base, align_up(header.image_size, PAGE_SIZE),
                          PROT_READ | PROT_WRITE);
    if (!base)
        die("the address %x that %s needs is taken", header.image_base, name);
    read_at(fd, 0, base, header.headers_size, name);

    Module *module = &modules[module_count++];
    copy_text(module->name, sizeof module->name, name);
    module->base = base;
    module->header = (PeHeader *)(base + pe_offset);
    if (module->header->directories[DIR_TLS].rva)
        die("%s uses static thread-local storage, which is not supported", name);

    const Section *sections = (const Section *)(module->header + 1);
    for (u32 i = 0; i < header.section_count; i++) {
        const Section *s = &sections[i];
        if (s->rva % PAGE_SIZE)
            die("%s has an unusual layout, which is not supported", name);
        at(module, s->rva, s->memory_size);
        // File data past the virtual size is only padding.
        u32 size = s->memory_size && s->memory_size < s->file_size ? s->memory_size : s->file_size;
        read_at(fd, s->file_offset, at(module, s->rva, size), size, name);
    }
    SYS(NR_close, fd, 0, 0, 0, 0, 0);
    bind_imports(module);
    protect_sections(module, sections);
    return module;
}

void pe_load_program(const char *path)
{
    const char *name = file_name_of(path);
    u32 length = name - path;
    if (length >= sizeof directory)
        die("the path of the program is too long");
    memcpy(directory, path, length);
    directory[length] = 0;
    if (!load(name))
        die("cannot open %s", path);
}

u32 pe_stack_size(void) { return modules[PROGRAM].header->stack_reserve; }

bool pe_has_dll(void) { return module_count > 1; }

const char *pe_program_name(void) { return modules[PROGRAM].name; }

void pe_run_program(void *unused)
{
    (void)unused;
    const Module *program = &modules[PROGRAM];
    u32 (*entry)(void) = at(program, program->header->entry, 1);
    ExitProcess(entry());
}

const char *pe_describe(u32 address, u32 *offset)
{
    for (u32 i = 0; i < module_count; i++) {
        *offset = address - (u32)modules[i].base;
        if (*offset < modules[i].header->image_size)
            return modules[i].name;
    }
    *offset = address;
    return "address";
}

// ---- Modules as the program sees them ----

static bool is_kernel32(const char *name)
{
    return equal_ignoring_case(name, "kernel32.dll") || equal_ignoring_case(name, "kernel32");
}

static Module *find_module(const char *name)
{
    for (u32 i = 0; i < module_count; i++)
        if (equal_ignoring_case(modules[i].name, name))
            return &modules[i];
    return NULL;
}

static Module *module_of(Handle handle)
{
    for (u32 i = 0; i < module_count; i++)
        if ((u32)modules[i].base == handle)
            return &modules[i];
    return NULL;
}

// Names of modules are ASCII; anything else becomes a name nothing matches.
static void narrow_name(char *to, u32 capacity, const u16 *from)
{
    u32 i = 0;
    for (; from[i] && i < capacity - 1; i++)
        to[i] = from[i] < 0x80 ? from[i] : '?';
    to[i] = 0;
}

Handle WINAPI LoadLibraryA(const char *name)
{
    if (is_kernel32(name))
        return KERNEL32;
    Module *module = find_module(name);
    if (module)
        return (Handle)module->base;
    // Only plain file names: a path would lead outside the program's directory.
    if (file_name_of(name) != name || !(module = load(name)))
        return fail(ERROR_MOD_NOT_FOUND);
    DllEntry entry = (DllEntry)at(module, module->header->entry, 1);
    if (module->header->entry && !entry((Handle)module->base, DLL_PROCESS_ATTACH, NULL))
        die("%s failed to start", name);
    return (Handle)module->base;
}

Handle WINAPI LoadLibraryExA(const char *name, Handle file, u32 flags)
{
    (void)file, (void)flags;
    return LoadLibraryA(name);
}

Handle WINAPI LoadLibraryExW(const u16 *name, Handle file, u32 flags)
{
    char narrow[64];
    narrow_name(narrow, sizeof narrow, name);
    return LoadLibraryExA(narrow, file, flags);
}

u32 WINAPI FreeLibrary(Handle module)
{
    (void)module; // DLLs stay until the program exits
    return 1;
}

Handle WINAPI GetModuleHandleA(const char *name)
{
    if (!name)
        return (Handle)modules[PROGRAM].base;
    if (is_kernel32(name))
        return KERNEL32;
    const Module *module = find_module(name);
    return module ? (Handle)module->base : fail(ERROR_MOD_NOT_FOUND);
}

Handle WINAPI GetModuleHandleW(const u16 *name)
{
    char narrow[64];
    if (name)
        narrow_name(narrow, sizeof narrow, name);
    return GetModuleHandleA(name ? narrow : NULL);
}

enum { FROM_ADDRESS = 4 };

u32 WINAPI GetModuleHandleExA(u32 flags, const char *name, Handle *module)
{
    if (flags & FROM_ADDRESS)
        die("GetModuleHandleEx by address is not implemented");
    *module = GetModuleHandleA(name);
    return *module != 0;
}

u32 WINAPI GetModuleHandleExW(u32 flags, const u16 *name, Handle *module)
{
    if (flags & FROM_ADDRESS)
        die("GetModuleHandleEx by address is not implemented");
    *module = GetModuleHandleW(name);
    return *module != 0;
}

void *WINAPI GetProcAddress(Handle handle, const char *name)
{
    if ((u32)name < 0x10000)
        die("GetProcAddress by number is not implemented");
    void *function = NULL;
    const Module *module = module_of(handle);
    if (handle == KERNEL32) {
        function = find_export(name);
    } else if (module && module->header->directories[DIR_EXPORT].rva) {
        const ExportTable *table =
            at(module, module->header->directories[DIR_EXPORT].rva, sizeof *table);
        for (u32 i = 0; i < table->name_count; i++) {
            u32 name_rva = *(u32 *)at(module, table->names + 4 * i, 4);
            if (strcmp(text_at(module, name_rva), name))
                continue;
            u32 index = *(u16 *)at(module, table->ordinals + 2 * i, 2);
            function = at(module, *(u32 *)at(module, table->addresses + 4 * index, 4), 1);
            break;
        }
    }
    if (!function)
        fail(ERROR_PROC_NOT_FOUND);
    return function;
}

u32 WINAPI GetModuleFileNameA(Handle handle, char *name, u32 size)
{
    const Module *module = handle ? module_of(handle) : &modules[PROGRAM];
    if (!module || size < sizeof "C:\\")
        return fail(ERROR_INVALID_HANDLE);
    copy_text(name, size, "C:\\");
    if (!copy_text(name + 3, size - 3, module->name)) {
        fail(ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    return strlen(name);
}

void WINAPI ExitProcess(u32 code)
{
    // DLLs have their own C runtime, which writes its buffered files here.
    while (module_count > 1) {
        const Module *module = &modules[module_count - 1];
        if (module->header->entry)
            ((DllEntry)(module->base + module->header->entry))((Handle)module->base,
                                                               DLL_PROCESS_DETACH, (void *)1);
        module_count--;
    }
    files_finish(code);
}

u32 WINAPI TerminateProcess(Handle process, u32 code)
{
    if (process != CURRENT_PROCESS)
        return fail(ERROR_INVALID_HANDLE);
    files_finish(code);
}
