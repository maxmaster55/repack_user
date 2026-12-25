// The few parts that cannot be written in C.

    .text

    .globl _start
_start:
    xorl %ebp, %ebp
    movl %esp, %eax             // argc, then argv[]
    andl $-16, %esp
    subl $12, %esp
    pushl %eax
    call loader_main

// long sys_call(long number, long a, long b, long c, long d, long e, long f)
    .globl sys_call
sys_call:
    pushl %ebx
    pushl %esi
    pushl %edi
    pushl %ebp
    movl 20(%esp), %eax
    movl 24(%esp), %ebx
    movl 28(%esp), %ecx
    movl 32(%esp), %edx
    movl 36(%esp), %esi
    movl 40(%esp), %edi
    movl 44(%esp), %ebp
    int $0x80
    popl %ebp
    popl %edi
    popl %esi
    popl %ebx
    ret

// noreturn void run_on_stack(void *stack_top, void (*function)(void *), void *argument)
    .globl run_on_stack
run_on_stack:
    movl 8(%esp), %eax
    movl 12(%esp), %ecx
    movl 4(%esp), %esp
    andl $-16, %esp
    xorl %ebp, %ebp
    subl $12, %esp
    pushl %ecx
    call *%eax
    ud2

// long start_thread(u32 flags, void *stack_top, void *thread_area,
//                   void (*function)(void *), void *argument)
// Returns the new thread's id, or a negative errno value.
    .globl start_thread
start_thread:
    pushl %ebx
    pushl %esi
    pushl %edi
    pushl %ebp
    movl 20(%esp), %ebx
    movl 24(%esp), %ecx
    andl $-16, %ecx
    subl $16, %ecx              // the child starts with its argument on the stack
    movl 36(%esp), %eax
    movl %eax, (%ecx)
    movl 32(%esp), %ebp         // survives into the child
    xorl %edx, %edx
    movl 28(%esp), %esi
    xorl %edi, %edi
    movl $120, %eax             // clone
    int $0x80
    testl %eax, %eax
    jz 1f
    popl %ebp
    popl %edi
    popl %esi
    popl %ebx
    ret
1:  movl %ebp, %eax
    xorl %ebp, %ebp
    call *%eax
    ud2

// noreturn void free_stack_and_exit(void *stack, u32 size)
// Must not touch the stack once it is unmapped.
    .globl free_stack_and_exit
free_stack_and_exit:
    movl 4(%esp), %ebx
    movl 8(%esp), %ecx
    movl $91, %eax              // munmap
    int $0x80
    xorl %ebx, %ebx
    movl $1, %eax               // exit (this thread only)
    int $0x80
    ud2

// Import stubs: a stub pushes the function's name and jumps here.
    .globl missing_import_entry
missing_import_entry:
    popl %eax
    andl $-16, %esp
    subl $12, %esp
    pushl %eax
    call missing_import
    ud2

    .section .note.GNU-stack, "", @progbits
