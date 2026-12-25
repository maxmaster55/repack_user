// setjmp and longjmp for the Windows calling convention, which unlike ours also
// preserves rsi, rdi and xmm6-15. Both take the 256-byte jump buffer in rcx.

    .text

    .globl msvcrt_setjmp
    .type msvcrt_setjmp, @function
msvcrt_setjmp:
    mov %rbx, 0(%rcx)
    mov %rbp, 8(%rcx)
    mov %rsi, 16(%rcx)
    mov %rdi, 24(%rcx)
    mov %r12, 32(%rcx)
    mov %r13, 40(%rcx)
    mov %r14, 48(%rcx)
    mov %r15, 56(%rcx)
    lea 8(%rsp), %rax          // the caller's stack pointer after we return
    mov %rax, 64(%rcx)
    mov (%rsp), %rax           // and where we return to
    mov %rax, 72(%rcx)
    movups %xmm6, 80(%rcx)
    movups %xmm7, 96(%rcx)
    movups %xmm8, 112(%rcx)
    movups %xmm9, 128(%rcx)
    movups %xmm10, 144(%rcx)
    movups %xmm11, 160(%rcx)
    movups %xmm12, 176(%rcx)
    movups %xmm13, 192(%rcx)
    movups %xmm14, 208(%rcx)
    movups %xmm15, 224(%rcx)
    xor %eax, %eax
    ret

    .globl msvcrt_longjmp
    .type msvcrt_longjmp, @function
msvcrt_longjmp:
    mov %edx, %eax             // setjmp returns the value passed, but never 0
    test %eax, %eax
    jnz 1f
    inc %eax
1:  mov 0(%rcx), %rbx
    mov 8(%rcx), %rbp
    mov 16(%rcx), %rsi
    mov 24(%rcx), %rdi
    mov 32(%rcx), %r12
    mov 40(%rcx), %r13
    mov 48(%rcx), %r14
    mov 56(%rcx), %r15
    movups 80(%rcx), %xmm6
    movups 96(%rcx), %xmm7
    movups 112(%rcx), %xmm8
    movups 128(%rcx), %xmm9
    movups 144(%rcx), %xmm10
    movups 160(%rcx), %xmm11
    movups 176(%rcx), %xmm12
    movups 192(%rcx), %xmm13
    movups 208(%rcx), %xmm14
    movups 224(%rcx), %xmm15
    mov 64(%rcx), %rsp
    jmp *72(%rcx)

    .section .note.GNU-stack, "", @progbits
