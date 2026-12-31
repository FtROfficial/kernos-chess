#include "kci/fen.hpp"
#include "kci/movegen.hpp"

#include <algorithm>
#include <iostream>
#include <utility>

int main (
    int argc, char **argv
)
{
    if (argc != 3 || std::string_view(argv[1]) != "moves")
    {
        std::cerr << "Usage: kci moves '<FEN>'\n";
        return 2;
    }

    const auto parsed = kci::parse_fen(argv[2]);
    if (const auto *error =
            std::get_if<kci::FenError>(&parsed))
    {
        std::cerr << "Invalid FEN (" << error->field
                  << "): " << error->message << '\n';
        return 1;
    }

    const auto &position = std::get<kci::Position>(parsed);
    std::vector<std::string> moves;
    for (const auto move : kci::legal_moves(position))
    {
        std::string name = kci::square_name(move.from) +
                           kci::square_name(move.to);
        if (move.promotion != kci::PieceType::empty)
        {
            constexpr std::string_view symbols = " pnbrqk";
            name += symbols[static_cast<std::size_t>(
                move.promotion
            )];
        }
        moves.push_back(std::move(name));
    }

    std::ranges::sort(moves);
    std::cout << kci::serialise_fen(position) << '\n';
    for (const auto &name : moves)
    {
        std::cout << name << '\n';
    }
}
