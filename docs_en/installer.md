# Disk installer

**The installer can erase the selected disk.** Disconnect real storage. For everyday development use the [live image](build.md). The [installer source](../userspace/installer/main.c) checks for at least 48 MiB and prepares separate boot and system partitions. Treat partitioning, formatting and copying as destructive.

Disk installation is outside the automated console checks. Validate it only in a disposable VM with one empty disk. Inspect the proposed target before confirming. Test a cold boot with the ISO detached and check whether each required file and setting survived. The live KPM database is volatile.
