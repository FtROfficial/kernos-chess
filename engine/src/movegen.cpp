#include "kci/movegen.hpp"

#include "geometry.hpp"
#include "kci/rules.hpp"

#include <algorithm>
#include <limits>
#include <span>
#include <utility>

namespace kci
{
using detail::file_of;
using detail::offset;
using detail::rank_of;
using detail::square_at;

class MoveGenerator
{
  public:
    explicit MoveGenerator (
        const Position &position
    )
        : position_(position),
          colour_(position.side_to_move())
    {
    }

    std::vector<Move> generate ();
    std::optional<Position> apply (Move move);

  private:
    Position play_candidate (Move move) const;
    void consider (Move move);
    void add_pawn_move (Square from, Square to);
    void generate_pawn (Square from);
    void generate_castles (Square from);
    void generate_along (
        Square from,
        std::span<const detail::Direction> directions,
        bool sliding
    );

    const Position &position_;
    Colour colour_;
    std::vector<Move> moves_;
};

std::vector<Move> MoveGenerator::generate ()
{
    for (Square from = 0; from < 64; ++from)
    {
        const Piece piece = position_.piece_at(from);
        if (piece.type == PieceType::empty ||
            piece.colour != colour_)
        {
            continue;
        }

        switch (piece.type)
        {
        case PieceType::pawn:
            generate_pawn(from);
            break;
        case PieceType::knight:
            generate_along(from,
                           detail::knight_steps,
                           false);
            break;
        case PieceType::bishop:
            generate_along(from, detail::diagonal, true);
            break;
        case PieceType::rook:
            generate_along(from, detail::straight, true);
            break;
        case PieceType::queen:
            generate_along(from, detail::straight, true);
            generate_along(from, detail::diagonal, true);
            break;
        case PieceType::king:
            generate_along(from, detail::straight, false);
            generate_along(from, detail::diagonal, false);
            generate_castles(from);
            break;
        case PieceType::empty:
            break;
        }
    }
    return std::move(moves_);
}

void MoveGenerator::consider (
    Move move
)
{
    if (!is_in_check(play_candidate(move), colour_))
    {
        moves_.push_back(move);
    }
}

void MoveGenerator::generate_along (
    Square from,
    std::span<const detail::Direction> directions,
    bool sliding
)
{
    for (const auto direction : directions)
    {
        auto target = offset(from, direction);
        while (target)
        {
            const Piece piece = position_.piece_at(*target);
            const bool empty =
                piece.type == PieceType::empty;
            if (empty || (piece.colour != colour_ &&
                          piece.type != PieceType::king))
            {
                consider({from, *target});
            }
            if (!empty || !sliding)
            {
                break;
            }
            target = offset(*target, direction);
        }
    }
}

void MoveGenerator::add_pawn_move (
    Square from, Square to
)
{
    if (rank_of(to) == detail::home_rank(opposite(colour_)))
    {
        for (PieceType promotion : {PieceType::queen,
                                    PieceType::rook,
                                    PieceType::bishop,
                                    PieceType::knight})
        {
            consider({from, to, promotion});
        }
        return;
    }
    consider({from, to});
}

void MoveGenerator::generate_pawn (
    Square from
)
{
    const int step = detail::pawn_step(colour_);
    const auto push = offset(from, {0, step});
    if (push &&
        position_.piece_at(*push).type == PieceType::empty)
    {
        add_pawn_move(from, *push);
        if (rank_of(from) ==
            detail::home_rank(colour_) + step)
        {
            const Square target = from + 16 * step;
            if (position_.piece_at(target).type ==
                PieceType::empty)
            {
                consider({from, target});
            }
        }
    }

    for (int file : {-1, 1})
    {
        const auto target = offset(from, {file, step});
        if (!target)
        {
            continue;
        }
        const Piece piece = position_.piece_at(*target);
        const bool capture =
            piece.type != PieceType::empty &&
            piece.type != PieceType::king &&
            piece.colour != colour_;
        if (capture ||
            target == position_.en_passant_target())
        {
            add_pawn_move(from, *target);
        }
    }
}

void MoveGenerator::generate_castles (
    Square from
)
{
    if (from != square_at(4, detail::home_rank(colour_)) ||
        detail::is_square_attacked(position_,
                                   from,
                                   opposite(colour_)))
    {
        return;
    }

    for (const CastleSide side : detail::castle_sides)
    {
        if (!position_.can_castle(colour_, side))
        {
            continue;
        }
        const bool kingside = side == CastleSide::kingside;
        const int step = kingside ? 1 : -1;
        const Square transit = from + step;
        const Square destination = transit + step;
        if (position_.piece_at(transit).type !=
                PieceType::empty ||
            position_.piece_at(destination).type !=
                PieceType::empty ||
            (!kingside &&
             position_.piece_at(destination - 1).type !=
                 PieceType::empty))
        {
            continue;
        }
        // Test the transit square with the king off its
        // home square.
        if (!is_in_check(play_candidate({from, transit}),
                         colour_))
        {
            consider({from, destination});
        }
    }
}

Position MoveGenerator::play_candidate (
    Move move
) const
{
    Position next = position_;
    const Piece moving = position_.piece_at(move.from);
    const Piece captured = position_.piece_at(move.to);
    const int file_change =
        file_of(move.to) - file_of(move.from);
    const int rank_change =
        rank_of(move.to) - rank_of(move.from);

    next.board_[move.from] = {};
    next.board_[move.to] = moving;
    next.en_passant_target_.reset();

    if (moving.type == PieceType::pawn)
    {
        if (position_.en_passant_target() == move.to &&
            file_change != 0)
        {
            next.board_[square_at(file_of(move.to),
                                  rank_of(move.from))] = {};
        }
        if (rank_change == 2 * detail::pawn_step(colour_))
        {
            next.en_passant_target_ =
                (move.from + move.to) / 2;
        }
        if (move.promotion != PieceType::empty)
        {
            next.board_[move.to].type = move.promotion;
        }
    }

    if (moving.type == PieceType::king)
    {
        for (const CastleSide side : detail::castle_sides)
        {
            next.castling_rights_ &=
                ~detail::castling_bit(colour_, side);
        }
        if (file_change == 2 || file_change == -2)
        {
            const CastleSide side =
                file_change > 0 ? CastleSide::kingside
                                : CastleSide::queenside;
            const Square rook_from =
                square_at(detail::rook_file(side),
                          rank_of(move.from));
            const Square rook_to =
                (move.from + move.to) / 2;
            next.board_[rook_to] = next.board_[rook_from];
            next.board_[rook_from] = {};
        }
    }

    const auto clear_rook_right =
        [&] (Piece piece, Square square)
    {
        if (piece.type != PieceType::rook ||
            rank_of(square) !=
                detail::home_rank(piece.colour))
        {
            return;
        }
        for (const CastleSide side : detail::castle_sides)
        {
            if (file_of(square) == detail::rook_file(side))
            {
                next.castling_rights_ &=
                    ~detail::castling_bit(piece.colour,
                                          side);
            }
        }
    };

    clear_rook_right(moving, move.from);
    clear_rook_right(captured, move.to);
    next.side_to_move_ = opposite(colour_);
    return next;
}

std::optional<Position> MoveGenerator::apply (
    Move move
)
{
    const auto moves = generate();
    if (std::ranges::find(moves, move) == moves.end())
    {
        return std::nullopt;
    }

    Position next = play_candidate(move);
    const bool reset_clock =
        position_.piece_at(move.from).type ==
            PieceType::pawn ||
        position_.piece_at(move.to).type !=
            PieceType::empty;
    constexpr auto max_counter =
        std::numeric_limits<std::uint64_t>::max();
    if ((!reset_clock &&
         next.halfmove_clock_ == max_counter) ||
        (colour_ == Colour::black &&
         next.fullmove_number_ == max_counter))
    {
        return std::nullopt;
    }

    next.halfmove_clock_ =
        reset_clock ? 0 : next.halfmove_clock_ + 1;
    if (colour_ == Colour::black)
    {
        ++next.fullmove_number_;
    }
    return next;
}

std::vector<Move> legal_moves (
    const Position &position
)
{
    return MoveGenerator(position).generate();
}

std::optional<Position> apply_move (
    const Position &position, Move move
)
{
    return MoveGenerator(position).apply(move);
}
} // namespace kci
