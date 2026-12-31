#pragma once

#include "kci/board.hpp"

#include <array>

namespace kci::detail
{
struct Direction
{
    int file;
    int rank;
};

inline constexpr std::array<Direction, 4> straight{
    {{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
inline constexpr std::array<Direction, 4> diagonal{
    {{1, 1}, {-1, 1}, {1, -1}, {-1, -1}}};
inline constexpr std::array<Direction, 8> knight_steps{
    {{1, 2},
     {-1, 2},
     {1, -2},
     {-1, -2},
     {2, 1},
     {-2, 1},
     {2, -1},
     {-2, -1}}};

constexpr bool on_board (
    Square square
)
{
    return square >= 0 && square < 64;
}

constexpr int file_of (
    Square square
)
{
    return square % 8;
}

constexpr int rank_of (
    Square square
)
{
    return square / 8;
}

constexpr Square square_at (
    int file, int rank
)
{
    return rank * 8 + file;
}

constexpr std::optional<Square> offset (
    Square square, Direction direction
)
{
    const int file = file_of(square) + direction.file;
    const int rank = rank_of(square) + direction.rank;
    if (file < 0 || file >= 8 || rank < 0 || rank >= 8)
    {
        return std::nullopt;
    }
    return square_at(file, rank);
}

constexpr int pawn_step (
    Colour colour
)
{
    return colour == Colour::white ? 1 : -1;
}

constexpr int home_rank (
    Colour colour
)
{
    return colour == Colour::white ? 0 : 7;
}

constexpr unsigned castling_bit (
    Colour colour, CastleSide side
)
{
    const unsigned colour_offset =
        colour == Colour::white ? 0 : 2;
    const unsigned side_offset =
        side == CastleSide::kingside ? 0 : 1;
    return 1U << (colour_offset + side_offset);
}

constexpr int rook_file (
    CastleSide side
)
{
    return side == CastleSide::kingside ? 7 : 0;
}

inline constexpr std::array castle_sides{
    CastleSide::kingside, CastleSide::queenside};

bool is_square_attacked (const Position &position,
                         Square target,
                         Colour attacker);
} // namespace kci::detail
