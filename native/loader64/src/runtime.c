#include "runtime.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

Settings settings;
_Thread_local u32 last_error;

static atomic_ullong written;

enum { CONSOLE_KEPT = 2048 };
static char console[CONSOLE_KEPT + 1];
static size_t console_size;
static pthread_mutex_t console_lock = PTHREAD_MUTEX_INITIALIZER;

// Only the first thread to get here ends the process; others wait for that.
static void claim_exit(void)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
}

static void print_console(void)
{
    // The caller may have been interrupted while holding the lock.
    if (pthread_mutex_trylock(&console_lock))
        return;
    bool line_start = true;
    for (size_t i = 0; i < console_size; i++) {
        char c = console[i] == '\r' ? '\n' : console[i];
        if (c == '\n' && line_start)
            continue;
        if (line_start)
            fputs("  | ", stderr);
        fputc(c, stderr);
        line_start = c == '\n';
    }
    if (!line_start)
        fputc('\n', stderr);
}

void die(const char *format, ...)
{
    claim_exit();
    va_list arguments;
    va_start(arguments, format);
    fputs("loader64: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    print_console();
    _exit(1);
}

void trace(const char *format, ...)
{
    if (!settings.trace)
        return;
    char line[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    fprintf(stderr, "[%d] %s\n", gettid(), line);
}

void program_exit(u32 exit_code)
{
    trace("exit code %u", exit_code);
    const char *problem = settings.check_result(exit_code);
    if (problem)
        die("%s (exit code %u, %llu bytes written)", problem, exit_code,
            (unsigned long long)output_total());
    claim_exit();
    fprintf(stderr, "progress %llu\n", (unsigned long long)output_total());
    _exit(0);
}

void console_write(const char *text, size_t size)
{
    pthread_mutex_lock(&console_lock);
    if (settings.trace)
        fwrite(text, 1, size, stderr);
    if (size > CONSOLE_KEPT) {
        text += size - CONSOLE_KEPT;
        size = CONSOLE_KEPT;
    }
    if (console_size + size > CONSOLE_KEPT) {
        size_t drop = console_size + size - CONSOLE_KEPT;
        memmove(console, console + drop, console_size - drop);
        console_size -= drop;
    }
    memcpy(console + console_size, text, size);
    console_size += size;
    pthread_mutex_unlock(&console_lock);
}

size_t input_read(void *to, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t got = read(STDIN_FILENO, (char *)to + done, size - done);
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0)
            die("cannot read the packed data: %s", strerror(errno));
        if (got == 0)
            break;
        done += got;
    }
    return done;
}

void input_expect(void *to, size_t size, const char *what)
{
    if (input_read(to, size) != size)
        die("the packed data ends inside %s", what);
}

void output_write(const void *from, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t put = write(STDOUT_FILENO, (const char *)from + done, size - done);
        if (put < 0 && errno == EINTR)
            continue;
        if (put < 0)
            die("cannot write the decoded data: %s", strerror(errno));
        done += put;
        atomic_fetch_add(&written, put);
    }
}

u64 output_total(void)
{
    return atomic_load(&written);
}

static void *report_progress(void *unused)
{
    for (;;) {
        sleep(1);
        fprintf(stderr, "progress %llu\n", (unsigned long long)output_total());
    }
    return unused;
}

void progress_start(void)
{
    pthread_t thread;
    if (pthread_create(&thread, NULL, report_progress, NULL))
        die("cannot start the progress thread");
    pthread_detach(thread);
}
