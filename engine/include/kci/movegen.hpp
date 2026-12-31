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
} // namespace kci
