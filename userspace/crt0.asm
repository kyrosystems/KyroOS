bits 64
extern main
extern environ
extern print_flush
global _start

section .text
_start:
    ; thread.c stores argc at [rsp] and argv pointer at [rsp+16].
    mov rdi, [rsp]
    mov rsi, [rsp+16]
    mov rdx, [rsp+8]
    mov [rel environ], rdx
    and rsp, -16
    call main

    mov rbx, rax
    call print_flush
    mov rdi, rbx
    mov rax, 0
    int 0x80

.hang:
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
