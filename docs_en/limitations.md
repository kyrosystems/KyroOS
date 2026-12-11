# Current limits

| Area | Tested or available | Still needed |
|---|---|---|
| Boot | QEMU x86-64, Limine, [KyroFS v3 on IDE](installer.md) | Power-loss tests, AHCI, VirtIO Block and hardware |
| Processes | Selected [POSIX interfaces](../abi/posix_matrix.md) | Pseudo-terminals, real-time signals, siginfo handlers, shared mappings, pthreads, complete libc |
| Scripts | [GNU Bash, Readline, job control, traps, process substitutions and TCP/UDP redirections](shell.md) | Interval timer traps and the remaining upstream tests |
| Graphics | [Mesa OSMesa/softpipe, host Vulkan, native VirtIO GPU 3D and ATI console acceleration](graphics.md) | Modern native 3D drivers, Vulkan ICD and API conformance |
| Networking | [IPv4, routed IPv6, RA and SLAAC](networking.md), [X.509 verification](tls_https_status.md) | TCP over IPv6, DHCPv6, path MTU discovery, packet loss handling and automatic trust updates |
| Packages | [Dependencies and atomic catalog replacement](kpm.md) | Signatures, version constraints and installation crash recovery |
| Modules | [ABI v1 and busy unload checks](lkm.md) | Signing, automatic IRQ, DMA and open device tracking |

Run [the checks](testing.md) after changing any of these paths. A smaller ISO measures the artifact size only. Compare boot time, CPU use and memory independently.
