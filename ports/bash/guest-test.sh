#!/bin/bash
set -euo pipefail
[[ ${BASH_VERSINFO[0]} == 5 && ${BASH_VERSINFO[1]} == 3 && ${BASH_VERSINFO[2]} == 20 ]]
declare -A colors=([leaf]=green [sky]=blue)
numbers=(2 4 8)
sum=0
for n in "${numbers[@]}"; do ((sum += n)); done
[[ $sum == 14 && ${colors[leaf]} == green ]]
match=kyro-42
[[ $match =~ ^kyro-([0-9]+)$ && ${BASH_REMATCH[1]} == 42 ]]
printf '%s\n' 'GNU-BASH-LANGUAGE-OK'
printf '%s\n' 'from disk' > /tmp/gnu-bash-data
read -r value < /tmp/gnu-bash-data
[[ $value == 'from disk' ]]
found=(/bin/ba?h)
[[ ${found[0]} == /bin/bash ]]
export PORT_CHECK=passed
result=$(sh -c 'echo "$PORT_CHECK"')
[[ $result == passed ]]
printf 'input\n' | (read -r word; [[ $word == input ]])
if (exit 9); then exit 10; else [[ $? == 9 ]]; fi
[[ -t 0 && -t 1 ]]
[[ $(/bin/cat <(printf 'fd-input')) == fd-input ]]
exec {sink}> >(/bin/cat > /tmp/gnu-fd-output)
child=$!
printf 'fd-output' >&"$sink"
exec {sink}>&-
wait "$child"
[[ $(</tmp/gnu-fd-output) == fd-output ]]
printf '%s\n' 'GNU-BASH-PROCSUB-OK'
/bin/bashnetecho &
server=$!
for ((i=0;i<8;i++)); do
    [[ -e /tmp/bash-net-ready ]] && break
    sleep 1
done
[[ -e /tmp/bash-net-ready ]]
exec {net}<>/dev/tcp/localhost/bash-test-echo
printf 'tcp-loopback\n' >&"$net"
IFS= read -r -u "$net" reply
[[ $reply == tcp-loopback ]]
exec {net}>&-
for address in 127.0.0.1/42512 ::1/42513; do
    exec {net}<>"/dev/udp/$address"
    printf 'U' >&"$net"
    IFS= read -r -N 1 -u "$net" reply
    [[ $reply == U ]]
    exec {net}>&-
done
wait "$server"
if (exec 3<>/dev/tcp/127.0.0.1/42512) 2>/dev/null; then exit 1; fi
printf '%s\n' 'GNU-BASH-NET-OK'
/bin/jobcheck || { echo "native job test failed: $?"; exit 1; }
trap 'seen=ok' USR1
seen=no
parent=$$
( kill -USR1 "$parent" ) &
wait "$!" || :
[[ $seen == ok ]]
trap - USR1
printf '%s\n' 'GNU-BASH-TRAP-OK'
cd /etc
for suite in casemod posixpat; do
    /bin/bash "./$suite.tests" > /tmp/gnu-output
    IFS= read -r -d '' got < /tmp/gnu-output || :
    IFS= read -r -d '' expected < "./$suite.right" || :
    [[ $got == "$expected" ]] || { echo "failed upstream $suite"; exit 1; }
done
/bin/bash /etc/shellcheck.sh demo
/bin/bash /etc/flowcheck.sh
printf '%s\n' 'GNU-BASH-GUEST-OK'
