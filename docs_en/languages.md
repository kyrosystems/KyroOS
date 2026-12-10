# Language recipes

All four examples below have been built and executed through KPM under QEMU. Run commands at the repository root on Linux. See [porting prerequisites](porting_applications.md). The files are built outside the ISO. Run `python3 tests/console_smoke.py --ports` for the complete source-to-execution test.

## C

[kyroolib.h](../userspace/lib/libc/kyroolib.h) supplies syscall wrappers, formatted output and allocation. Startup invokes `main` and flushes on return. Call `print_flush()` before blocking for input to make prompts visible.

```c
#include <kyroolib.h>
int main(int argc, char **argv) {
    printf("PORT-C-OK %s\n", argc > 1 ? argv[1] : "guest");
    return 0;
}
```

```sh
python3 tools/kyrocc.py examples/ports/hello.c -o build/ports/hello-c
```

## C++17

Templates and constant evaluation can work without libstdc++. Give the C boundary C linkage. Exceptions and RTTI are disabled. Avoid complex global constructors. Before using `new` and `delete`, provide allocation failure handling and the necessary deallocation variants.

```cpp
extern "C" void print(const char *);
template <int Answer> struct Check {
    static constexpr bool correct = Answer == 42;
};
extern "C" int main(int, char **) {
    static_assert(Check<6 * 7>::correct);
    print("PORT-CPP-OK\n");
    return 0;
}
```

```sh
python3 tools/kyrocc.py examples/ports/hello.cpp -o build/ports/hello-cpp
```

## Rust 2021

The compiler emits an object without `std` or a separate entry routine, with `panic=abort`. The exported C function receives a pointer to a null-terminated string. To use `alloc`, supply an allocator and a panic strategy and inspect which runtime symbols this rustc requires. A normal Linux Cargo executable uses a different runtime.

```rust
#![no_std]
#![no_main]
extern "C" {
    fn print(s: *const u8);
}
#[no_mangle]
pub extern "C" fn main(_argc: i32, _argv: *const *const u8) -> i32 {
    // The string has static lifetime and a C terminator.
    unsafe { print(b"PORT-RUST-OK\n\0".as_ptr()); }
    0
}
```

```sh
python3 tools/kyrocc.py examples/ports/hello.rs -o build/ports/hello-rs
```

## NASM x86-64

This function uses System V AMD64. Align the stack to 16 bytes before calling `print`, pass the string address in RDI and return a status in EAX. Execution returns to `crt0`. A direct kernel request instead uses the [syscall ABI](syscalls.md), whose fourth argument is in R10.

```asm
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
```

```sh
python3 tools/kyrocc.py examples/ports/hello.asm -o build/ports/hello-asm
```

## Adding another language

If a compiler can emit freestanding x86-64 ELF objects, first export a small C-callable function. Write `bridge.c` to declare it, call it from `main` and print the result. Link with `python3 tools/kyrocc.py bridge.c function.o -o build/bridge`. Start with two integers, then try bytes plus a length. Check structure layout, lifetimes and who frees each allocation. Keep managed objects inside their runtime.

| Family | Porting requirements before applications can run |
|---|---|
| Zig, D, Nim | Try freestanding or generated C output. Audit libc, panic handling, thread-local storage and allocator dependencies |
| Go | Port runtime scheduling, memory, timers, signals, syscalls and network polling. Selecting AMD64 alone is insufficient |
| Python, Lua, JavaScript | Start with a static interpreter. Add streams, files and library search. Exercise exception handling, Unicode and recursion |
| Java, Kotlin, Scala | Supply a compatible JVM, JDK system libraries and JNI. See [JDK planning](toolchains.md) |
| C# and F# | Port a CLR or AOT runtime including GC, metadata, threads and base libraries |
| WebAssembly | Provide an engine and import adapters. Start with pure computation and grant clock or file access deliberately |
| Shell | Use [supported syntax](shell.md). Test Bash requirements with actual scripts |

These are porting prerequisites. Runtime availability and application compatibility outside the four tested examples require separate evidence.
