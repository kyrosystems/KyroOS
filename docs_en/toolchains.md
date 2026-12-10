# Porting compilers, linkers and runtimes

## Choose a milestone

First build a KyroOS program on Linux. Next make the cross-compiler select KyroOS headers, startup and libraries by default. Finally run the compiler itself inside KyroOS. The first stage works for the examples. The tree does not yet provide an upstream GCC or LLVM operating-system target.

| Term | Meaning | Initial setting |
|---|---|---|
| build | Machine building the compiler | Linux x86-64 |
| host | Machine executing the compiler | Linux x86-64 |
| target | Machine executing generated code | KyroOS x86-64 |

For an ordinary Autoconf application `--host` identifies where the application runs. A code-generating tool commonly also needs `--target`. Add recognition to config.sub and the compiler before relying on a new platform name.

## Stage 0. Check the code generator and linker boundary

```sh
mkdir -p build/toolchain
gcc -std=c11 -O2 -ffreestanding -fno-stack-protector -fno-pie -fno-pic \
  -mno-red-zone -ffunction-sections -fdata-sections \
  -Iuserspace/lib/libc -Isrc/include -Ilimine \
  -c examples/ports/hello.c -o build/toolchain/hello.o
readelf -rW build/toolchain/hello.o
nm -u build/toolchain/hello.o
python3 tools/kyrocc.py build/toolchain/hello.o -o build/toolchain/hello
readelf -lW build/toolchain/hello
nm -u build/toolchain/hello
```

References to `print_flush` and similar functions may be unresolved in the object. Resolve them at the final link. Check `readelf -SW` for `.init_array`, `.eh_frame`, `.tdata` and `.tbss`. Programs relying on these may require constructors, stack unwinding or thread-local storage beyond what current startup supports.

## Stage 1. Build a sysroot

1. Use a separate directory per ABI revision. Install public libc headers and their transitive types under `usr/include`. Compile a minimal translation unit against each header. Some declarations are shared with the kernel so copying a single header is insufficient.
2. Run `make -C userspace libs` and `make -s -C userspace sdk-objects`. Paths are relative to `userspace/`. Create archives for libc and other libraries from their respective objects. Keep host shared libraries out of the target link.
3. Assemble `crt0.asm` as elf64 and distribute `linker.ld` with the SDK. At entry RSP holds argc, RSP+8 the environment pointer and RSP+16 the argv pointer. Ordinary functions use System V AMD64. Kernel requests use `int 0x80`.
4. Build the needed target compiler-rt or libgcc arithmetic helpers. Inspect dependencies with `nm -u`. Use `-nostdlib` and an explicit list of target archives. Verify the lack of a dynamic interpreter.
5. Record the toolchain versions, ABI revision, source hashes and smoke tests. Move the SDK to catch unexpected absolute paths.

## Stage 2. Add a first-class target

Teach binutils the system name, x86-64 ELF format and linker emulation and test relocations. In GCC provide OS headers, a target macro and startup, library and linker defaults. Start with C and disable unported shared, threading and Linux runtime dependencies. For LLVM reuse the x86-64 backend. Teach Triple and the Clang driver about the OS and its ToolChain. Inspect the chosen commands with `-###` and include search paths with `-v`.

For CMake start with `CMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY` and `CMAKE_SYSTEM_NAME=Generic` and supply a real compiler, archiver and sysroot. Keep native generators separate. Move execution-based probes into a guest harness. In Meson separate native and cross files and require an execution wrapper. The example `kyrocc.py` tool is for explicit compilation and linking. It does not emulate all driver flags.

## Stage 3. Run the tools on KyroOS

First emit a single object and inspect it on the host. Add static linking, archives, multi-file inputs and child processes. Verify temporary files, rename, disk errors and interrupted builds. Then rebuild the compiler using itself. Compare successive stages using identical paths and timestamps. Keep regression tests for arithmetic, pointers, structures, varargs, alignment and libc calls.

## Large ports

**Git.** Start with zlib and the file layer. Exercise init, index, locks, atomic rename, commit and log. Add processes, path handling, transports, libcurl, authenticated TLS and SSH. Do not send credentials until authentication works. KPM must eventually install helpers and templates.

**Java 8, 18 and 21.** Build each JDK separately with an appropriate host bootstrap JDK. Port JVM platform code, native methods, file I/O, time, interpreted execution, safepoints, threads, signals and memory reservation. Test GC, `java -version`, Hello World, `javac`, `jar`, JNI, NIO, networking, TLS and each release's test suites. JIT needs controlled executable page permissions. Include virtual threads for Java 21. Publishing full JDKs requires multi-file packages and addressing the current 8 MiB limit. Track work in [TODO](../TODO.md).
