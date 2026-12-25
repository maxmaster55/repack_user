// Windows threads on top of pthreads, with the per-thread block Windows code expects.
#pragma once

#include "objects.h"

extern _Thread_local Object *current_thread;

// Run the loaded program on a thread of its own. Its end is the end of the process.
void threads_start_program(void);

// Turn SIGSEGV and its relatives into an error message.
void threads_catch_crashes(void);

extern const Export threads_exports[];
