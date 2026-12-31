# Kernos Chess

Kernos Chess is the first product of O: MD. Its engine, Kernos Chess Intelligence (KCI), is being developed for live play and review of imported chess games. The native engine supports board state, FEN, legal moves, draw detection and perft. It also supports bounded search, UCI and structured analysis. Go backend development and individual and batch PGN review are later milestones.

## Build and run locally

Use a C++20 compiler, GNU Make and `ar`. Protocol tests use Python 3 and its standard library. Use `clang-format` 23.1.7 for the formatting configuration in this repository.

```sh
make help
make
make test
make format-check
./build/kci moves 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
```

The `moves` command prints the canonical FEN followed by sorted legal moves in coordinate notation, one per line. For example, `a2a4` advances a pawn and `a7a8q` promotes a pawn to a queen. The build produces `build/libkci.a` and `build/kci`. Tests run directly on the local machine.

Use `make clean` before changing the compiler or build flags. To reproduce the independent move comparison, build KCI and run the reference target with an official local [Stockfish 17.1 executable](https://github.com/official-stockfish/Stockfish/releases/tag/sf_17.1).

```sh
make test-reference STOCKFISH=/path/to/stockfish
```

Run `./build/kci` to start UCI or `make test-uci` to exercise the protocol locally. Run `./build/kci perft '<FEN>' 3` to count legal move sequences across three plies.

For structured analysis, pass a FEN and optional search limits. Put any replay moves last.

```sh
./build/kci analyse --fen '7k/8/5KQ1/8/8/8/8/8 w - - 0 1' --depth 3
make test-analysis
make bench-analysis > analysis-samples.csv
```

The analysis command emits a single JSON result for local callers, including the future Go service. Run `make help` for the target list. Add future training commands and pipeline stages as documented targets in this root Makefile so contributors can run them the same way.

See the [engine architecture](docs/architecture/engine.md), [development requirements](DEV-REQUIREMENTS.md) and the change summaries for [0.0.1-A](docs/changes/0.0.1-A.md), [0.0.1-B](docs/changes/0.0.1-B.md), [0.0.1-C](docs/changes/0.0.1-C.md) and [0.0.1-D](docs/changes/0.0.1-D.md).
