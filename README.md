# Kernos Chess

Kernos Chess is the first product of O: MD. Its engine, Kernos Chess Intelligence (KCI), is being developed for live play and review of imported chess games. Stage 0.0.1-A provides the native board, FEN and legal move foundation. The release specification also calls for a Go backend, engine search, and individual and batch PGN review in later milestones.

## Build and run locally

Use a C++20 compiler, GNU Make and `ar`. Use `clang-format` 23.1.7 for the formatting configuration in this repository.

```sh
make
make test
make format-check
./build/kci moves 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
```

The executable prints the canonical FEN followed by sorted legal moves in coordinate notation, one per line. For example, `a2a4` advances a pawn and `a7a8q` promotes a pawn to a queen. The build produces `build/libkci.a` and `build/kci`. Tests run directly on the local machine.

Use `make clean` before changing the compiler or build flags. To reproduce the independent move comparison, build KCI and run the reference script with an official local [Stockfish 17.1 executable](https://github.com/official-stockfish/Stockfish/releases/tag/sf_17.1).

```sh
sh engine/tests/reference.sh /path/to/stockfish
```

See the [engine architecture](docs/architecture/engine.md), [development requirements](DEV-REQUIREMENTS.md) and [0.0.1-A change summary](docs/changes/0.0.1-A.md).
