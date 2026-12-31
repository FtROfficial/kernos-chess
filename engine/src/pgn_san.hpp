#pragma once
#include "kci/board.hpp"

namespace kci::detail
{
// Resolve SAN using the same legal moves used in search.
std::optional<Move> resolve_san (const Position &position,
                                 std::string_view token);
} // namespace kci::detail
