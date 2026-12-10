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

The parser supports quotes, escapes, comments, assignments, `export NAME=value`, `unset`, `$0` through `$9`, `$#`, `$?`, `$$`, `${NAME}`, simple command lists, multi-stage pipelines and redirection. Names containing a slash bypass PATH. The default is `/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin`. Empty components are skipped. Use `./tool` for the current directory.

Limits include 511 bytes per expanded line, 31 words, eight nested sources and 32 exported strings of at most 255 bytes. GNU Bash extensions, arrays and general compound statements are outside this subset.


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

## Command substitution and pipelines

Run these commands at the prompt or from a file. The first three results are `1 2`, `m` and `outer/inner`.

```sh
echo "two words" | cat | grep -F two | wc -lw
sh -c 'echo z; echo a; echo m' | sort | tail -n 2 | head -n 1
x=outer; y=$(x=inner; echo "$(echo $x | cat)"); echo "$x/$y"
sh -c 'shift; echo "$#"; echo "$@"' demo skip "two words" final
```

Pipeline stages run in separate processes. The shell closes unused descriptors as it launches each stage, waits for all stages and returns the status of the last one. Line length and available resources bound pipeline size. Each stage applies explicit redirection after connecting its pipes.

`$(command)` captures standard output in a separate process. It keeps internal newlines and strips all trailing newlines. Nesting is limited to eight levels. When output exceeds the word buffer, the shell drains the pipe and returns status 2. A standalone assignment returns the status of its final command substitution. Expansion results are kept as data without operator reparsing or IFS splitting. Single quotes suppress expansion. The standalone word `"$@"` preserves argument boundaries, including empty arguments. `shift N` removes the first N arguments after `$0` and defaults to one.

`cat`, `wc`, `grep`, `sort`, `head` and `tail` read standard input when no filename or `-` is given. This `grep` implements literal search. `sort` uses byte order and keeps text lines in memory. `tail` retains the last N lines, up to 65536. `wc` accepts `-l`, `-w`, `-c` and their combinations.

### Calling the shell from C

Include `<stdio.h>` and `<stdlib.h>`. Both `system()` and `pclose()` return wait statuses. Use mode `"r"` for reading or `"w"` for writing with `popen()`, then close the stream with `pclose()`. Avoid interpolating untrusted input into command text. The `exec` family accepts separate arguments.

```c
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    FILE *p = popen("echo hello | wc -c", "r");
    if (!p) return 1;
    char *line = NULL;
    size_t size = 0;
    ssize_t n = getline(&line, &size, p);
    int status = pclose(p);
    if (n > 0) fputs(line, stdout);
    free(line);
    return n < 0 || status < 0 || !WIFEXITED(status) || WEXITSTATUS(status);
}
```

Expect `6`, counting the newline after `hello`. Run `posixcheck` for line growth, process statuses, malformed commands and multi-stage transfer tests.
