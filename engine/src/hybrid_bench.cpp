#include "kci/fen.hpp"
#include "kci/movegen.hpp"
#include "kci/search.hpp"
#include "pgn_san.hpp"
#include "protocol.hpp"

#include <chrono>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <utility>

namespace
{
using Clock = std::chrono::steady_clock;

std::string_view outcome (
    const kci::GameState &game
)
{
    const auto status = game.status();
    if (status.outcome == kci::Outcome::checkmate)
    {
        return game.position().side_to_move() ==
                       kci::Colour::white
                   ? "0-1"
                   : "1-0";
    }
    if (status.outcome != kci::Outcome::ongoing ||
        status.claims.threefold ||
        status.claims.fifty_moves)
    {
        return "1/2-1/2";
    }
    return "*";
}

int play_match (
    const kci::Evaluator &hybrid,
    unsigned time_ms,
    unsigned max_plies,
    kci::Colour hybrid_colour,
    std::string_view initial,
    std::span<const std::string_view> opening
)
{
    auto parsed = kci::detail::replay(initial, {});
    if (const auto *error =
            std::get_if<kci::detail::ReplayError>(&parsed))
    {
        std::cerr << error->message << '\n';
        return 1;
    }

    auto game = std::get<kci::GameState>(std::move(parsed));
    const auto start = kci::serialise_fen(game.position());
    std::ostringstream moves;
    kci::SearchLimits limits;
    limits.time = std::chrono::milliseconds(time_ms);
    const kci::Evaluator conventional;
    std::uint64_t nodes[2]{};
    unsigned searches[2]{};
    unsigned depth[2]{};
    unsigned ply = 0;
    auto result = outcome(game);
    while (result == "*" && ply < max_plies)
    {
        const auto before = game.position();
        const auto legal = kci::legal_moves(before);
        const auto active = before.side_to_move();
        std::optional<kci::Move> selected;
        if (ply < opening.size())
        {
            // Validate through the production parser. The
            // short opening prefix also establishes
            // history.
            auto replayed =
                kci::detail::replay(start,
                                    opening.first(ply + 1));
            if (const auto *error =
                    std::get_if<kci::detail::ReplayError>(
                        &replayed
                    ))
            {
                std::cerr << error->message << '\n';
                return 1;
            }
            for (kci::Move move : legal)
            {
                if (kci::detail::coordinate_move(move) ==
                    opening[ply])
                {
                    selected = move;
                    break;
                }
            }
        }
        else
        {
            const auto &evaluator = active == hybrid_colour
                                        ? hybrid
                                        : conventional;
            const auto search =
                kci::search(game, limits, {}, evaluator);
            selected = search.best_move;
            auto validation = game;
            for (kci::Move move :
                 search.principal_variation)
            {
                if (!validation.play(move))
                {
                    std::cerr << "Match search returned an "
                                 "illegal continuation\n";
                    return 1;
                }
            }
            const unsigned side =
                active == hybrid_colour ? 1 : 0;
            nodes[side] += search.nodes;
            ++searches[side];
            depth[side] += search.depth;
        }
        if (!selected || !game.play(*selected))
        {
            std::cerr
                << "Match move failed checked replay\n";
            return 1;
        }
        if (active == kci::Colour::white)
        {
            moves << before.fullmove_number() << ". ";
        }
        else if (ply == 0)
        {
            moves << before.fullmove_number() << "... ";
        }
        moves << kci::detail::format_san(before,
                                         *selected,
                                         legal,
                                         game.position())
              << ' ';
        ++ply;
        result = outcome(game);
    }
    const bool capped = result == "*";
    if (capped)
    {
        result = "1/2-1/2";
    }
    std::cout
        << "[Event \"KCI equal-time model comparison\"]\n"
        << "[White \""
        << (hybrid_colour == kci::Colour::white
                ? "Hybrid"
                : "Conventional")
        << "\"]\n[Black \""
        << (hybrid_colour == kci::Colour::black
                ? "Hybrid"
                : "Conventional")
        << "\"]\n[Result \"" << result << "\"]\n"
        << "[Termination \""
        << (capped ? "ply-cap adjudication"
                   : "native game rules")
        << "\"]\n[SetUp \"1\"]\n[FEN \"" << start << "\"]\n"
        << "[KCIMoveTimeMS \"" << time_ms << "\"]\n"
        << "[KCIModel \"" << *hybrid.model_version()
        << "\"]\n\n"
        << moves.str() << result << '\n';
    std::cerr << "{\"result\":\"" << result
              << "\",\"capped\":"
              << (capped ? "true" : "false")
              << ",\"plies\":" << ply << ",\"nodes\":["
              << nodes[0] << ',' << nodes[1] << ']'
              << ",\"searches\":[" << searches[0] << ','
              << searches[1] << ']' << ",\"depth_total\":["
              << depth[0] << ',' << depth[1] << "]}\n";
    return 0;
}

void inference (
    const kci::Evaluator &full, double load_us
)
{
    constexpr unsigned iterations = 3000;
    const auto position = std::get<kci::Position>(
        kci::parse_fen(kci::detail::starting_fen)
    );
    const auto legal = kci::legal_moves(position);
    std::cout << std::setprecision(10)
              << "{\"load_us\":" << load_us
              << ",\"iterations\":" << iterations
              << ",\"modes\":[";
    std::string_view separator;
    for (const auto &evaluator :
         {kci::Evaluator{},
          kci::Evaluator{full.model, false},
          full})
    {
        double observed = 0;
        const auto begin = Clock::now();
        for (unsigned run = 0; run < iterations; ++run)
        {
            observed +=
                kci::evaluate(evaluator, position, legal);
        }
        const auto evaluated = Clock::now();
        if (evaluator.model && evaluator.use_policy)
        {
            for (unsigned run = 0; run < iterations; ++run)
            {
                const auto logits = kci::policy_logits(
                    evaluator, position, legal, legal
                );
                observed += kci::policy_score(
                    logits,
                    legal[run % legal.size()],
                    position.side_to_move()
                );
            }
        }
        const auto ordered = Clock::now();
        const auto microseconds = [] (auto duration)
        {
            return std::chrono::duration<double,
                                         std::micro>(
                       duration
            )
                .count();
        };
        std::cout << separator << "{\"mode\":\""
                  << evaluator.version()
                  << "\",\"value_us\":"
                  << microseconds(evaluated - begin) /
                         iterations
                  << ",\"policy_us\":"
                  << microseconds(ordered - evaluated) /
                         iterations
                  << ",\"score_accumulator\":" << observed
                  << '}';
        separator = ",";
    }
    std::cout << "]}\n";
}
} // namespace

int main (
    int argc, char **argv
)
{
    if (argc < 3)
    {
        return 2;
    }
    const std::string_view command = argv[1];
    const auto started = Clock::now();
    const auto model = kci::load_evaluator(argv[2]);
    const auto load_us =
        std::chrono::duration<double, std::micro>(
            Clock::now() - started
        )
            .count();
    if (const auto *error =
            std::get_if<kci::ModelError>(&model))
    {
        std::cerr << error->message << '\n';
        return 1;
    }
    const auto &evaluator = std::get<kci::Evaluator>(model);
    if (command == "inference" && argc == 3)
    {
        inference(evaluator, load_us);
        return 0;
    }
    if (command != "match" || argc < 7)
    {
        return 2;
    }
    const auto time_ms =
        kci::detail::read_number<unsigned>(argv[3]);
    const auto plies =
        kci::detail::read_number<unsigned>(argv[4]);
    const std::string_view colour = argv[5];
    if (!time_ms || !*time_ms || !plies || !*plies ||
        *plies > 512 || (colour != "w" && colour != "b") ||
        static_cast<unsigned>(argc - 7) >= *plies)
    {
        return 2;
    }
    const std::vector<std::string_view> opening(
        argv + 7, argv + argc
    );
    return play_match(evaluator,
                      *time_ms,
                      *plies,
                      colour == "w" ? kci::Colour::white
                                    : kci::Colour::black,
                      argv[6],
                      opening);
}
