#!/bin/bash
state=first
while [ "$state" != done ]; do
    if [ "$state" = first ]; then
        state=second
    elif [ "$state" = second ]; then
        state=done
    else
        exit 1
    fi
done
until [ "$state" = exported ]; do
    state=exported
done
export state
inspect_local() {
    test "$state" = "outer value" || return 1
    state=updated
}
shadow_local() {
    local state=inner scratch="two words"
    local scratch
    test "$scratch" = "two words" || return 1
    sh -c 'test "$state" = inner && test -z "$scratch"' || return 2
    unset state
    test -z "$state" || return 3
    return 17
}
local_scope() {
    local state="outer value" scratch
    test -z "$scratch" || return 1
    inspect_local || return 2
    test "$state" = updated || return 3
    shadow_local
    test "$?" -eq 17 && test "$state" = updated || return 4
    local 9invalid > /dev/null && return 5
    exported_child=$(sh -c 'echo "$state"')
    test "$exported_child" = updated
}
scratch=caller
local_scope || exit 2
test "$scratch" = caller && test "$state" = exported || exit 3
local illegal > /dev/null && exit 4
sh -c 'test "$state" = exported && echo FLOW-CHECK-OK'
