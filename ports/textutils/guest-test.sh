set -eu
set -o pipefail
export LC_ALL=C

test "$(printf 'abcxyz' | tr 'a-z' 'A-Z')" = ABCXYZ
test "$(printf 'a b c' | tr ' ' ',')" = a,b,c
test "$(printf 'AA12ZZ' | tr -d '[:digit:]' | tr -s 'A-Z')" = AZ

test "$(printf 'discard\nkeep\n' | sed 1d)" = keep
test "$(printf '/bin/bash: message\n' | sed 's|^.*/||')" = 'bash: message'
test "$(printf '000 \tname \t\nignored\n' |
    sed -n '1 { s/^0*[[:blank:]]*//; s/[[:blank:]]*$//; p; }')" = name

named() { printf '\000\001\002\011\012\177' | od "$@" | awk 'NR==1 {print $2,$3,$4,$5,$6,$7}'; }
test "$(named -a)" = 'nul soh stx ht nl del'
test "$(named -t a)" = 'nul soh stx ht nl del'
test "$(printf 'red 3\nblue 5\nred 4\n' | awk '$1=="red" {n+=$2} END {print n}')" = 7
echo TEXTUTILS-GUEST-OK
