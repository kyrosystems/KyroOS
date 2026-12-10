# Calling the kernel

Read [the generated table](../abi/syscalls.md) for all 93 native calls and [the coverage matrix](../abi/posix_matrix.md) for restrictions. The native ABI uses `int 0x80`. RAX carries the number and result. Arguments use RDI, RSI, RDX, R10, R8 and R9 in order. Prefer the [libc wrappers](../userspace/lib/libc/kyroolib.h). Check the individual return contract before interpreting errors.

Keep frozen numbers stable. Add new entries to [syscalls.def](../abi/syscalls.def), implement validation and dispatch in [syscall.c](../src/kernel/syscall.c), then add a wrapper and a guest regression. Validate addresses and lengths before dereferencing userspace pointers, including nested buffers and arrays. Regenerate and verify with the following commands.

```sh
python3 tools/gen_abi.py
python3 tests/test_abi.py
```
