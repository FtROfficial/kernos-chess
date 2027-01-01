# Hybrid position evaluation

KCI 0.0.1 supports a conventional evaluator, a learned value correction, and that correction with learned move ordering. The conventional evaluator remains the default. The native search controls legality, search limits, mate and draw results. The policy breaks ties among legal quiet moves after table and tactical priorities.

## Training and export

`make train-env` installs the pinned CPU packages in `MODEL_VENV`. Run the following workflow with the native compiler toolchain, Python 3.14 and a local Stockfish 17.1 executable.

```sh
make model-corpus STOCKFISH=/path/to/stockfish
make model-train
make model-export
make test-model
```

The corpus defaults to seed 42, 256 games of up to 64 plies, 512 generated endgame positions, and at most 4,096 selected positions. The first six plies explore legal moves. A quarter of subsequent selections also explore, and the other moves use conventional KCI with a 128-node cap. Stage G retains game groups and removes positions shared across splits. Sampling balances phases within each split and targets an 80/10/10 split. Four single-threaded Stockfish sessions label at depth ten by default. To continue a partial corpus after rebuilding the engine, retain the original label executable and pass its path with `MODEL_DATA_ENGINE`.

The feature vector uses `a1` as square zero, with the active colour's pawn, knight, bishop, rook, queen and king planes first. Positions with Black to move reflect ranks. Four castling features follow for kingside and queenside, active colour first. Eight further entries identify a legal en passant capture by file. The final entry is the halfmove clock divided by 100 and capped at one. Native inference accumulates active rows directly.

A shared 64-unit ReLU layer feeds a scalar value and 133 action logits. The bounded value corrects the existing centipawn estimate by at most 1,000 centipawns. Policy scores sum source, destination and promotion logits for a move. Native search requests logits only for legal quiet moves it will rank. The training loss combines Huber error on centipawn residuals with teacher-candidate cross-entropy at weight 0.25. Centipawn candidates use score-derived soft targets. When mate labels are present, rank supplies the target ordering. A sole candidate supplies no ranking loss.

Training saves weights, optimiser, RNG state and per-epoch metrics in an atomic checkpoint. Supply `MODEL_STOP_AFTER` to pause after a number of further epochs. Resume with the same inputs and training settings. The checkpoint binds the exact dataset and trainer. Export chooses the lowest validation loss, reports held-out metrics by game phase and writes a normalised little-endian float32 artefact and version manifest under `MODEL_EXPORT`. File format `KCIHM001` uses fixed dimensions and checks file length, format, checksum and finite parameter bounds. The digest identifies the model weights.

## Runtime selection

- CLI analysis accepts `--model PATH` and optional `--value-only` before any `--moves` list. `kci evaluate` accepts the same position and model options and returns the static diagnostic in centipawns with active features and move logits.
- UCI exposes `EvalFile` and `UsePolicy`. `setoption name EvalFile value <empty>` restores conventional evaluation. A rejected selection leaves the active evaluator in place. Searches take an immutable snapshot after the previous worker stops.
- The Go service accepts `-model PATH` and `-value-only`, or `BACKEND_MODEL=PATH` and `BACKEND_VALUE_ONLY=1` through `make run-backend`. Restart the service with a new immutable model file to switch. Schema 1 preserves the existing score fields and reports the evaluator mode and model version. Cache keys include mode and the model file identity.

## Controlled comparisons

```sh
make bench-hybrid STOCKFISH=/path/to/stockfish
make bench-hybrid-match
make bench-hybrid-review
make test-hybrid-backend MODEL_ALTERNATE=/path/to/another/export/model.kci
```

The positional and match commands share a frozen suite under `HYBRID_OUT`. It identifies the native binaries, checkpoint and held-out dataset. The positional suite contains 12 quiet, 12 tactical and 12 endgame positions. It replays each engine continuation and compares choices with Stockfish at depth 12. A move outside the teacher's three ranked lines gets a fresh root search restricted to that move. Centipawn losses and changes in forced mate are reported separately. The search budgets are 6,000 nodes and 50 milliseconds.

The match runs each of 24 held-out openings twice with the colours swapped. Each side gets 50 milliseconds per move. Games reaching 160 plies are adjudicated as draws and counted separately. Two games can run concurrently by default. The runner validates and saves each PGN and can resume a partially completed fixture set with the same `MATCH_JOBS` setting.

The loopback benchmark restarts the Go service against the same SQLite file in all three evaluator modes. Each mode runs cold and warm reviews of the same mixed-validity input. Its rows contain the active engine identifiers, review durations, throughput, cache hit rates and live-request timings. Changing `MODEL_FILE` or the benchmark build requires a new `HYBRID_OUT` to preserve the frozen comparison.
