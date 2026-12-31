#include "kci/fen.hpp"

#include "geometry.hpp"
#include "kci/rules.hpp"

#include <algorithm>
#include <charconv>

namespace kci
{
namespace
{
constexpr std::string_view white_pieces = " PNBRQK";
constexpr std::string_view black_pieces = " pnbrqk";

struct CastleSymbol
{
    char symbol;
    Colour colour;
    CastleSide side;
};

constexpr std::array<CastleSymbol, 4> castle_symbols{
    {{'K', Colour::white, CastleSide::kingside},
     {'Q', Colour::white, CastleSide::queenside},
     {'k', Colour::black, CastleSide::kingside},
     {'q', Colour::black, CastleSide::queenside}}};

std::string_view next_field (
    std::string_view &input
)
{
    constexpr std::string_view separators = " \t";
    const auto begin = input.find_first_not_of(separators);
    if (begin == std::string_view::npos)
    {
        input = {};
        return {};
    }
    input.remove_prefix(begin);
    const auto end = input.find_first_of(separators);
    const auto field = input.substr(0, end);
    input.remove_prefix(field.size());
    return field;
}

Piece read_piece (
    char symbol
)
{
    auto index = white_pieces.find(symbol);
    if (index != std::string_view::npos)
    {
        return {static_cast<PieceType>(index),
                Colour::white};
    }
    index = black_pieces.find(symbol);
    if (index != std::string_view::npos)
    {
        return {static_cast<PieceType>(index),
                Colour::black};
    }
    return {};
}

bool read_placement (
    std::string_view field, std::array<Piece, 64> &board
)
{
    int rank = 7;
    int file = 0;
    bool previous_empty_run = false;
    for (char symbol : field)
    {
        if (symbol == '/')
        {
            if (file != 8 || rank == 0)
            {
                return false;
            }
            --rank;
            file = 0;
            previous_empty_run = false;
            continue;
        }
        if (symbol >= '1' && symbol <= '8')
        {
            if (previous_empty_run ||
                file + (symbol - '0') > 8)
            {
                return false;
            }
            file += symbol - '0';
            previous_empty_run = true;
            continue;
        }

        const Piece piece = read_piece(symbol);
        if (file == 8 || piece.type == PieceType::empty ||
            (piece.type == PieceType::pawn &&
             (rank == 0 || rank == 7)))
        {
            return false;
        }
        board[detail::square_at(file, rank)] = piece;
        ++file;
        previous_empty_run = false;
    }

    return rank == 0 && file == 8 &&
           std::ranges::count(
               board, Piece{PieceType::king, Colour::white}
           ) == 1 &&
           std::ranges::count(
               board, Piece{PieceType::king, Colour::black}
           ) == 1;
}

bool read_counter (
    std::string_view field, std::uint64_t &counter
)
{
    if (field.empty())
    {
        return false;
    }
    const auto end = field.data() + field.size();
    const auto result =
        std::from_chars(field.data(), end, counter);
    return result.ec == std::errc{} && result.ptr == end;
}

std::optional<Square> read_en_passant (
    std::string_view field, const Position &position
)
{
    const Colour active = position.side_to_move();
    const int rank = active == Colour::white ? 5 : 2;
    if (field.size() != 2 || field.front() < 'a' ||
        field.front() > 'h' || field.back() != '1' + rank)
    {
        return std::nullopt;
    }

    const int file = field.front() - 'a';
    const int step = detail::pawn_step(active);
    const Square target = detail::square_at(file, rank);
    const Piece pawn{PieceType::pawn, opposite(active)};
    if (position.piece_at(target).type !=
            PieceType::empty ||
        position.piece_at(
            detail::square_at(file, rank - step)
        ) != pawn ||
        position.piece_at(detail::square_at(file,
                                            rank + step))
                .type != PieceType::empty)
    {
        return std::nullopt;
    }
    return target;
}
} // namespace

std::variant<Position, FenError> parse_fen (
    std::string_view fen
)
{
    Position position;
    const auto placement = next_field(fen);
    if (!read_placement(placement, position.board_))
    {
        return FenError{"placement",
                        "expected eight valid ranks and "
                        "one king of each colour"};
    }

    const auto active = next_field(fen);
    if (active != "w" && active != "b")
    {
        return FenError{"active colour", "expected w or b"};
    }
    position.side_to_move_ =
        active == "w" ? Colour::white : Colour::black;
    if (is_in_check(position,
                    opposite(position.side_to_move_)))
    {
        return FenError{
            "placement",
            "the side that just moved is in check"};
    }

    const auto castling = next_field(fen);
    if (castling.empty())
    {
        return FenError{"castling",
                        "missing castling rights"};
    }
    if (castling != "-")
    {
        for (char symbol : castling)
        {
            const auto entry =
                std::ranges::find(castle_symbols,
                                  symbol,
                                  &CastleSymbol::symbol);
            if (entry == castle_symbols.end())
            {
                return FenError{"castling",
                                "expected K, Q, k, q or -"};
            }

            const auto bit =
                detail::castling_bit(entry->colour,
                                     entry->side);
            const int rank =
                detail::home_rank(entry->colour);
            const int file = detail::rook_file(entry->side);
            if ((position.castling_rights_ & bit) ||
                position.piece_at(
                    detail::square_at(4, rank)
                ) !=
                    Piece{PieceType::king, entry->colour} ||
                position.piece_at(
                    detail::square_at(file, rank)
                ) != Piece{PieceType::rook, entry->colour})
            {
                return FenError{
                    "castling",
                    "duplicate right or missing king or "
                    "rook on its home square"};
            }
            position.castling_rights_ |= bit;
        }
    }

    const auto target = next_field(fen);
    if (target != "-")
    {
        position.en_passant_target_ =
            read_en_passant(target, position);
        if (!position.en_passant_target_)
        {
            return FenError{
                "en passant",
                "expected - or a target consistent with a "
                "pawn double advance"};
        }
    }

    if (!read_counter(next_field(fen),
                      position.halfmove_clock_))
    {
        return FenError{
            "halfmove clock",
            "expected a non-negative 64-bit integer"};
    }
    if (position.en_passant_target_ &&
        position.halfmove_clock_ != 0)
    {
        return FenError{
            "halfmove clock",
            "a pawn double advance resets the clock"};
    }
    if (!read_counter(next_field(fen),
                      position.fullmove_number_) ||
        position.fullmove_number_ == 0)
    {
        return FenError{
            "fullmove number",
            "expected a positive 64-bit integer"};
    }
    if (!next_field(fen).empty())
    {
        return FenError{
            "FEN", "unexpected data after the sixth field"};
    }
    return position;
}

std::string serialise_fen (
    const Position &position
)
{
    std::string output;
    for (int rank = 7; rank >= 0; --rank)
    {
        int empty = 0;
        for (int file = 0; file < 8; ++file)
        {
            const Piece piece =
                position.piece_at(detail::square_at(file,
                                                    rank));
            if (piece.type == PieceType::empty)
            {
                ++empty;
                continue;
            }
            if (empty > 0)
            {
                output += static_cast<char>('0' + empty);
                empty = 0;
            }
            const auto symbols =
                piece.colour == Colour::white
                    ? white_pieces
                    : black_pieces;
            output += symbols[static_cast<std::size_t>(
                piece.type
            )];
        }
        if (empty > 0)
        {
            output += static_cast<char>('0' + empty);
        }
        if (rank > 0)
        {
            output += '/';
        }
    }

    output += position.side_to_move() == Colour::white
                  ? " w "
                  : " b ";
    const auto rights_start = output.size();
    for (const auto &entry : castle_symbols)
    {
        if (position.can_castle(entry.colour, entry.side))
        {
            output += entry.symbol;
        }
    }
    if (output.size() == rights_start)
    {
        output += '-';
    }

    const auto target = position.en_passant_target();
    output += ' ';
    output += target ? square_name(*target) : "-";
    output += ' ';
    output += std::to_string(position.halfmove_clock());
    output += ' ';
    output += std::to_string(position.fullmove_number());
    return output;
}
} // namespace kci
