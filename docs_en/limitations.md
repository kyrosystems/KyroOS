# Current limits

| Area | Tested or available | Still needed |
|---|---|---|
| Boot | QEMU x86-64, Limine, text login | Hardware validation and repeatable disk installation |
| Processes | Selected [POSIX interfaces](../abi/posix_matrix.md) | Signal delivery, job control, shared mappings, pthreads, complete libc |
| Scripts | [Native script subset](shell.md) | GNU Bash, substitutions, arrays and general shell grammar |
| Graphics | [Software gears](graphics.md) | Upstream Mesa, accelerated drivers and API conformance testing |
| Networking | [IPv4 tests](networking.md) | IPv6, loss recovery, trusted certificates and outside-network testing |
| Packages | [Manifest and one payload](kpm.md) | Dependencies, signed releases, persistent state and concurrent operations |
| Modules | [Native examples](lkm.md) | Stable driver ABI, robust removal and trust policy |

Run [the checks](testing.md) after changing any of these paths. A smaller ISO measures the artifact size only. Compare boot time, CPU use and memory independently.
