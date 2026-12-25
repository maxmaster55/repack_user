// The C library functions a program linked against msvcrt.dll imports.
#pragma once

#include "runtime.h"

// Call before pe_load: programs read their arguments through imported variables.
void msvcrt_init(void);

extern const Export msvcrt_exports[];
