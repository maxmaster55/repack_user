// The host side of cls-magic2 (lolz), which the original installer runs through
// cls-magic2.dll.
#pragma once

#include "runtime.h"

// The program's arguments for decoding.
extern char *magic2_arguments[];

// Create what the program looks for when it starts. Call before starting it.
void magic2_prepare(void);

// Serve the program's reads and writes until it ends the process.
_Noreturn void magic2_serve(void);

const char *magic2_check_result(u32 exit_code);

extern const Export magic2_exports[];
