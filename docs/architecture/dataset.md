# Teacher-labelled datasets

Stage G builds supervised position datasets on CPU. It uses the native PGN importer and checked replay, and runs Stockfish 17.1 as a separate UCI process. The initial teacher configuration uses one thread, a 32 MiB hash and three candidate lines at fixed depth. The process clears search state for each position. A record keeps the most recent complete exact candidate set consistent with the teacher's reported best move. KCI checks every candidate continuation. Neural training and checkpoint evaluation are stage H deliverables.

## Local commands

```sh
make dataset-fixtures
make dataset-generate STOCKFISH=/path/to/stockfish DATASET_POSITIONS=build/teacher-fixtures.jsonl
make dataset-validate
make test-dataset STOCKFISH=/path/to/stockfish
```

Supply `DATASET_PGN` to import a PGN source. Generated sets are JSON Lines with `fen` and `source_group`; keep positions from the same generated replay in one group. Both sources can be supplied in one command. Set `DATASET_OUT` and `DATASET_VERSION` for a new dataset. The underlying `training/dataset.py generate` accepts repeated `--pgn` and `--positions` options for multiple files. `DATASET_DEPTH` defaults to six, `DATASET_SEED` to 42 and `DATASET_SAMPLE_LIMIT` to zero, which keeps all eligible positions.

Set `DATASET_MAX_NEW_LABELS` to work in bounded resumable chunks. Rerun with the same inputs, engine binaries, pipeline revision and dataset settings to continue from the sibling `.partial` directory. A published dataset is immutable. Choose a different output directory and dataset version for a revised configuration.

## Records and validation

Canonical replay groups identical mainlines, including their starting FEN. Groups receive a deterministic seeded 80/10/10 train, validation or test assignment before labelling. Positions shared by groups in different splits are dropped from all splits. Remaining records are deduplicated by analysis context, including the reversible position history and halfmove clock. The manifest reports the rejected games, overlap, duplicates and positions skipped without a legal move.

Each JSON Lines record contains the canonical position, starting FEN and coordinate history, source group, source file hash and game or generated source identifiers, side to move, phase, outcome when available, legal moves, and the ranked teacher continuations and search metadata. Teacher scores retain root-side centipawns or signed UCI mate distance in moves. Phase uses remaining non-pawn material with weights of four per queen, two per rook and one per bishop or knight, and cut-offs of at least 18 for opening and at least seven for middlegame.

A manifest identifies the inputs, teacher settings, executable and pipeline hashes, seed, dataset version and shard checksums and counts. The three shards have a canonical order and exclude wall-clock fields. Checkpoints are written atomically. Publication follows checksum, split isolation and native replay validation.
