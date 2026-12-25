// Text conversion between UTF-8 and the UTF-16 used by Windows.
#pragma once

#include "runtime.h"

size_t utf16_length(const u16 *text);

// Convert `length` units. Returns the size of the result, or 0 if it exceeds
// `capacity`. A capacity of 0 only measures.
size_t utf8_from_utf16(const u16 *from, size_t length, char *to, size_t capacity);
size_t utf16_from_utf8(const char *from, size_t length, u16 *to, size_t capacity);

// A new NUL-terminated copy.
u16 *utf16_copy(const char *text);

u16 utf16_lower(u16 c);

extern const Export text_exports[];
