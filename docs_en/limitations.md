# Current limits

| Area | Tested or available | Still needed |
|---|---|---|
| Boot | QEMU x86-64, Limine, [KyroFS v3 on IDE](installer.md) | Power-loss tests, AHCI, VirtIO Block and hardware |
| Processes | Selected [POSIX interfaces](../abi/posix_matrix.md) | Signal delivery, job control, shared mappings, pthreads, complete libc |
| Scripts | [GNU Bash, Readline, arrays and process substitutions](shell.md) | Job control, asynchronous traps, network redirections and the remaining upstream tests |
| Graphics | [Software output and host Vulkan](graphics.md) | Gallium, native GPU drivers and API conformance |
| Networking | [IPv4 and IPv6 link-local](networking.md), [X.509 verification](tls_https_status.md) | Routed IPv6, TCP over IPv6, packet loss handling and automatic trust updates |
| Packages | [Dependencies and atomic catalog replacement](kpm.md) | Signatures, version constraints and installation crash recovery |
| Modules | [ABI v1 and busy unload checks](lkm.md) | Signing, automatic IRQ, DMA and open device tracking |

Run [the checks](testing.md) after changing any of these paths. A smaller ISO measures the artifact size only. Compare boot time, CPU use and memory independently.
