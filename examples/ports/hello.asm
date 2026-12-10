bits 64
global main
extern print
section .rodata
    greeting: db "PORT-ASM-OK", 10, 0
section .text
main:
    sub rsp, 8
    lea rdi, [rel greeting]
    call print
    add rsp, 8
    xor eax, eax
    ret
section .note.GNU-stack noalloc noexec nowrite progbits
