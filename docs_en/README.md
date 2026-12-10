# KyroOS Carbon handbook

[Русский](../docs_ru/README.md) · [Project](../README.md) · [ABI reference](../abi/syscalls.md) · [POSIX matrix](../abi/posix_matrix.md)

Build the ISO with `make all`, start it with `make run` and log in as `user` with an empty password. Run `posixcheck`, then `gears`. Press Q or Esc to return. Use `root` to manage packages and modules. Live changes disappear on reboot.

## Getting started

- [First session from build to commands](first_session.md)
- [KyroOS: Technical Specification](overview.md)
- [Build a live image](build.md)
- [Development builds](build_and_run_dev.md)
- [Reproduce the checks](testing.md)
- [Disk installer](installer.md)

## Using the system

- [Publishing and installing from kpm-stable](registry.md)
- [Shell and scripts](shell.md)
- [KPM manifest repository](kpm.md)
- [Live filesystem](filesystem.md)
- [IPv4 in QEMU](networking.md)
- [HTTPS trust boundary](tls_https_status.md)
- [Graphics and gears](graphics.md)
- [POSIX Commands in KyroOS](posix_commands.md)

## Programs and drivers

- [Language examples](languages.md)
- [Porting compilers, Git and JDKs](toolchains.md)
- [Add a command](writing_applications.md)
- [Porting Applications to KyroOS](porting_applications.md)
- [Userspace and process startup](userspace.md)
- [Calling the kernel](syscalls.md)
- [Pipes and descriptor readiness](ipc.md)
- [Driver Model](drivers.md)
- [Build and load a native module](lkm.md)
- [Writing a graphical program](graphics_applications.md)
- [Debugging software rendering](graphics_guide.md)

## Kernel internals

- [System Boot](boot.md)
- [Kernel](kernel.md)
- [Memory Management](memory.md)
- [Interrupts and Exceptions](interrupts.md)

## Diagnostics and roadmap

- [Troubleshooting by symptom](troubleshooting.md)
- [Development backlog in Russian](../TODO.md)
- [Debugging and Logging](debug.md)
- [Kernel Panic](kernel_panics.md)
- [Security boundaries](security.md)
- [Current limits](limitations.md)
- [Development backlog](future_plans.md)
