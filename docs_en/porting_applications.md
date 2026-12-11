# Porting an application to KyroOS

Start with a small, reproducible static ELF that runs as `user`, handles a failure and returns the right status. Install GCC, G++, binutils, NASM, Python 3 and rustc with the Linux x86-64 target on an x86-64 Linux host. Build the [live ISO](build.md) before the guest tests.

## 1. Classify the port

| Software | First milestone | Evidence |
|---|---|---|
| Codec or calculation library | Isolate pure code from files, clocks and threads | Compare known answers on the host and guest |
| Native command | Replace startup and libc dependencies | Argument, stream, file and exit tests |
| Runtime or interpreter | Implement the minimum operating system layer | Startup, memory management, error handling and clean exit |
| Bytecode or scripts | Identify the interpreter and required modules | Run in a clean environment |
| Graphical client | Separate surface creation, events, time and presentation | Capture two different frames and exit |
| Compiler | Separate the compiler host, code target and native execution | Follow [the toolchain guide](toolchains.md) |

Inspect binary-only software with `file`, `readelf -hW` and `readelf -dW`. Even static Linux binaries may issue Linux syscalls directly. Obtain source, a compatible runtime or a separately implemented compatibility layer.

## 2. Build small programs

Run these commands at the repository root. [kyrocc.py](../tools/kyrocc.py) drives the host compilers, assembles [crt0](../userspace/crt0.asm) and uses the KyroOS [linker script](../userspace/linker.ld). It accepts a mixture of C, C++, Rust, NASM, object files and static archives. Exactly one input must provide `main`.

```sh
python3 tools/kyrocc.py examples/ports/hello.c   -o build/ports/hello-c
python3 tools/kyrocc.py examples/ports/hello.cpp -o build/ports/hello-cpp
python3 tools/kyrocc.py examples/ports/hello.rs  -o build/ports/hello-rs
python3 tools/kyrocc.py examples/ports/hello.asm -o build/ports/hello-asm
readelf -hW build/ports/hello-c
readelf -lW build/ports/hello-c
nm -u build/ports/hello-c
python3 tests/console_smoke.py --ports
```

Expect ELF64, little-endian, x86-64, EXEC. Check for absence of INTERP, DYNAMIC and thread-local storage segments. `nm -u` should normally be empty. The `--ports` test serves a temporary local catalog, installs the four programs in QEMU using KPM and checks their `PORT-…-OK` messages. Nothing is published by this test.

## 3. Inventory the dependencies

Inspect headers, `nm -u libfoo.a`, direct syscall instructions, Linux-specific branches, pkg-config requests and configure scripts. Record each missing operation alongside its caller. Choose an implemented wrapper, a portable dependency, new kernel work or an explicitly disabled feature. Fail the build for missing mandatory features. A stub reporting success may conceal data loss.

Check the [POSIX matrix](../abi/posix_matrix.md). Plan for 16 descriptors, limited signals and incomplete pthreads and file mappings. Handle short reads and writes. Close redundant pipe ends after fork. A successful `execve` replaces its caller. `kyro_spawn` creates a child. Test parsing and pure functions independently on the host.

## 4. Separate host tools and target code

Keep a pinned upstream archive, hash, ordered patches and recorded build command. Compile table generators and other programs executed during a build for Linux. Feed generated data into the target build. Compile every runtime dependency for KyroOS. Check include and library search paths for accidental host dependencies.

A small project with two source files can use `python3 tools/kyrocc.py -I include src/main.c src/parser.c -o build/parser`. A larger project may archive target objects with `ar rcs build/libparser.a build/parser.o` and pass that archive alongside its entry point. Use explicit pointer ownership, fixed-width numbers and buffer lengths across language boundaries.

## 5. Validate in the guest

Cover empty input, quoted arguments, long paths, missing files, denied access and exhausted resources. Repeat with redirection and a pipe. Launch several times and check for descriptor leaks. Use [KPM](kpm.md) to install a standalone program. Built-in C commands can instead live at `userspace/NAME/main.c` and enter the next full build. Output under `build/ports` stays outside the ISO.

| Symptom | Inspect |
|---|---|
| `__stack_chk_fail` | An input object inherited host stack protection |
| `__cxa_*`, `_Unwind_*`, `rust_eh_personality` | C++ exception, panic and runtime dependencies |
| `ENOEXEC` | ELF type, architecture, program segments, interpreter path and shebang |
| `EACCES` | Identity, execute permissions and path |
| Blocking read | Remaining write descriptors, terminal input or missing timeout |
| Page fault at entry | Match RIP to `addr2line -f -e build/ports/hello-c ADDRESS`, check alignment and stack |

## 6. Release

Record license, source revision, patches, tool versions and test results. Publish the exact file separately and add its version manifest to [kpm-stable](https://github.com/kyrosystems/kpm-stable). Bump the version when the file changes. Test `kpm verify`, execution as an ordinary user and removal in a fresh image. Continue with [language recipes](languages.md), [compilers](toolchains.md) and [publishing](registry.md).

## Port a desktop OpenGL client

Build the image once to create the Mesa SDK under `build/ports/mesa/sdk`. The SDK contains target headers, static OSMesa, the KyroOS musl runtime and startup objects. Compile an offscreen client against that header set, allocate a color buffer, create a context with OSMesaCreateContextExt and bind the buffer with OSMesaMakeCurrent. After drawing, call glFinish before checking the pixels. The port guide includes compile and link commands and an independently buildable C example. [Mesa SDK and example](../ports/mesa/README.md)
