# Game import and review

`kci import-pgn` reads a file or pipe up to 16 MiB. Standard PGN tag values and comments in UTF-8 or Latin-1 are emitted as UTF-8 JSON Lines. Each detected game produces a schema-version 1 `game` or `error` record. The final `summary` reports detected, accepted and rejected counts. An input or output failure returns a non-zero process status. A per-game rejection can coexist with an otherwise successful import.

Accepted records carry tags, result, initial FEN and a mainline. Each move carries its SAN, coordinate move, resulting FEN, comments, numeric annotation glyphs, clock annotations and nested alternatives. A variation starts from the position before the move it replaces. The initial and resulting position keys encode KCI's repetition identity. Consumers can use the halfmove clock to select the relevant suffix of these keys.

The importer resolves SAN against KCI's legal moves and checks supplied check and mate suffixes. It accepts a customary zero in castling notation. Errors report the one-based game index, line and column. Recovery uses a subsequent header or result when available. An unterminated brace comment can recover at a column-one Event header after a blank line. The format offers few reliable boundaries in a headerless damaged stream. The importer limits variation nesting to 64 levels and individual lines to 4,096 plies.

## Go service

`make run-backend` starts the service on `127.0.0.1:8080`. Set `LISTEN`, `DATABASE` and optionally `CONFIG` on the Make command line. The listener accepts numeric loopback addresses. Run one service process per SQLite file. The optional JSON configuration supports `review_workers`, `live_workers`, `job_nodes`, `job_seconds`, `profiles` and `thresholds`. The defaults are two review workers, one live slot, 20 million search nodes per job and a 900-second deadline from submission.

| Route under `/api/v1` | Interface |
| --- | --- |
| `GET /health`, `GET /engine/status` | Store readiness and engine version or worker counts. |
| `POST /engine/analyse`, `POST /engine/move` | JSON with `fen`, optional coordinate `moves`, `depth` (1–64), `nodes` (1–250,000) and `movetime_ms` (up to 5,000). Both return the native analysis object. Defaults are depth four and 50,000 nodes. |
| `POST /pgn/import` | Raw PGN up to 16 MiB. Returns the import ID, accepted games, errors and counts. |
| `POST /pgn/review` | JSON with `import_id`, optional `game_indexes` and `profile` (standard by default). Returns an asynchronous job ID. |
| `GET /analysis/jobs/{id}`, `GET /analysis/jobs/{id}/results` | Progress and errors, or the completed game results available so far. |
| `POST /analysis/jobs/{id}/cancel` | Cancels unfinished work and returns the resulting job status. Completed results remain available. |

The client label in `X-KCI-Client` defaults to `local` and controls round-robin scheduling. It is a local scheduling label. Review task claims and writes are short SQLite transactions. The engine runs in cancellable child processes outside the store transaction. The service keeps separate live and review capacity. Starting against the same database requeues interrupted games. SQLite retains committed results, cancellations, cache entries and node reservations. A failed child gets one retry where the remaining time and node budgets allow it. The review limit counts unfinished games and progress counts all settled tasks, including failed or cancelled ones. At submission, the job snapshots the selected profile and thresholds.

| Profile | Depth | Nodes per position | Process timeout |
| --- | --- | --- | --- |
| Quick | 2 | 2,500 | 5 seconds |
| Standard | 4 | 15,000 | 8 seconds |
| Deeper | 6 | 50,000 | 12 seconds |

Profile configuration uses `depth`, `nodes`, `process_ms` and `multipv`, with MultiPV fixed to one for KCI review. Exact settings, engine build and versions, canonical position and its known reversible history identify the cache entry. A scored result includes its achieved depth. Time-limited, unscored and cancelled results are excluded from cache. A position shared by adjacent plies is evaluated once within a game.

Review reports a centipawn delta as after minus before from the mover's perspective. The after-move score is sign-flipped. Mate distances include the played ply so the two distances refer to the same origin. Their signed difference is reported for a common mating side. A transition between mate and centipawns retains both typed scores. If the played move equals the best move it is classified as best. Other centipawn losses of at most 15, 40, 90 and 180 are excellent, good, inaccuracy and mistake respectively. Greater losses are blunders. Losing a forced mate or allowing a newly forced mate is a blunder, an improved mating outcome is excellent, and worsening a stable mate distance is a mistake. Missing scores yield an unscored move.
