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

Stage 0.0.1-B adds game-result and draw adjudication and expands the perft suite. A subsequent stage will add UCI for external tools, while the Go service will use the structured engine integration interface described in the release specification.
