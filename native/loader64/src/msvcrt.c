#include "msvcrt.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "text.h"

void msvcrt_setjmp(void); // setjmp.S; called only from Windows code
void msvcrt_longjmp(void);

// Variables the program imports by address.
static char **main_arguments;
static char *command_line;
static char *no_environment[1];
static char **environment = no_environment;
static i32 file_mode;

// The program only passes pointers into this array back to us; all output goes
// to the console whichever of the three it names.
static u8 standard_files[3][48];

void msvcrt_init(void)
{
    main_arguments = settings.arguments;
    command_line = settings.arguments[0];
}

static WINAPI void *iob_func(void)
{
    return standard_files;
}

static WINAPI i32 *errno_address(void)
{
    static _Thread_local i32 value;
    return &value;
}

static WINAPI int getmainargs(i32 *count, char ***arguments, char ***variables, i32 wildcards,
                              void *start_info)
{
    (void)wildcards, (void)start_info;
    *count = settings.argument_count;
    *arguments = main_arguments;
    *variables = environment;
    return 0;
}

typedef void(WINAPI *Function)(void);

static WINAPI void initterm(const Function *function, const Function *end)
{
    for (; function < end; function++)
        if (*function)
            (*function)();
}

static Function exit_functions[64];
static size_t exit_function_count;
static pthread_mutex_t exit_lock = PTHREAD_MUTEX_INITIALIZER;

static WINAPI Function onexit(Function function)
{
    pthread_mutex_lock(&exit_lock);
    if (exit_function_count == sizeof exit_functions / sizeof *exit_functions)
        die("the program registered too many exit functions");
    exit_functions[exit_function_count++] = function;
    pthread_mutex_unlock(&exit_lock);
    return function;
}

static WINAPI void run_exit_functions(void)
{
    while (exit_function_count)
        exit_functions[--exit_function_count]();
}

static WINAPI void exit_program(int code)
{
    run_exit_functions();
    program_exit(code);
}

static WINAPI void abort_program(void)
{
    die("the program aborted");
}

static WINAPI void amsg_exit(int code)
{
    die("the program's C library failed to start (error %d)", code);
}

static WINAPI void *allocate(u64 size)
{
    return malloc(size);
}

static WINAPI void *allocate_zeroed(u64 count, u64 size)
{
    return calloc(count, size);
}

static WINAPI void *reallocate(void *memory, u64 size)
{
    return realloc(memory, size);
}

static WINAPI void release(void *memory)
{
    free(memory);
}

static WINAPI void *copy_memory(void *to, const void *from, u64 size)
{
    return memmove(to, from, size); // as in msvcrt, where memcpy allows overlap
}

static WINAPI void *set_memory(void *to, int value, u64 size)
{
    return memset(to, value, size);
}

static WINAPI u64 string_length(const char *text)
{
    return strlen(text);
}

static WINAPI int compare_strings(const char *a, const char *b, u64 size)
{
    return strncmp(a, b, size);
}

static WINAPI char *duplicate_string(const char *text)
{
    return strdup(text);
}

static WINAPI char *unsigned_to_text(u32 value, char *text, int base)
{
    char reversed[33];
    int count = 0, size = 0;
    do {
        reversed[count++] = "0123456789abcdefghijklmnopqrstuvwxyz"[value % base];
        value /= base;
    } while (value);
    while (count)
        text[size++] = reversed[--count];
    text[size] = 0;
    return text;
}

typedef WINAPI int (*Comparison)(const void *, const void *);

static int compare_items(const void *a, const void *b, void *compare)
{
    return ((Comparison)compare)(a, b);
}

static WINAPI void sort(void *items, u64 count, u64 size, Comparison compare)
{
    qsort_r(items, count, size, compare_items, compare);
}

static WINAPI u64 wide_length(const u16 *text)
{
    return utf16_length(text);
}

static WINAPI u16 *wide_copy(u16 *to, const u16 *from)
{
    return memmove(to, from, (utf16_length(from) + 1) * sizeof *from);
}

static WINAPI u16 *wide_append(u16 *to, const u16 *from)
{
    wide_copy(to + utf16_length(to), from);
    return to;
}

static WINAPI int wide_compare(const u16 *a, const u16 *b)
{
    for (; *a && *a == *b; a++, b++)
        ;
    return *a - *b;
}

static WINAPI int wide_compare_ignoring_case(const u16 *a, const u16 *b)
{
    for (; *a && utf16_lower(*a) == utf16_lower(*b); a++, b++)
        ;
    return utf16_lower(*a) - utf16_lower(*b);
}

static WINAPI u16 *wide_to_lower(u16 *text)
{
    for (u16 *c = text; *c; c++)
        *c = utf16_lower(*c);
    return text;
}

static WINAPI const u16 *wide_find(const u16 *text, u16 c)
{
    for (; *text != c; text++)
        if (!*text)
            return NULL;
    return text;
}

static WINAPI const u16 *wide_find_last(const u16 *text, u16 c)
{
    const u16 *found = NULL;
    for (;; text++) {
        if (*text == c)
            found = text;
        if (!*text)
            return found;
    }
}

// Match one path against patterns like *.txt, ignoring case.
static WINAPI int PathMatchSpecW(const u16 *path, const u16 *pattern)
{
    static const u16 any_name[] = {'*', '.', '*', 0}; // also matches names without a dot
    if (!wide_compare(pattern, any_name))
        return 1;
    for (; *pattern; path++, pattern++) {
        if (*pattern == '*') {
            while (*pattern == '*')
                pattern++;
            if (!*pattern)
                return 1;
            for (; *path; path++)
                if (PathMatchSpecW(path, pattern))
                    return 1;
            return 0;
        }
        if (!*path || (*pattern != '?' && utf16_lower(*pattern) != utf16_lower(*path)))
            return 0;
    }
    return !*path;
}

typedef struct {
    char *text;
    size_t size, capacity;
} Output;

static void append(Output *output, const char *format, ...)
{
    bool room = output->size < output->capacity;
    va_list arguments;
    va_start(arguments, format);
    int size = vsnprintf(room ? output->text + output->size : NULL,
                         room ? output->capacity - output->size : 0, format, arguments);
    va_end(arguments);
    output->size += size > 0 ? size : 0;
}

// printf with Windows rules: every argument fills one 8-byte slot, long has 32
// bits, and I64 is the 64-bit size. Each conversion is rebuilt for our own printf.
static int format_text(char *text, size_t capacity, const char *format, const u64 *slot)
{
    Output output = {text, 0, capacity};
    while (*format) {
        if (*format != '%' || format[1] == '%') {
            append(&output, "%c", *format);
            format += *format == '%' ? 2 : 1;
            continue;
        }
        char spec[48] = "%";
        size_t size = 1;
        for (format++; *format && strchr("-+ #0123456789.*", *format) && size < 32; format++) {
            if (*format == '*')
                size += sprintf(spec + size, "%d", (i32)*slot++);
            else
                spec[size++] = *format;
        }
        bool wide = false, is_64_bit = false;
        for (; *format && strchr("hlwIL", *format); format++) {
            if (!strncmp(format, "I64", 3))
                format += 2;
            wide |= *format == 'l' || *format == 'w';
            is_64_bit |= *format == '4' || *format == 'I' || (*format == 'l' && format[1] == 'l');
        }
        char kind = *format;
        if (!kind)
            break;
        format++;
        switch (kind) {
        case 'd':
        case 'i':
            strcpy(spec + size, "lld");
            append(&output, spec, is_64_bit ? (long long)*slot : (long long)(i32)*slot);
            break;
        case 'u':
        case 'x':
        case 'X':
        case 'o':
            snprintf(spec + size, sizeof spec - size, "ll%c", kind);
            append(&output, spec,
                   is_64_bit ? (unsigned long long)*slot : (unsigned long long)(u32)*slot);
            break;
        case 'e':
        case 'E':
        case 'f':
        case 'g':
        case 'G': {
            double value;
            memcpy(&value, slot, sizeof value);
            snprintf(spec + size, sizeof spec - size, "%c", kind);
            append(&output, spec, value);
            break;
        }
        case 'c':
            append(&output, "%c", (int)*slot);
            break;
        case 'p':
            append(&output, "%016llX", (unsigned long long)*slot);
            break;
        case 's':
        case 'S': {
            strcpy(spec + size, "s");
            const void *string = (const void *)*slot;
            if (!string || (!wide && kind == 's')) {
                append(&output, spec, string ? string : "(null)");
                break;
            }
            char narrow[2048];
            size_t length =
                utf8_from_utf16(string, utf16_length(string), narrow, sizeof narrow - 1);
            narrow[length] = 0;
            append(&output, spec, narrow);
            break;
        }
        default:
            die("unsupported printf conversion %%%c", kind);
        }
        slot++;
    }
    if (capacity)
        text[output.size < capacity ? output.size : capacity - 1] = 0;
    return output.size;
}

static WINAPI int print_list(void *file, const char *format, const u64 *arguments)
{
    (void)file;
    char text[4096];
    int size = format_text(text, sizeof text, format, arguments);
    console_write(text, strlen(text));
    return size;
}

static WINAPI int print_to_file(void *file, const char *format, ...)
{
    __builtin_ms_va_list arguments;
    __builtin_ms_va_start(arguments, format);
    int size = print_list(file, format, (const u64 *)arguments);
    __builtin_ms_va_end(arguments);
    return size;
}

static WINAPI int print(const char *format, ...)
{
    __builtin_ms_va_list arguments;
    __builtin_ms_va_start(arguments, format);
    int size = print_list(NULL, format, (const u64 *)arguments);
    __builtin_ms_va_end(arguments);
    return size;
}

static WINAPI int print_to_string(char *text, const char *format, ...)
{
    __builtin_ms_va_list arguments;
    __builtin_ms_va_start(arguments, format);
    int size = format_text(text, 1 << 20, format, (const u64 *)arguments);
    __builtin_ms_va_end(arguments);
    return size;
}

static WINAPI int print_line(const char *text)
{
    console_write(text, strlen(text));
    console_write("\n", 1);
    return 0;
}

static WINAPI u64 write_file(const void *data, u64 size, u64 count, void *file)
{
    (void)file;
    console_write(data, size * count);
    return count;
}

// Start-up settings, signal handlers and locks that mean nothing here.
static WINAPI u64 ignore(void)
{
    return 0;
}

const Export msvcrt_exports[] = {
    {"_acmdln", &command_line},
    {"__initenv", &environment},
    {"_fmode", &file_mode},
    {"__iob_func", iob_func},
    {"_errno", errno_address},
    {"__getmainargs", getmainargs},
    {"_initterm", initterm},
    {"_onexit", onexit},
    {"__dllonexit", onexit},
    {"_cexit", run_exit_functions},
    {"exit", exit_program},
    {"abort", abort_program},
    {"_amsg_exit", amsg_exit},
    {"malloc", allocate},
    {"calloc", allocate_zeroed},
    {"realloc", reallocate},
    {"free", release},
    {"memcpy", copy_memory},
    {"memmove", copy_memory},
    {"memset", set_memory},
    {"strlen", string_length},
    {"strncmp", compare_strings},
    {"_strdup", duplicate_string},
    {"_ultoa", unsigned_to_text},
    {"qsort", sort},
    {"wcslen", wide_length},
    {"wcscpy", wide_copy},
    {"wcscat", wide_append},
    {"wcscmp", wide_compare},
    {"_wcsicmp", wide_compare_ignoring_case},
    {"_wcslwr", wide_to_lower},
    {"wcschr", wide_find},
    {"wcsrchr", wide_find_last},
    EXPORT(PathMatchSpecW),
    {"printf", print},
    {"fprintf", print_to_file},
    {"vfprintf", print_list},
    {"sprintf", print_to_string},
    {"puts", print_line},
    {"fwrite", write_file},
    {"_setjmp", msvcrt_setjmp},
    {"longjmp", msvcrt_longjmp},
    {"fflush", ignore},
    {"signal", ignore},
    {"_lock", ignore},
    {"_unlock", ignore},
    {"__set_app_type", ignore},
    {"__setusermatherr", ignore},
    {"__lconv_init", ignore},
    {0},
};
