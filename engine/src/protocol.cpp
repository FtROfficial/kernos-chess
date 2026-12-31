#include "protocol.hpp"

#include "kci/fen.hpp"

#include <utility>

namespace kci::detail
{
namespace
{
std::optional<Square> parse_square (
    char file, char rank
)
{
    if (file < 'a' || file > 'h' || rank < '1' ||
        rank > '8')
    {
        return std::nullopt;
    }
    return (rank - '1') * 8 + file - 'a';
}

std::optional<Move> parse_move (
    std::string_view text
)
{
    if (text.size() != 4 && text.size() != 5)
    {
        return std::nullopt;
    }
    const auto source = parse_square(text[0], text[1]);
    const auto target = parse_square(text[2], text[3]);
    if (!source || !target)
    {
        return std::nullopt;
    }
    PieceType promotion = PieceType::empty;
    if (text.size() == 5)
    {
        switch (text.back())
        {
        case 'q':
            promotion = PieceType::queen;
            break;
        case 'r':
            promotion = PieceType::rook;
            break;
        case 'b':
            promotion = PieceType::bishop;
            break;
        case 'n':
            promotion = PieceType::knight;
            break;
        default:
            return std::nullopt;
        }
    }
    return Move{*source, *target, promotion};
}
} // namespace

std::vector<std::string_view> words (
    std::string_view line
)
{
    std::vector<std::string_view> result;
    constexpr std::string_view whitespace = " \t\r\n";
    for (auto start = line.find_first_not_of(whitespace);
         start != std::string_view::npos;
         start = line.find_first_not_of(whitespace))
    {
        line.remove_prefix(start);
        const auto word =
            line.substr(0, line.find_first_of(whitespace));
        result.push_back(word);
        line.remove_prefix(word.size());
    }
    return result;
}

ReplayResult replay (
    std::string_view fen,
    std::span<const std::string_view> moves
)
{
    auto parsed = parse_fen(fen);
    if (const auto *error = std::get_if<FenError>(&parsed))
    {
        std::string message = "Invalid FEN (";
        message += error->field;
        message += "): ";
        message += error->message;
        return ReplayError{std::move(message),
                           ReplayErrorKind::invalid_fen};
    }

    // Construct the replacement off to the side. Neither
    // UCI nor the one-shot CLI sees partially applied
    // histories.
    GameState game(std::get<Position>(std::move(parsed)));
    for (std::size_t index = 0; index < moves.size();
         ++index)
    {
        const auto move = parse_move(moves[index]);
        if (!move || !game.play(*move))
        {
            return ReplayError{
                "Invalid move at ply " +
                    std::to_string(index + 1),
                ReplayErrorKind::invalid_move};
        }
    }
    return game;
}

std::string coordinate_move (
    Move move
)
{
    std::string text =
        square_name(move.from) + square_name(move.to);
    if (move.promotion != PieceType::empty)
    {
        constexpr std::string_view symbols = " pnbrqk";
        text += symbols[static_cast<std::size_t>(
            move.promotion
        )];
    }
    return text;
}
} // namespace kci::detail
