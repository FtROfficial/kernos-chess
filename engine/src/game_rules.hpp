#pragma once

#include "kci/game.hpp"

namespace kci::detail
{
// The provided moves are the legal moves for this position.
// An en passant square counts only when a pawn can use it.
RepetitionKey repetition_key (const Position &position,
                              std::span<const Move> moves);
GameStatus
game_status (const Position &position,
             std::span<const Move> moves,
             std::span<const RepetitionKey> history);
} // namespace kci::detail
