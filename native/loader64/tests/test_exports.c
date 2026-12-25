// Calls the emulated functions the way a Windows program would, through the export
// lists. No Windows program is needed, so this runs anywhere.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "memory.h"
#include "msvcrt.h"
#include "objects.h"
#include "text.h"
#include "threads.h"

static int failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void *find(const Export *list, const char *name)
{
    for (; list->name; list++)
        if (!strcmp(list->name, name))
            return list->address;
    printf("no export named %s\n", name);
    exit(1);
}

// A Windows variadic call, checked against the expected text.
#define CHECK_FORMAT(expected, ...)                                                                \
    do {                                                                                           \
        char text[256];                                                                            \
        int size = format(text, __VA_ARGS__);                                                      \
        if (strcmp(text, expected) || size != (int)strlen(expected)) {                             \
            printf("%s:%d: got \"%s\", expected \"%s\"\n", __FILE__, __LINE__, text, expected);    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void test_printf(void)
{
    WINAPI int (*format)(char *, const char *, ...) = find(msvcrt_exports, "sprintf");
    static const u16 wide[] = {'w', 0xe9, 0};
    CHECK_FORMAT("100% -5 4294967291", "100%% %d %u", -5, -5);
    CHECK_FORMAT("1234567890123 -1", "%I64d %I64d", 1234567890123ll, -1ll);
    CHECK_FORMAT("ffffffffff 7b", "%I64x %lx", 0xffffffffffull, 0x7b);
    CHECK_FORMAT("9999999999|0042|   7", "%llu|%04d|%*u", 9999999999ull, 42, 4, 7);
    CHECK_FORMAT("3.142 a z", "%.3f %c %s", 3.14159, 'a', "z");
    CHECK_FORMAT("w\xc3\xa9 w\xc3\xa9 (null)", "%ls %S %s", wide, wide, (char *)NULL);
    CHECK_FORMAT("ab  |  ab|a", "%-4s|%4s|%.1s", "ab", "ab", "ab");
}

static bool path_matches(const char *path, const char *pattern)
{
    WINAPI int (*match)(const u16 *, const u16 *) = find(msvcrt_exports, "PathMatchSpecW");
    u16 *wide_path = utf16_copy(path), *wide_pattern = utf16_copy(pattern);
    bool result = match(wide_path, wide_pattern);
    free(wide_path);
    free(wide_pattern);
    return result;
}

static void test_path_match(void)
{
    CHECK(path_matches("file.TXT", "*.txt"));
    CHECK(path_matches("no_dot", "*.*"));
    CHECK(path_matches("a.b.txt", "*.t?t"));
    CHECK(path_matches("", "*"));
    CHECK(!path_matches("file.txt", "*.tx"));
    CHECK(!path_matches("file", "file?"));
}

static void test_text(void)
{
    static const char utf8[] = "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x8e\xae"; // 1 to 4 bytes long
    u16 *wide = utf16_copy(utf8);
    CHECK(utf16_length(wide) == 5); // the last one takes two units
    char back[sizeof utf8];
    CHECK(utf8_from_utf16(wide, 6, back, sizeof back) == sizeof utf8 && !strcmp(back, utf8));
    CHECK(utf8_from_utf16(wide, 6, back, sizeof back - 1) == 0);
    CHECK(utf16_from_utf8("\xe2", 1, wide, 5) == 1); // cut short, must not read on
    free(wide);
}

static void test_memory(void)
{
    WINAPI u8 *(*alloc)(u8 *, u64, u32, u32) = find(memory_exports, "VirtualAlloc");
    WINAPI int (*release)(u8 *, u64, u32) = find(memory_exports, "VirtualFree");
    enum { COMMIT = 0x1000, RESERVE = 0x2000, DECOMMIT = 0x4000, RELEASE = 0x8000 };
    u8 *block = alloc(NULL, 200000, RESERVE, PAGE_NOACCESS);
    CHECK(block && (u64)block % 65536 == 0);
    CHECK(alloc(block + 70000, 10, COMMIT, PAGE_READWRITE) == block + 69632);
    block[70000] = 1;
    CHECK(!alloc(block + 196608, 65536, COMMIT, PAGE_READWRITE)); // reaches past the end
    CHECK(release(block + 69632, 4096, DECOMMIT));
    CHECK(alloc(block + 69632, 4096, COMMIT, PAGE_READWRITE) && block[70000] == 0);
    CHECK(release(block, 0, RELEASE));
    CHECK(!release(block, 0, RELEASE));

    WINAPI u8 *(*grow)(void *, u32, u8 *, u64) = find(memory_exports, "HeapReAlloc");
    WINAPI u64 (*size)(void *, u32, u8 *) = find(memory_exports, "HeapSize");
    WINAPI int (*heap_free)(void *, u32, u8 *) = find(memory_exports, "HeapFree");
    enum { ZERO = 8 };
    u8 *heap = grow(NULL, ZERO, NULL, 10);
    memset(heap, 7, 10);
    heap = grow(NULL, ZERO, heap, 5000);
    CHECK(heap[9] == 7 && heap[10] == 0 && heap[4999] == 0);
    CHECK(size(NULL, 0, heap) == 5000 && (u64)heap % 16 == 0);
    heap_free(NULL, 0, heap);
}

static WINAPI void *(*create_event)(void *, int, int, const char *);
static WINAPI void *(*create_semaphore)(void *, i32, i32, const char *);
static WINAPI int (*release_semaphore)(void *, i32, i32 *);
static WINAPI u32 (*wait)(u32, void **, int, u32);
static WINAPI int (*set_event)(void *);

static void test_waiting(void)
{
    void *manual = create_event(NULL, 1, 1, NULL), *automatic = create_event(NULL, 0, 1, NULL);
    void *both[] = {automatic, manual};
    CHECK(wait(2, both, 1, 0) == 0);
    CHECK(wait(2, both, 1, 20) == WAIT_TIMEOUT); // the first wait used up `automatic`
    CHECK(wait(2, both, 0, 0) == 1);
    set_event(automatic);
    CHECK(wait(2, both, 0, 0) == 0);

    i32 previous = -1;
    void *semaphore = create_semaphore(NULL, 0, 2, NULL);
    CHECK(release_semaphore(semaphore, 2, &previous) && previous == 0);
    CHECK(!release_semaphore(semaphore, 1, NULL)); // over its maximum
    CHECK(wait(1, &semaphore, 0, 0) == 0 && wait(1, &semaphore, 0, 0) == 0);
    CHECK(wait(1, &semaphore, 0, 0) == WAIT_TIMEOUT);

    object_release(create_event(NULL, 0, 0, "Global\\name"));
    CHECK(!object_open(OBJECT_EVENT, "name")); // gone with its last handle
    void *named = create_event(NULL, 0, 0, "Global\\name");
    CHECK(object_open(OBJECT_EVENT, "name") == named);
}

// Pass a token round a ring of threads. A lost wake-up would leave it hanging, and
// an automatic event that woke two threads would spoil the count.
enum { RING = 8, ROUNDS = 5000 };
static void *ring[RING];
static int counter;

static WINAPI u32 pass_token(void *argument)
{
    u64 place = (u64)argument;
    for (int i = 0; i < ROUNDS; i++) {
        wait(1, &ring[place], 0, INFINITE);
        counter++; // only the holder of the token gets here
        set_event(ring[(place + 1) % RING]);
    }
    return place;
}

static void test_threads(void)
{
    WINAPI void *(*create)(void *, u64, WINAPI u32 (*)(void *), void *, u32, u32 *) =
        find(threads_exports, "CreateThread");
    WINAPI u32 (*resume)(void *) = find(threads_exports, "ResumeThread");
    enum { SUSPENDED = 4 };
    void *threads[RING];
    for (int i = 0; i < RING; i++)
        ring[i] = create_event(NULL, 0, 0, NULL);
    for (u64 i = 0; i < RING; i++)
        threads[i] = create(NULL, 0, pass_token, (void *)i, i == 3 ? SUSPENDED : 0, NULL);
    set_event(ring[0]);
    CHECK(wait(RING, threads, 1, 50) == WAIT_TIMEOUT); // stuck at the suspended thread
    CHECK(counter == 3);
    CHECK(resume(threads[3]) == 1);
    CHECK(wait(RING, threads, 1, 60000) == 0);
    CHECK(counter == RING * ROUNDS);
    CHECK(((Object *)threads[5])->thread.exit_code == 5);
}

int main(void)
{
    create_event = find(objects_exports, "CreateEventA");
    create_semaphore = find(objects_exports, "CreateSemaphoreA");
    release_semaphore = find(objects_exports, "ReleaseSemaphore");
    wait = find(objects_exports, "WaitForMultipleObjects");
    set_event = find(objects_exports, "SetEvent");
    test_printf();
    test_path_match();
    test_text();
    test_memory();
    test_waiting();
    test_threads();
    printf(failures ? "%d checks failed\n" : "all checks passed\n", failures);
    return failures != 0;
}
