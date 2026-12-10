# Pipes and descriptor readiness

Use `pipe(fds)` before `fork()`. The read end is `fds[0]`. The write end is `fds[1]`. Close every unused copy in both processes, including duplicates after `dup2`. An extra writer keeps a reader waiting for EOF. Wait for the child after draining its output. The [shell](../userspace/sh/main.c) supports a pipeline of two commands.

Use `poll` for up to 16 descriptors. Timeout zero probes immediately. Regular files, pipes and sockets have different readiness tests. Device readiness is simplified. Check `revents` and handle short transfers and EOF. See [tests](../userspace/posixcheck/main.c).
