#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace kci
{
enum class Colour
{
    white,
    black
};

constexpr Colour opposite (
    Colour colour
)
{
    return colour == Colour::white ? Colour::black
                                   : Colour::white;
}

enum class PieceType
{
    empty,
    pawn,
    knight,
    bishop,
    rook,
    queen,
    king
};

struct Piece
{
    PieceType type = PieceType::empty;
    Colour colour = Colour::white;

    bool operator== (const Piece &) const = default;
};

enum class CastleSide
{
    kingside,
    queenside
};

// Squares use indices 0 (a1) through 63 (h8).
using Square = int;

struct Move
{
    Square from;
    Square to;
    PieceType promotion = PieceType::empty;

    bool operator== (const Move &) const = default;
};

struct FenError
{
    std::string_view field;
    std::string_view message;
};

class Position
{
  public:
    // An index outside the board returns an empty piece.
    [[nodiscard]] Piece piece_at (Square square) const;
    [[nodiscard]] Colour side_to_move () const;
    [[nodiscard]] bool can_castle (Colour colour,
                                   CastleSide side) const;
    [[nodiscard]] std::optional<Square>
    en_passant_target () const;
    [[nodiscard]] std::uint64_t halfmove_clock () const;
    [[nodiscard]] std::uint64_t fullmove_number () const;

  private:
    friend std::variant<Position, FenError>
        parse_fen(std::string_view);
    friend class MoveGenerator;

    Position () = default;

    std::array<Piece, 64> board_{};
    Colour side_to_move_ = Colour::white;
    unsigned castling_rights_ = 0;
    std::optional<Square> en_passant_target_;
    std::uint64_t halfmove_clock_ = 0;
    std::uint64_t fullmove_number_ = 1;
};

[[nodiscard]] std::string square_name (Square square);
} // namespace kci
