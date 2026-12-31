#include "kci/rules.hpp"

#include "geometry.hpp"

#include <algorithm>

namespace kci::detail
{
namespace
{
bool attacks_along (
    const Position &position,
    Square target,
    Colour attacker,
    Direction direction,
    PieceType slider
)
{
    auto square = offset(target, direction);
    bool adjacent = true;
    while (square)
    {
        const Piece piece = position.piece_at(*square);
        if (piece.type != PieceType::empty)
        {
            return piece.colour == attacker &&
                   (piece.type == slider ||
                    piece.type == PieceType::queen ||
                    (adjacent &&
                     piece.type == PieceType::king));
        }
        adjacent = false;
        square = offset(*square, direction);
    }
    return false;
}
} // namespace

bool is_square_attacked (
    const Position &position, Square target, Colour attacker
)
{
    // Look backwards from the target to find attacking
    // pawns.
    for (int file : {-1, 1})
    {
        const auto source =
            offset(target, {file, -pawn_step(attacker)});
        if (source && position.piece_at(*source) ==
                          Piece{PieceType::pawn, attacker})
        {
            return true;
        }
    }

    const auto knight_attacks = [&] (Direction direction)
    {
        const auto source = offset(target, direction);
        return source &&
               position.piece_at(*source) ==
                   Piece{PieceType::knight, attacker};
    };
    const auto slider_attacks =
        [&] (const auto &directions, PieceType slider)
    {
        return std::ranges::any_of(
            directions,
            [&] (Direction direction)
            {
                return attacks_along(position,
                                     target,
                                     attacker,
                                     direction,
                                     slider);
            }
        );
    };

    return std::ranges::any_of(knight_steps,
                               knight_attacks) ||
           slider_attacks(straight, PieceType::rook) ||
           slider_attacks(diagonal, PieceType::bishop);
}
} // namespace kci::detail

namespace kci
{
bool is_in_check (
    const Position &position, Colour colour
)
{
    for (Square square = 0; square < 64; ++square)
    {
        if (position.piece_at(square) ==
            Piece{PieceType::king, colour})
        {
            return detail::is_square_attacked(
                position, square, opposite(colour)
            );
        }
    }
    return false;
}
} // namespace kci
