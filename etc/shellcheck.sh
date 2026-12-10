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
