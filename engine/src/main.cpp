#include "analysis_cli.hpp"
#include "kci/fen.hpp"
#include "kci/movegen.hpp"
#include "pgn.hpp"
#include "protocol.hpp"
#include "uci.hpp"

#include <algorithm>
#include <iostream>

int main (
    int argc, char **argv
)
{
    if (argc == 1)
    {
        kci::detail::run_uci(std::cin, std::cout);
        return 0;
    }
    const std::string_view command = argv[1];
    if (command == "import-pgn" && argc == 2)
    {
        return kci::detail::import_pgn(std::cin,
                                       std::cout,
                                       std::cerr);
    }
    if (command == "analyse" || command == "evaluate")
    {
        return kci::detail::run_analysis_cli(
            std::span{argv + 2,
                      static_cast<std::size_t>(argc - 2)},
            std::cout,
            std::cerr,
            command == "evaluate"
        );
    }
    if (!(command == "moves" && argc == 3) &&
        !(command == "perft" && argc == 4))
    {
        std::cerr
            << "Usage: kci | kci moves '<FEN>' | kci perft "
               "'<FEN>' <depth> | kci analyse --fen "
               "'<FEN>' | kci evaluate --fen '<FEN>' | kci "
               "import-pgn\n";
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
    if (command == "perft")
    {
        const auto depth =
            kci::detail::read_number<unsigned>(argv[3]);
        if (!depth || *depth > kci::max_perft_depth)
        {
            std::cerr << "Perft depth must be an integer "
                         "from 0 to "
                      << kci::max_perft_depth << '\n';
            return 2;
        }
        std::cout << kci::perft(position, *depth) << '\n';
        return 0;
    }

    std::vector<std::string> moves;
    for (const auto move : kci::legal_moves(position))
    {
        moves.push_back(kci::detail::coordinate_move(move));
    }

    std::ranges::sort(moves);
    std::cout << kci::serialise_fen(position) << '\n';
    for (const auto &name : moves)
    {
        std::cout << name << '\n';
    }
}
