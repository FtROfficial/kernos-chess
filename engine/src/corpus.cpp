#include "kci/fen.hpp"
#include "kci/movegen.hpp"
#include "kci/search.hpp"
#include "pgn_san.hpp"
#include "protocol.hpp"

#include <iostream>
#include <random>

int main (
    int argc, char **argv
)
{
    if (argc != 4)
    {
        std::cerr
            << "Usage: kci-corpus <seed> <games> <plies>\n";
        return 2;
    }
    const auto seed =
        kci::detail::read_number<unsigned>(argv[1]);
    const auto games =
        kci::detail::read_number<unsigned>(argv[2]);
    const auto plies =
        kci::detail::read_number<unsigned>(argv[3]);
    if (!seed || !games || *games == 0 || *games > 256 ||
        !plies || *plies == 0 || *plies > 64)
    {
        std::cerr << "Expected a seed, 1–256 games and "
                     "1–64 plies\n";
        return 2;
    }

    std::mt19937 random(*seed);
    auto initial = std::get<kci::Position>(
        kci::parse_fen(kci::detail::starting_fen)
    );
    kci::SearchLimits limits;
    limits.depth = 3;
    limits.nodes = 128;
    for (unsigned number = 0; number < *games; ++number)
    {
        kci::GameState game(initial);
        std::string_view result = "*";
        std::cout << "[Event \"KCI seeded corpus " << *seed
                  << '-' << number + 1 << "\"]\n\n";
        for (unsigned ply = 0; ply <= *plies; ++ply)
        {
            const auto status = game.status();
            const auto before = game.position();
            if (status.outcome == kci::Outcome::checkmate)
            {
                result = before.side_to_move() ==
                                 kci::Colour::white
                             ? "0-1"
                             : "1-0";
                break;
            }
            if (status.outcome != kci::Outcome::ongoing ||
                status.claims.threefold ||
                status.claims.fifty_moves)
            {
                result = "1/2-1/2";
                break;
            }
            if (ply == *plies)
            {
                break;
            }

            const auto legal = kci::legal_moves(before);
            // Diverse opening prefixes and occasional
            // exploration give the external teacher both
            // strong and weak lines.
            const bool explore =
                ply < 6 || random() % 4U == 0;
            const auto move =
                explore
                    ? legal[random() % legal.size()]
                    : *kci::search(game, limits).best_move;
            if (!game.play(move))
            {
                std::cerr
                    << "Corpus move failed native replay\n";
                return 1;
            }
            if (ply % 2 == 0)
            {
                std::cout << ply / 2 + 1 << ". ";
            }
            std::cout
                << kci::detail::format_san(
                       before, move, legal, game.position()
                   )
                << ' ';
        }
        std::cout << result << "\n\n";
    }
    return std::cout ? 0 : 1;
}
