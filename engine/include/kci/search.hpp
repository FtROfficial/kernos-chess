#pragma once

#include "kci/game.hpp"
#include "kci/neural.hpp"

#include <chrono>
#include <stop_token>

namespace kci
{
inline constexpr unsigned default_search_depth = 4;
inline constexpr unsigned max_search_depth = 64;

struct SearchLimits
{
    std::optional<unsigned> depth;
    std::optional<std::uint64_t> nodes;
    std::optional<std::chrono::milliseconds> time;
};

enum class ScoreKind
{
    centipawns,
    mate_plies
};

struct Score
{
    ScoreKind kind;
    int value;

    bool operator== (const Score &) const = default;
};

enum class SearchEnd
{
    depth_limit,
    node_limit,
    time_limit,
    cancelled,
    terminal,
    claimable_draw,
    mate_found
};

struct SearchResult
{
    std::optional<Move> best_move;
    std::vector<Move> principal_variation;
    // The score is always from the root side to move.
    // An empty score denotes an unscored fallback move.
    std::optional<Score> score;
    unsigned depth = 0;
    std::uint64_t nodes = 0;
    std::uint64_t nodes_per_second = 0;
    std::chrono::milliseconds elapsed{};
    SearchEnd termination = SearchEnd::depth_limit;
};

// Each call owns its working state. A stop request returns
// normally with the last completed result or legal
// fallback.
[[nodiscard]] SearchResult
search (const GameState &game,
        const SearchLimits &limits = {},
        std::stop_token stop = {},
        const Evaluator &evaluator = {});
} // namespace kci
