#!/bin/sh
set -eu
export LC_ALL=C

kci=$1
stockfish=${2:-}
while IFS='|' read -r name fen counts; do
    depth=0
    for expected in $counts; do
        depth=$((depth + 1))
        actual=$("$kci" perft "$fen" "$depth")
        if [ "$actual" != "$expected" ]; then
            printf '%s depth %s expected %s, got %s\n' "$name" "$depth" "$expected" "$actual" >&2
            exit 1
        fi
        if [ -n "$stockfish" ]; then
            reference=$(printf '%s\n' "position fen $fen" "go perft $depth" quit | "$stockfish")
            printf '%s\n' "$reference" | grep -qFx "Nodes searched: $actual"
        fi
        printf 'PASS %s depth %s = %s\n' "$name" "$depth" "$actual"
    done
done < engine/tests/perft.txt

[ "$("$kci" perft '4k3/8/8/8/8/8/8/4K3 w - - 0 1' 0)" -eq 1 ]
if "$kci" perft '4k3/8/8/8/8/8/8/4K3 w - - 0 1' 7; then
    printf '%s\n' 'Out-of-range depth unexpectedly accepted' >&2
    exit 1
fi
