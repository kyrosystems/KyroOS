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
sh -c 'test "$state" = exported && echo FLOW-CHECK-OK'
