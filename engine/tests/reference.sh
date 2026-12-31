#!/bin/sh
set -eu
export LC_ALL=C

if [ "$#" -ne 1 ]; then
    printf '%s\n' 'Usage: sh engine/tests/reference.sh <stockfish-17.1>' >&2
    exit 2
fi

stockfish=$1
kci=./build/kci
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

compare_moves() {
    name=$1
    fen=$2
    expected=$3

    printf '%s\n' uci "position fen $fen" 'go perft 1' quit |
        "$stockfish" > "$scratch/stockfish"
    "$kci" moves "$fen" > "$scratch/kci"

    grep -Fx 'id name Stockfish 17.1' "$scratch/stockfish"
    sed -nE 's/^([a-h][1-8][a-h][1-8][qrbn]?): 1$/\1/p' "$scratch/stockfish" |
        sort > "$scratch/expected"
    tail -n +2 "$scratch/kci" > "$scratch/actual"
    [ "$(wc -l < "$scratch/expected")" -eq "$expected" ]
    diff -u "$scratch/expected" "$scratch/actual"
    printf 'PASS %s (%s exact legal moves)\n' "$name" "$expected"
    printf 'FEN %s\n' "$fen"
    cat "$scratch/actual"
}

compare_moves 'Starting position' \
    'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1' 20
compare_moves Kiwipete \
    'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1' 48
