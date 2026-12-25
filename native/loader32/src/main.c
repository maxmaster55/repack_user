// loader32: runs one of two 32-bit Windows decoders on a file, without Wine.
//
// It is not a sandbox. The program only gets two files through the Windows
// functions here, but it is native code: run the loader itself in one
// (bubblewrap, no network, no home folder).
#include "files.h"
#include "objects.h"
#include "pe.h"
#include "system.h"

typedef struct {
    const char *codec;
    const char *input_name, *output_name; // the extensions the decoders expect
    const char *command;                  // comes before the options
} Decoder;

// Command lines as in the installers' arc.ini.
static const Decoder decoders[] = {
    {"mpzz", "packed.tmp", "data.tmp", ""},
    {"mpz", "packed.mpz", "data.mp3", " d"},
};

static _Noreturn void usage(void)
{
    static const char text[] =
        "usage: loader32 mpzz|mpz --exe WINDOWS_EXE [--options TEXT] INPUT_FILE OUTPUT_FILE\n";
    SYS(NR_write, 2, text, sizeof text - 1, 0, 0, 0);
    SYS(NR_exit_group, 2, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}

// ---- Crashes ----

enum { SIGILL = 4, SIGBUS = 7, SIGFPE = 8, SIGSEGV = 11 };

static void on_crash(int signal, const u32 *info, const u32 *context)
{
    enum { UC_EIP = 19 }; // index of eip in the i386 ucontext
    enum { SI_ADDR = 3 };
    u32 offset;
    const char *module = pe_describe(context[UC_EIP], &offset);
    die("the program crashed: signal %d at %s+%x, memory address %x", signal, module, offset,
        info[SI_ADDR]);
}

static void catch_crashes(void)
{
    enum { SA_SIGINFO = 4, SA_ONSTACK = 0x08000000, SA_NODEFER = 0x40000000 };
    static u8 stack[16384] __attribute__((aligned(16)));
    const struct {
        void *stack;
        u32 flags, size;
    } alternate = {stack, 0, sizeof stack}; // the main thread's stack may have overflowed
    SYS(NR_sigaltstack, &alternate, 0, 0, 0, 0, 0);
    const struct {
        void (*handler)(int, const u32 *, const u32 *);
        u32 flags;
        void *restorer;
        u32 mask[2];
    } action = {on_crash, SA_SIGINFO | SA_ONSTACK, NULL, {0, 0}};
    static const int signals[] = {SIGILL, SIGBUS, SIGFPE, SIGSEGV};
    for (u32 i = 0; i < sizeof signals / sizeof *signals; i++)
        SYS(NR_rt_sigaction, signals[i], &action, 0, sizeof action.mask, 0, 0);
}

// ---- Start ----

static void append(char *to, size_t capacity, const char *text)
{
    size_t used = strlen(to);
    if (!copy_text(to + used, capacity - used, text))
        die("the options are too long");
}

// Called from entry.S with the initial stack: argc, then the arguments.
_Noreturn void loader_main(const u32 *stack)
{
    const char *const *arguments = (const char *const *)(stack + 1);
    const char *exe = NULL, *options = "", *files[2];
    const Decoder *decoder = NULL;
    u32 count = 0;
    if (stack[0] < 2)
        usage();
    for (u32 i = 0; i < sizeof decoders / sizeof *decoders; i++)
        if (!strcmp(arguments[1], decoders[i].codec))
            decoder = &decoders[i];
    if (!decoder)
        usage();
    for (u32 i = 2; i < stack[0]; i++) {
        if (!strcmp(arguments[i], "--exe") && i + 1 < stack[0])
            exe = arguments[++i];
        else if (!strcmp(arguments[i], "--options") && i + 1 < stack[0])
            options = arguments[++i];
        else if (count < 2 && memcmp(arguments[i], "--", 2))
            files[count++] = arguments[i];
        else
            usage();
    }
    if (!exe || count != 2)
        usage();

    catch_crashes();
    pe_load_program(exe);
    files_open(files[0], decoder->input_name, files[1], decoder->output_name);

    char command[512] = "";
    const char *parts[] = {pe_program_name(),
                           decoder->command,
                           *options ? " " : "",
                           options,
                           " ",
                           decoder->input_name,
                           " ",
                           decoder->output_name};
    for (u32 i = 0; i < sizeof parts / sizeof *parts; i++)
        append(command, sizeof command, parts[i]);
    system_set_command_line(command);
    run_main_thread(pe_stack_size(), pe_run_program, NULL);
}
