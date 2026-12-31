#include "kci/evaluation.hpp"

#include "geometry.hpp"
#include "piece_values.hpp"

#include <algorithm>

namespace kci
{
namespace
{
int position_bonus (
    Piece piece, Square square
)
{
    const int rank = detail::rank_of(square);
    if (piece.type == PieceType::pawn)
    {
        // Measure both colours from their own starting
        // rank.
        const int ranks_advanced =
            piece.colour == Colour::white ? rank - 1
                                          : 6 - rank;
        return ranks_advanced * 5;
    }
    if (piece.type == PieceType::knight ||
        piece.type == PieceType::bishop)
    {
        const int file = detail::file_of(square);
        const int distance_from_edge =
            std::min({file, 7 - file, rank, 7 - rank});
        return distance_from_edge * 5;
    }
    return 0;
}
} // namespace

int evaluate_conventional (
    const Position &position
)
{
    int score = 0;
    for (Square square = 0; square < 64; ++square)
    {
        const auto piece = position.piece_at(square);
        const int value = detail::piece_value(piece.type) +
                          position_bonus(piece, square);
        score += piece.colour == position.side_to_move()
                     ? value
                     : -value;
    }
    return score;
}
} // namespace kci
