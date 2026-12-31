#pragma once

#include "kci/board.hpp"

#include <vector>

namespace kci
{
[[nodiscard]] std::vector<Move>
legal_moves (const Position &position);

// Apply a legal move to a copy. An illegal move or an
// unrepresentable move counter returns an empty result.
[[nodiscard]] std::optional<Position>
apply_move (const Position &position, Move move);
// Count move sequences, ignoring draws and both move
// counters.
inline constexpr unsigned max_perft_depth = 6;
[[nodiscard]] std::uint64_t perft (const Position &position,
                                   unsigned depth);
} // namespace kci
