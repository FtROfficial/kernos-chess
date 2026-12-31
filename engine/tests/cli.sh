#!/bin/sh
set -eu
export LC_ALL=C

kci=$1
start='rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
result=$("$kci" moves "$start")
[ "$(printf '%s\n' "$result" | head -n 1)" = "$start" ]
printf '%s\n' "$result" | tail -n +2 | sort -cu
[ "$(printf '%s\n' "$result" | tail -n +2 | wc -l)" -eq 20 ]
printf '%s\n' 'PASS CLI canonical starting FEN and 20 legal moves'

set +e
error=$("$kci" moves invalid 2>&1)
status=$?
set -e
[ "$status" -eq 1 ]
printf '%s\n' "$error" | grep -qF 'Invalid FEN (placement):'
printf '%s\n' 'PASS CLI malformed FEN error (exit 1)'
