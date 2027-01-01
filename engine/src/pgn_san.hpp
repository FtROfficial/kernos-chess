#pragma once
#include "kci/board.hpp"

#include <span>

namespace kci::detail
{
// Resolve SAN using the same legal moves used in search.
std::optional<Move> resolve_san (const Position &position,
                                 std::string_view token);
// The move must belong to legal, generated for before.
std::string format_san (const Position &before,
                        Move move,
                        std::span<const Move> legal,
                        const Position &after);
} // namespace kci::detail
