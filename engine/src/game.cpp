#include "game_rules.hpp"
#include "geometry.hpp"
#include "kci/movegen.hpp"
#include "kci/rules.hpp"

#include <algorithm>
#include <utility>

namespace kci::detail
{
namespace
{
bool insufficient_material (
    const Position &position
)
{
    int knights = 0;
    int bishops = 0;
    std::optional<int> bishop_square_colour;
    bool mixed_bishops = false;

    for (Square square = 0; square < 64; ++square)
    {
        switch (position.piece_at(square).type)
        {
        case PieceType::empty:
        case PieceType::king:
            break;
        case PieceType::knight:
            ++knights;
            break;
        case PieceType::bishop:
        {
            ++bishops;
            const int colour =
                (file_of(square) + rank_of(square)) % 2;
            if (bishop_square_colour &&
                *bishop_square_colour != colour)
            {
                mixed_bishops = true;
            }
            bishop_square_colour = colour;
            break;
        }
        default:
            return false;
        }
    }
    // Two knights can participate in a mate even though
    // they cannot force one against a bare king.
    return knights + bishops <= 1 ||
           (knights == 0 && !mixed_bishops);
}
} // namespace

RepetitionKey repetition_key (
    const Position &position, std::span<const Move> moves
)
{
    RepetitionKey key{};
    for (Square square = 0; square < 64; ++square)
    {
        const auto piece = position.piece_at(square);
        if (piece.type != PieceType::empty)
        {
            key[square] = static_cast<std::uint8_t>(
                static_cast<int>(piece.type) +
                (piece.colour == Colour::black ? 6 : 0)
            );
        }
    }
    key[64] =
        static_cast<std::uint8_t>(position.side_to_move());
    for (Colour colour : {Colour::white, Colour::black})
    {
        for (CastleSide side : castle_sides)
        {
            if (position.can_castle(colour, side))
            {
                key[65] |= static_cast<std::uint8_t>(
                    castling_bit(colour, side)
                );
            }
        }
    }

    const auto target = position.en_passant_target();
    if (target &&
        std::ranges::any_of(
            moves,
            [&] (Move move)
            {
                return move.to == *target &&
                       position.piece_at(move.from).type ==
                           PieceType::pawn &&
                       file_of(move.from) !=
                           file_of(move.to);
            }
        ))
    {
        key[66] = static_cast<std::uint8_t>(*target + 1);
    }
    return key;
}

GameStatus game_status (
    const Position &position,
    std::span<const Move> moves,
    std::span<const RepetitionKey> history
)
{
    // A final mating move takes precedence over a draw
    // threshold.
    if (moves.empty())
    {
        const Outcome outcome =
            is_in_check(position, position.side_to_move())
                ? Outcome::checkmate
                : Outcome::stalemate;
        return {outcome, {}};
    }
    if (insufficient_material(position))
    {
        return {Outcome::insufficient_material, {}};
    }

    const auto occurrences =
        std::ranges::count(history, history.back());
    if (occurrences >= 5)
    {
        return {Outcome::fivefold_repetition, {}};
    }
    if (position.halfmove_clock() >= 150)
    {
        return {Outcome::seventy_five_moves, {}};
    }
    return {Outcome::ongoing,
            {occurrences >= 3,
             position.halfmove_clock() >= 100}};
}
} // namespace kci::detail

namespace kci
{
GameState::GameState (
    Position initial
)
    : position_(std::move(initial)),
      history_{
          detail::repetition_key(position_,
                                 legal_moves(position_))}
{
}

const Position &GameState::position () const
{
    return position_;
}

std::span<const RepetitionKey> GameState::history () const
{
    return history_;
}

GameStatus GameState::status () const
{
    return detail::game_status(position_,
                               legal_moves(position_),
                               history_);
}

bool GameState::play (
    Move move
)
{
    auto next = apply_move(position_, move);
    if (!next)
    {
        return false;
    }

    // Add the identity before publishing the new position
    // so an allocation failure leaves the replay state
    // coherent.
    history_.push_back(
        detail::repetition_key(*next, legal_moves(*next))
    );
    position_ = std::move(*next);
    return true;
}

std::optional<DrawClaims> GameState::claims_after (
    Move move
) const
{
    if (status().outcome != Outcome::ongoing)
    {
        return std::nullopt;
    }
    GameState projected = *this;
    if (!projected.play(move))
    {
        return std::nullopt;
    }
    return projected.status().claims;
}
} // namespace kci
