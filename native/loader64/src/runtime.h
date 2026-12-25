// Shared state of the loader: settings, the two data streams, errors and the way out.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "windows.h"

typedef struct {
    int threads;          // processors the program is told about
    u64 memory;           // most memory to report as available; 0 for no limit
    bool trace;           // log Windows calls (LOADER64_TRACE)
    const char *exe_name; // file name of the program, without its folder
    char **arguments;     // the program's command line, NULL-terminated
    int argument_count;

    // Called once when the program ends. Returns NULL if all data was decoded.
    const char *(*check_result)(u32 exit_code);
} Settings;

extern Settings settings;
extern _Thread_local u32 last_error;

// Report a fatal error, with the program's own last words, and end the process.
_Noreturn void die(const char *format, ...) __attribute__((format(printf, 1, 2)));

void trace(const char *format, ...) __attribute__((format(printf, 1, 2)));

// End the process on behalf of the program. Success needs check_result to agree.
_Noreturn void program_exit(u32 exit_code);

// Text the program prints; kept to explain a failure, never mixed with the data.
void console_write(const char *text, size_t size);

// Packed data. Reads until `size` bytes are in, or less at the end of the input.
size_t input_read(void *to, size_t size);
void input_expect(void *to, size_t size, const char *what);

// Decoded data.
void output_write(const void *from, size_t size);
u64 output_total(void);

// Print "progress <bytes written>" to stderr every second.
void progress_start(void);
