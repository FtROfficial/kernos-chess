# KCI engine architecture

## Board and move interfaces

The C++20 static library exposes its headers in `engine/include/kci/`. Include `kci/fen.hpp`, `kci/movegen.hpp` and `kci/rules.hpp` as needed and link against `build/libkci.a`. The library uses the C++ standard library. It runs independently of the Go backend and any user interface.

| Interface | Contract |
| --- | --- |
| `Position` | Read-only access to piece placement, side to move, castling rights, en passant target, halfmove clock and fullmove number. Positions are created by FEN parsing and legal move application. |
| `Square` and `Move` | Squares are indices from 0 (`a1`) to 63 (`h8`). A move carries source, destination and an optional promotion represented by `PieceType`. |
| `piece_at(square)`, `square_name(square)` | Out-of-range indices yield an empty piece or an empty string respectively. |
| `parse_fen(text)`, `serialise_fen(position)` | Read the six fields into a position or return a field and message. Write the canonical six-field text. |
| `legal_moves(position)`, `is_in_check(position, colour)` | Generate moves for the active colour and query attacks on either king. Move order in the library is unspecified. |
| `apply_move(position, move)` | Return a new position on success. Return an empty optional for an illegal move or a move that would overflow a 64-bit counter. The original position remains available for replay and search. |

FEN validation covers field syntax and local consistency. This includes one king of each colour, pawn ranks, king safety for the side that just moved, pieces required by castling rights and evidence of the double advance described by an en passant target. Full reconstruction of game history is outside this snapshot interface. The parser accepts space or tab separation and normalises castling field order. Following a double advance, serialisation keeps the target square even if the opponent has no legal en passant capture. [FEN specification §16.1](https://www.saremba.de/chessgml/standards/pgn/pgn-complete.htm#c16.1)

## Data flow

The move generator enumerates piece moves on a 64-square array. It applies each candidate to a copy and queries king safety. The attack query works from the target square and includes attacks from pinned pieces. Castling checks the king's start, transit and destination squares. En passant removes the captured pawn before the king-safety query. The checked application path updates the move counters after confirming legality. [FIDE Laws of Chess, Article 3](https://handbook.fide.com/chapter/E012023)

The diagnostic executable uses the same library calls as the tests. `kci moves '<FEN>'` writes the canonical FEN and lexically sorted moves to stdout. Invalid FEN reports the field on stderr and exits with status 1. Incorrect command usage exits with status 2.

## Game state and perft

`GameState` starts with one known occurrence of the supplied position. It retains each subsequent repetition identity during checked replay. A rejected move leaves the state intact. `status()` returns the outcome and current draw eligibility. `claims_after(move)` checks a proposed move on a copy, so a caller can offer a draw claim before committing the move. Move replay and adjudication are separate operations.

Repetition identity excludes both counters and includes en passant only when the active side can legally capture. Terminal checks give mate and stalemate priority. The material check covers bare kings, a single minor piece against a bare king, and bishops confined to one square colour. The general FIDE dead-position rule also depends on possible continuations. [FIDE Laws of Chess](https://handbook.fide.com/chapter/E012023)

`perft(position, depth)` counts sequences of legal moves for depths zero through six. It uses the same board transitions as normal play and omits clock updates and adjudication.

## Search and UCI

`search(game, limits, stop_token)` owns its search state per call. Iterative-deepening negamax orders previous table moves and tactical moves first. Quiescence searches captures and promotions, or all evasions in check, down to a bounded tactical depth. There is at most one check extension per path. The emergency quiescence cap uses a static score after terminal states have been checked.

Each table entry verifies the position and its reversible history, the halfmove clock, ply and extension context before supplying a bound. The history remains ordered, so histories with different chronological paths share fewer entries even when their repetition counts match. Interrupted iterations leave the last completed principal variation intact. If no iteration completed, an ongoing position still returns a legal fallback move with no score. Search treats a reached claimable position as a draw. A claimable root retains a legal fallback for clients that continue play.

Run `build/kci` with no arguments to start UCI. The process accepts `uci`, `isready`, `ucinewgame`, `position startpos` or `position fen` with optional `moves`, `go`, `stop` and `quit`. The supported search limits are `depth`, `nodes`, `movetime` in milliseconds, and standalone `infinite`. Bare `go` searches to depth four. Other modifiers, including GUI clock allocation and pondering, are outside this initial subset. Each accepted search runs on a worker with its own root and emits one final `info` and `bestmove`. An infinite search holds its reply until stopped. UCI reports mate in moves and a terminal root as `bestmove 0000`. [UCI protocol specification](https://github.com/ebemunk/node-uci/blob/master/uci.txt)

## Conventional evaluation and analysis

The `conventional-1` evaluator uses 100, 320, 330, 500 and 900 centipawns for pawns, knights, bishops, rooks and queens. Kings have zero material value. Each pawn receives five centipawns per rank advanced from its starting rank. Knights and bishops receive five centipawns per square of distance from the nearest board edge. Both colours use the same weights. The active colour's total minus the opponent's total is the score.

`analyse(game, limits, stop_token)` returns a typed C++ result with the shared search output and engine, evaluator and model metadata. UCI and the one-shot command both search with the conventional evaluator. The model version is null for this evaluator.

`kci analyse --fen '<FEN>' [--depth N] [--nodes N] [--movetime MS] [--moves MOVE ...]` starts at the supplied FEN and replays the optional coordinate moves. Depth accepts 1 through 64. Zero nodes or milliseconds requests an immediate fallback on an ongoing position. Without a limit the default depth is four. When multiple limits are supplied, search stops at the first established bound. The command writes a single JSON document to stdout with these schema-version 1 fields.

| Field | Contract |
| --- | --- |
| `best_move`, `principal_variation` | Coordinate move or null, and an array of coordinate moves. An ongoing fallback has one move in its line. A terminal result has a null move and empty line. |
| `score` | Null for an unscored fallback. Otherwise contains `perspective: "root_side_to_move"`, `kind` set to `centipawns` or `mate_plies`, and an integer `value`. A positive mate value favours the root side, a negative value favours its opponent, and zero indicates the root is already checkmated. |
| `depth`, `nodes`, `nps`, `elapsed_ms` | Completed depth, total admitted search nodes including quiescence, nodes per second using the unrounded elapsed time, and elapsed milliseconds. |
| `termination_reason` | `depth_limit`, `node_limit`, `time_limit`, `cancelled`, `terminal`, `claimable_draw` or `mate_found`. |
| `schema_version`, `engine_version`, `evaluator_version`, `model_version` | JSON format version, engine and evaluator identifiers, and optional model identifier. |

Malformed requests produce a single JSON object on stderr with `schema_version` and `error` containing `code` and `message`. Invalid arguments return exit status 2. Invalid FEN or replay moves return 1. The future Go service can treat the one-shot command as a local process boundary.
