#include "pgn_san.hpp"

#include "geometry.hpp"
#include "kci/movegen.hpp"
#include "kci/rules.hpp"

#include <cstdlib>

namespace kci::detail
{
namespace
{
std::string san_body (
    const Position &position,
    Move move,
    std::span<const Move> legal
)
{
    constexpr std::string_view symbols = " PNBRQK";
    const auto piece = position.piece_at(move.from).type;
    const int from_file = file_of(move.from);
    const int to_file = file_of(move.to);
    if (piece == PieceType::king &&
        std::abs(from_file - to_file) == 2)
    {
        return to_file > from_file ? "O-O" : "O-O-O";
    }
    const bool capture =
        position.piece_at(move.to).type !=
            PieceType::empty ||
        (piece == PieceType::pawn && from_file != to_file);
    std::string text;
    if (piece == PieceType::pawn)
    {
        if (capture)
        {
            text += static_cast<char>('a' + from_file);
        }
    }
    else
    {
        text += symbols[static_cast<std::size_t>(piece)];
        bool ambiguous = false;
        bool same_file = false;
        bool same_rank = false;
        // Pinned pieces have already been eliminated from
        // legal. They cannot force a SAN disambiguator.
        for (const auto other : legal)
        {
            if (other.from != move.from &&
                other.to == move.to &&
                position.piece_at(other.from).type == piece)
            {
                ambiguous = true;
                same_file |=
                    file_of(other.from) == from_file;
                same_rank |= rank_of(other.from) ==
                             rank_of(move.from);
            }
        }
        if (ambiguous && (!same_file || same_rank))
        {
            text += static_cast<char>('a' + from_file);
        }
        if (same_file)
        {
            text +=
                static_cast<char>('1' + rank_of(move.from));
        }
    }
    if (capture)
    {
        text += 'x';
    }
    text += square_name(move.to);
    if (move.promotion != PieceType::empty)
    {
        text += '=';
        text += symbols[static_cast<std::size_t>(
            move.promotion
        )];
    }
    return text;
}
} // namespace

std::optional<Move> resolve_san (
    const Position &position, std::string_view token
)
{
    if (token.empty())
    {
        return std::nullopt;
    }
    const char suffix = token.back();
    if (suffix == '+' || suffix == '#')
    {
        token.remove_suffix(1);
    }
    if (token == "0-0" || token == "0-0-0")
    {
        token = token.size() == 3 ? "O-O" : "O-O-O";
    }
    const auto legal = legal_moves(position);
    for (const auto move : legal)
    {
        if (san_body(position, move, legal) != token)
        {
            continue;
        }
        if (suffix == '+' || suffix == '#')
        {
            const auto next = apply_move(position, move);
            if (!next ||
                !is_in_check(*next, next->side_to_move()) ||
                (suffix == '#' &&
                 !legal_moves(*next).empty()))
            {
                return std::nullopt;
            }
        }
        return move;
    }
    return std::nullopt;
}
std::string format_san (
    const Position &before,
    Move move,
    std::span<const Move> legal,
    const Position &after
)
{
    auto san = san_body(before, move, legal);
    if (is_in_check(after, after.side_to_move()))
    {
        san += legal_moves(after).empty() ? '#' : '+';
    }
    return san;
}
} // namespace kci::detail
