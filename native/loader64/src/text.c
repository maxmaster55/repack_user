#include "text.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

enum { CP_WESTERN = 1252, CP_UTF8 = 65001 };

size_t utf16_length(const u16 *text)
{
    size_t length = 0;
    while (text[length])
        length++;
    return length;
}

size_t utf8_from_utf16(const u16 *from, size_t length, char *to, size_t capacity)
{
    size_t size = 0;
    for (size_t i = 0; i < length; i++) {
        u32 c = from[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < length)
            c = 0x10000 + ((c & 0x3ff) << 10) + (from[++i] & 0x3ff);
        int extra = c < 0x80 ? 0 : c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
        if (capacity) {
            static const u8 lead[] = {0, 0xc0, 0xe0, 0xf0};
            if (size + extra + 1 > capacity)
                return 0;
            to[size] = lead[extra] | c >> (6 * extra);
            for (int k = 1; k <= extra; k++)
                to[size + k] = 0x80 | (c >> (6 * (extra - k)) & 0x3f);
        }
        size += extra + 1;
    }
    return size;
}

size_t utf16_from_utf8(const char *from, size_t length, u16 *to, size_t capacity)
{
    size_t size = 0;
    for (size_t i = 0; i < length;) {
        u8 first = from[i++];
        int extra = first < 0xc0 ? 0 : first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        u32 c = extra ? first & (0x3f >> extra) : first;
        for (; extra && i < length; extra--)
            c = c << 6 | (from[i++] & 0x3f);
        size_t units = c > 0xffff ? 2 : 1;
        if (capacity) {
            if (size + units > capacity)
                return 0;
            if (units == 2) {
                to[size] = 0xd800 + ((c - 0x10000) >> 10);
                to[size + 1] = 0xdc00 + (c & 0x3ff);
            } else {
                to[size] = c;
            }
        }
        size += units;
    }
    return size;
}

u16 *utf16_copy(const char *text)
{
    size_t size = strlen(text) + 1;
    u16 *copy = calloc(size, sizeof *copy);
    if (!copy)
        die("out of memory");
    utf16_from_utf8(text, size, copy, size);
    return copy;
}

u16 utf16_lower(u16 c)
{
    return c < 0x80 ? tolower(c) : c;
}

// Every other code page is treated as Latin-1: the programs only use ASCII there.
static WINAPI int MultiByteToWideChar(u32 code_page, u32 flags, const char *from, i32 length,
                                      u16 *to, i32 capacity)
{
    (void)flags;
    size_t count = length < 0 ? strlen(from) + 1 : (size_t)length;
    size_t size = count;
    if (code_page == CP_UTF8)
        size = utf16_from_utf8(from, count, to, capacity);
    else if (capacity && size > (size_t)capacity)
        size = 0;
    else if (capacity)
        for (size_t i = 0; i < count; i++)
            to[i] = (u8)from[i];
    if (!size)
        last_error = ERROR_INSUFFICIENT_BUFFER;
    return size;
}

static WINAPI int WideCharToMultiByte(u32 code_page, u32 flags, const u16 *from, i32 length,
                                      char *to, i32 capacity, const char *replacement,
                                      int *replaced)
{
    (void)flags, (void)replacement;
    size_t count = length < 0 ? utf16_length(from) + 1 : (size_t)length;
    size_t size = count;
    if (replaced)
        *replaced = 0;
    if (code_page == CP_UTF8)
        size = utf8_from_utf16(from, count, to, capacity);
    else if (capacity && size > (size_t)capacity)
        size = 0;
    else if (capacity)
        for (size_t i = 0; i < count; i++)
            to[i] = from[i] < 0x100 ? from[i] : '?';
    if (!size)
        last_error = ERROR_INSUFFICIENT_BUFFER;
    return size;
}

static WINAPI u32 GetACP(void)
{
    return CP_WESTERN;
}

static WINAPI u32 GetOEMCP(void)
{
    return CP_UTF8;
}

static WINAPI int IsValidCodePage(u32 code_page)
{
    return code_page == CP_WESTERN || code_page == CP_UTF8;
}

typedef struct {
    u32 max_char_size;
    u8 default_char[2], lead_bytes[12];
} CodePageInfo;

static WINAPI int GetCPInfo(u32 code_page, CodePageInfo *info)
{
    *info = (CodePageInfo){.max_char_size = code_page == CP_UTF8 ? 4 : 1, .default_char = "?"};
    return 1;
}

// Character classes, which C libraries read once to build their isalpha() tables.
static WINAPI int GetStringTypeW(u32 kind, const u16 *text, i32 length, u16 *classes)
{
    enum { UPPER = 1, LOWER = 2, DIGIT = 4, SPACE = 8, PUNCT = 16, CONTROL = 32, BLANK = 64 };
    enum { HEX = 128, ALPHA = 256, DEFINED = 512, CT_CTYPE1 = 1 };
    size_t count = length < 0 ? utf16_length(text) + 1 : (size_t)length;
    for (size_t i = 0; i < count; i++) {
        int c = text[i];
        classes[i] = 0;
        if (kind == CT_CTYPE1 && c < 0x80)
            classes[i] = (isupper(c) ? UPPER : 0) | (islower(c) ? LOWER : 0) |
                         (isdigit(c) ? DIGIT : 0) | (isspace(c) ? SPACE : 0) |
                         (ispunct(c) ? PUNCT : 0) | (iscntrl(c) ? CONTROL : 0) |
                         (isblank(c) ? BLANK : 0) | (isxdigit(c) ? HEX : 0) |
                         (isalpha(c) ? ALPHA : 0) | DEFINED;
    }
    return 1;
}

static WINAPI int LCMapStringW(u32 locale, u32 flags, const u16 *from, i32 length, u16 *to,
                               i32 capacity)
{
    (void)locale;
    enum { TO_LOWER = 0x100, TO_UPPER = 0x200 };
    i32 count = length < 0 ? (i32)utf16_length(from) + 1 : length;
    if (!capacity)
        return count;
    if (count > capacity) {
        last_error = ERROR_INSUFFICIENT_BUFFER;
        return 0;
    }
    for (i32 i = 0; i < count; i++) {
        to[i] = from[i];
        if (flags & TO_LOWER)
            to[i] = utf16_lower(from[i]);
        else if (flags & TO_UPPER && from[i] < 0x80)
            to[i] = toupper(from[i]);
    }
    return count;
}

const Export text_exports[] = {
    EXPORT(MultiByteToWideChar),
    EXPORT(WideCharToMultiByte),
    EXPORT(GetACP),
    EXPORT(GetOEMCP),
    {"GetConsoleOutputCP", GetOEMCP},
    {"GetConsoleCP", GetOEMCP},
    EXPORT(IsValidCodePage),
    EXPORT(GetCPInfo),
    EXPORT(GetStringTypeW),
    EXPORT(LCMapStringW),
    {0},
};
