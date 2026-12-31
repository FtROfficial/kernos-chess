#pragma once
#include "kci/board.hpp"

namespace kci::detail
{
// Share material weights between evaluation and move
// ordering.
constexpr int piece_value (
    PieceType piece
)
{
    constexpr std::array values{
        0, 100, 320, 330, 500, 900, 0};
    return values[static_cast<std::size_t>(piece)];
}
} // namespace kci::detail
