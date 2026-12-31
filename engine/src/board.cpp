#include "geometry.hpp"

namespace kci
{
Piece Position::piece_at (
    Square square
) const
{
    if (!detail::on_board(square))
    {
        return {};
    }
    return board_[square];
}

Colour Position::side_to_move () const
{
    return side_to_move_;
}

bool Position::can_castle (
    Colour colour, CastleSide side
) const
{
    return (castling_rights_ &
            detail::castling_bit(colour, side)) != 0;
}

std::optional<Square> Position::en_passant_target () const
{
    return en_passant_target_;
}

std::uint64_t Position::halfmove_clock () const
{
    return halfmove_clock_;
}

std::uint64_t Position::fullmove_number () const
{
    return fullmove_number_;
}

std::string square_name (
    Square square
)
{
    if (!detail::on_board(square))
    {
        return {};
    }
    return {
        static_cast<char>('a' + detail::file_of(square)),
        static_cast<char>('1' + detail::rank_of(square))};
}
} // namespace kci
