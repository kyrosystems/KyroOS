# Shell and scripts

`/bin/bash` is a compatibility entry for the KyroOS shell. The examples below exercise its supported syntax.

```sh
bash /etc/shellcheck.sh demo
export PROJECT="Kyro OS"
sh -c 'echo "$PROJECT"'
PATH=/usr/local/bin:/usr/bin:/bin
false || echo "status $?"
true && echo ok
```

Run files via `sh file arg`, `bash file arg`, or an executable with `#!/bin/sh`, `#!/bin/bash` or `#!/usr/bin/env bash`. `source file` runs inside the existing shell. It streams files and accepts CRLF and a final line without a newline. Use `chmod` to make a directly launched script executable.

The parser supports quotes, escapes, comments, assignments, `export NAME=value`, `unset`, `$0` through `$9`, `$#`, `$?`, `$$`, `${NAME}`, simple command lists, two-command pipelines and redirection. Names containing a slash bypass PATH. The default is `/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin`. Empty components are skipped. Use `./tool` for the current directory.

Limits include 511 bytes per expanded line, 31 words, eight nested sources and 32 exported strings of at most 255 bytes. GNU Bash extensions, arrays, command substitution and general compound statements are outside this subset.


## Conditional commands in files

Use `if condition; then` or `for name in words; do` on one line. Put each `else`, `fi` and `done` on a line of its own. Up to eight blocks may nest. A loop rereads its body from a seekable script. `test` and `[ ... ]` accept negation, string equality and length, signed integer comparisons and file predicates (`-e -f -d -s -r -w -x`). Exit status 0 means true, 1 false, 2 invalid syntax. The following prints `loop ok` when the sample file exists. Compound parsing applies to files. Interactive lines and `-c` use the simple command parser.

```sh
for item in skip "loop ok"; do
    if [ "$item" = skip ]; then
        test -f /etc/shellcheck.sh || exit 3
    else
        echo "$item"
    fi
done
```

## Repetition and branches

Run `bash /etc/flowcheck.sh` and expect `FLOW-CHECK-OK`. The [fixture](../etc/flowcheck.sh) runs `while` as long as a command succeeds and `until` while it fails. An `elif` condition runs only if previous branches did not match. `export state` passes the current value to a child shell. Update the loop condition inside the body to avoid infinite repetition. Put terminators on separate lines.

```sh
state=first
while [ "$state" != done ]; do
    if [ "$state" = first ]; then
        state=second
    elif [ "$state" = second ]; then
        state=done
    fi
done
export state
sh -c 'echo "$state"'
```
