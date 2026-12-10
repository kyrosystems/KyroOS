# Current limits

| Area | Tested or available | Still needed |
|---|---|---|
| Boot | QEMU x86-64, Limine, [KyroFS v3 on IDE](installer.md) | Power-loss tests, AHCI, VirtIO Block and hardware |
| Processes | Selected [POSIX interfaces](../abi/posix_matrix.md) | Signal delivery, job control, shared mappings, pthreads, complete libc |
| Scripts | [Nested substitutions, pipelines and arguments](shell.md) | GNU Bash, functions, arrays and general grammar |
| Graphics | [Software output and host Vulkan](graphics.md) | Gallium, native GPU drivers and API conformance |
| Networking | [IPv4 and local IPv6 UDP](networking.md) | External IPv6, TCP loss handling and trusted certificates |
| Packages | [Dependencies and error rollback](kpm.md) | Signatures, version constraints and crash recovery |
| Modules | [ABI v1 and busy unload checks](lkm.md) | Signing, automatic IRQ, DMA and open device tracking |

Run [the checks](testing.md) after changing any of these paths. A smaller ISO measures the artifact size only. Compare boot time, CPU use and memory independently.
