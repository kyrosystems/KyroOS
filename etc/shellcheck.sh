#!/usr/bin/env bash
label='Kyro OS'
false || echo "SCRIPT: $label / $1 / $#"
true && echo 'SCRIPT: literal $1'
for item in skip "loop ok"; do
    if [ "$item" = skip ]; then
        test -f /etc/shellcheck.sh || exit 3
    else
        if [ "$#" -eq 1 ]; then
            echo "SCRIPT: $item"
        fi
    fi
done

# Keep the short installed-package example unchanged for local and disk.
if [ "$1" = demo ]; then
    script_name=$0
    check_pair() {
        test "$#" -eq 2 && test "$1" = "two words" && test "$2" = ""
    }
    inner ()
    {
        shift || return 10
        check_pair "$@" || return 11
        test "$0" = "$script_name" || return 12
        for word in first second; do
            if [ "$word" = second ]; then
                return 37; exit 13
            fi
        done
        return 14
    }
    outer() {
        inner "$@"
        result=$?
        test "$#" -eq 3 && test "$1" = skip || return 15
        return "$result"
    }
    outer skip "two words" ""
    test "$?" -eq 37 || exit 16
    test "$#" -eq 1 && test "$1" = demo || exit 17
    use_status() { false; return; exit 18; }
    use_status
    test "$?" -eq 1 || exit 19
    say() { echo '}'; }
    say() { echo "$1"; } # replace an earlier definition
    value=$(say 'quoted }' | cat)
    test "$value" = "quoted }" || exit 20
    # Kyro sh limits function depth to eight calls.
    sh -c 'recurse() { shift || return 42; recurse "$@"; }; recurse a b c d e f g h i' > /dev/null
    test "$?" -eq 2 || exit 21
    invalid_status() { return nope; }
    invalid_status > /dev/null
    test "$?" -eq 2 || exit 22
    sh -c 'return 7' > /dev/null
    test "$?" -eq 2 || exit 23
    sh -c 'broken() { echo incomplete;' > /dev/null
    test "$?" -eq 2 || exit 24
    sh -c 'inline() { return 46; }; inline'
    test "$?" -eq 46 || exit 25
    sh -c '1bad() { return 0; }' > /dev/null
    test "$?" -eq 2 || exit 26
    sh -c 'empty() { }' > /dev/null
    test "$?" -eq 2 || exit 27
    echo "SCRIPT: functions ok"
fi
