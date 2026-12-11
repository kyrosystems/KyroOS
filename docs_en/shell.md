# Shell and scripts

The live image provides GNU Bash 5.3.20 at `/bin/bash` and the KyroOS login shell at `/bin/sh`. Use a Bash shebang for arrays, regular expressions, arithmetic loops, extended pattern matching or other Bash-specific syntax.

```bash
bash --version
bash -c 'declare -A city=([kyiv]=UA); printf "%s\n" "${city[kyiv]}"'
bash /etc/flowcheck.sh
```

Bash runs static x86-64 code with its own musl runtime. The guest regression suite checks indexed and associative arrays, Bash regex captures, extended pattern matching, pipelines, external commands, exit status, globbing and file redirection. The [GNU regression runner](../tests/test_bash_upstream.py) compares the complete output of upstream scripts with the corresponding reference for patch level 20. Bash supports both `<(command)` and `>(command)` via /dev/fd. Type `bash` to open an interactive GNU Readline prompt. The [build and test recipe](../ports/bash/README.md) lists the supported configuration.

## Controlling jobs

Run `bash` at the login prompt and start a command. Press Ctrl-Z to stop its foreground process group. Use `jobs` to see the job number and status, `bg %1` to continue job 1 in the background and `fg %1` to return it to the terminal. Ctrl-C interrupts the foreground group. To observe an asynchronous signal from another process, run this Bash script.

```bash
trap 'echo USR1' USR1
parent=$$
( kill -USR1 "$parent" ) &
wait "$!" || :
```

## Bash network redirections

With a line-oriented TCP echo service listening on port 7000 in the guest, run the following in Bash.

```bash
exec {fd}<>/dev/tcp/localhost/7000
printf 'ping\n' >&"$fd"
IFS= read -r -u "$fd" reply
printf '%s\n' "$reply"
exec {fd}>&-
```

Use `/dev/udp/HOST/PORT` for UDP. Bash accepts IPv4 addresses for both protocols and IPv6 addresses such as `/dev/udp/::1/7000` for UDP. You can also use host aliases from `/etc/hosts`, DNS names with IPv4 A records and service names from `/etc/services`. UDP delivers datagrams, so a short socket read can discard the rest of a datagram. Opening a UDP descriptor does not confirm that a peer is listening. A TCP redirection opens a plaintext stream. For HTTPS use a client that performs TLS verification.

## KyroOS sh

The login shell implements the following scripting subset.

```sh
sh /etc/shellcheck.sh demo
export PROJECT="Kyro OS"
sh -c 'echo "$PROJECT"'
PATH=/usr/local/bin:/usr/bin:/bin
false || echo "status $?"
true && echo ok
```

Run files via `sh file arg`, `bash file arg`, or an executable with `#!/bin/sh`, `#!/bin/bash` or `#!/usr/bin/env bash`. `source file` runs inside the existing shell. It streams files and accepts CRLF and a final line without a newline. Use `chmod` to make a directly launched script executable.

The parser supports quotes, escapes, comments, assignments, `export NAME=value`, `unset`, `$0` through `$9`, `$#`, `$?`, `$$`, `${NAME}`, simple command lists, multi-stage pipelines and redirection. Names containing a slash bypass PATH. The default is `/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin`. Empty components are skipped. Use `./tool` for the current directory.

Limits include 511 bytes per expanded line, 31 words, eight nested sources and 32 exported strings of at most 255 bytes. Use `/bin/bash` for arrays and the full Bash grammar.


## Conditional commands in files

Use `if condition; then` or `for name in words; do` on one line. Put each `else`, `fi` and `done` on a line of its own. Up to eight blocks may nest. A loop rereads its body from a seekable script. `test` and `[ ... ]` accept negation, string equality and length, signed integer comparisons and file predicates (`-e -f -d -s -r -w -x`). Exit status 0 means true, 1 false, 2 invalid syntax. The following prints `loop ok` when the sample file exists. Compound parsing applies to files. Interactive lines use the simple command parser. At the prompt, load a file with `source` to make its functions available.

```sh
for item in skip "loop ok"; do
    if [ "$item" = skip ]; then
        test -f /etc/shellcheck.sh || exit 3
    else
        echo "$item"
    fi
done
```

## Functions and return codes

Save the following script as `/tmp/args.sh`. Run `bash /tmp/args.sh demo`. The four output lines are `[two words]`, `[]`, `status=0 caller=demo` and `empty=7`.

```sh
show_args() {
    test "$#" -gt 0 || return 7
    shift
    for word in "$@"; do
        echo "[$word]"
    done
    return 0
}
show_args skip "two words" ""
echo "status=$? caller=$1"
show_args
echo "empty=$?"
```

Define the function before calling it. The opening brace can go on the header line or the next line. End a one-line body with a semicolon before the closing brace. A `-c` command can begin with a definition, for example `sh -c 'hello() { echo "$1"; }; hello world'`. In a file, keep loop and branch headers and terminators on the separate lines shown above.

- A call keeps the script’s `$0` and supplies a fresh `$#`, `$1` through `$9` and `"$@"`. After the call, the shell restores the caller’s arguments even when `shift` ran in a nested function. Assignments and `cd` affect the calling shell. Pipelines and command substitutions run in child processes.
- `return N` ends the current function or sourced file immediately and uses the low eight bits of the signed integer. Bare `return` uses the previous command’s status. Falling through returns the last command’s status. At the top level, `return` reports an error and yields status 2. Use `exit` to terminate the entire shell.
- To reuse definitions, put only the definitions in a file and run `source /path/to/file` or `. /path/to/file`. A later definition replaces the previous one. An invocation already running finishes its original body.
- The shell allows 24 names, each up to 39 ASCII letters, digits or underscores, with no initial digit. It stores up to 8191 bytes per body including line endings after comment removal. Eight simultaneous calls are allowed. The next call fails with status 2. Nested definitions and the Bash `function name` syntax are unsupported.

Use `local name` or `local name=value` inside a function. Each call has its own bindings. Called functions and sourced files can read and change those bindings. Declare the name again inside a nested function to give that call its own copy. A fresh declaration without a value expands to an empty string. If the caller exported the name, assigning to its local binding passes the new value to child processes. On return, the caller sees its original value and export attribute. The shell can hold 48 bindings across globals and active calls.

```sh
profile=release
build() {
    local profile="debug mode" output
    output="/tmp/$profile"
    echo "$output"
}
build
echo "$profile"
```

This prints `/tmp/debug mode`, then `release`. Run `bash /etc/flowcheck.sh` to check nested declarations, export inheritance, `unset`, invalid names and restoration after an early return.

Run `bash /etc/shellcheck.sh demo` and look for `SCRIPT: functions ok`. The fixture checks nested calls, quoted empty arguments, return from a loop, recursion limits, malformed definitions and out-of-scope returns.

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
