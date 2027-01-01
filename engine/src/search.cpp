#include "kci/search.hpp"

#include "game_rules.hpp"
#include "geometry.hpp"
#include "kci/movegen.hpp"
#include "kci/rules.hpp"
#include "move_tree.hpp"
#include "piece_values.hpp"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <limits>
#include <utility>

namespace kci
{
namespace
{
using Clock = std::chrono::steady_clock;
constexpr int mate_score = 100'000;
constexpr int infinity = mate_score + 1;
constexpr int mate_threshold = mate_score - 128;
constexpr int quiescence_limit = 8;
constexpr std::size_t table_size = 2048;

using detail::piece_value;

struct Line
{
    int score;
    std::vector<Move> moves;
};

enum class Bound
{
    exact,
    lower,
    upper
};

struct Entry
{
    // Compare the full context after looking up its slot.
    // Different histories can turn the same board into a
    // draw.
    std::vector<RepetitionKey> history;
    std::uint64_t clock;
    int depth;
    int ply;
    bool extension_available;
    Bound bound;
    Line line;
};

bool tactical (
    const Position &position, Move move
)
{
    return move.promotion != PieceType::empty ||
           position.piece_at(move.to).type !=
               PieceType::empty ||
           (position.en_passant_target() == move.to &&
            position.piece_at(move.from).type ==
                PieceType::pawn &&
            detail::file_of(move.from) !=
                detail::file_of(move.to));
}

int ordering_score (
    const Position &position,
    Move move,
    std::optional<Move> previous
)
{
    if (previous == move)
    {
        return 20'000;
    }
    if (!tactical(position, move))
    {
        return 0;
    }

    const auto victim = position.piece_at(move.to).type;
    const int capture =
        victim == PieceType::empty &&
                move.promotion == PieceType::empty
            ? piece_value(PieceType::pawn)
            : piece_value(victim);
    return 1'000 +
           10 * (capture + piece_value(move.promotion)) -
           piece_value(position.piece_at(move.from).type);
}

Score decode_score (
    int score
)
{
    if (score >= mate_threshold)
    {
        return {ScoreKind::mate_plies, mate_score - score};
    }
    if (score <= -mate_threshold)
    {
        return {ScoreKind::mate_plies, -mate_score - score};
    }
    return {ScoreKind::centipawns, score};
}

class Search
{
  public:
    Search (
        const SearchLimits &limits,
        std::stop_token stop,
        std::span<const RepetitionKey> history,
        const Evaluator &evaluator
    )
        : limits_(limits), stop_(stop),
          evaluator_(evaluator),
          history_(history.begin(), history.end()),
          table_(table_size)
    {
    }

    SearchResult run (const Position &position);

  private:
    bool visit ();
    std::optional<Line> negamax (const Position &position,
                                 int depth,
                                 int alpha,
                                 int beta,
                                 int ply,
                                 bool extension_available,
                                 int quiet_left);
    [[nodiscard]] std::span<const RepetitionKey>
    reversible_history (std::uint64_t halfmoves) const;
    void finish (SearchResult &result) const;

    SearchLimits limits_;
    std::stop_token stop_;
    const Evaluator &evaluator_;
    Clock::time_point started_ = Clock::now();
    std::vector<RepetitionKey> history_;
    std::vector<std::optional<Entry>> table_;
    std::uint64_t nodes_ = 0;
    SearchEnd stop_reason_ = SearchEnd::depth_limit;
};

bool Search::visit ()
{
    if (stop_.stop_requested())
    {
        stop_reason_ = SearchEnd::cancelled;
        return false;
    }
    if (limits_.nodes && nodes_ >= *limits_.nodes)
    {
        stop_reason_ = SearchEnd::node_limit;
        return false;
    }
    if (limits_.time && std::chrono::duration_cast<
                            std::chrono::milliseconds>(
                            Clock::now() - started_
                        ) >= *limits_.time)
    {
        stop_reason_ = SearchEnd::time_limit;
        return false;
    }
    ++nodes_;
    return true;
}

std::span<const RepetitionKey> Search::reversible_history (
    std::uint64_t halfmoves
) const
{
    // A pawn move or capture makes earlier positions
    // unreachable. Keep the current entry even at clock 0.
    const auto previous =
        std::min<std::uint64_t>(halfmoves,
                                history_.size() - 1);
    return std::span{history_}.last(previous + 1);
}

std::optional<Line> Search::negamax (
    const Position &position,
    int depth,
    int alpha,
    int beta,
    int ply,
    bool extension_available,
    int quiet_left
)
{
    if (!visit())
    {
        return std::nullopt;
    }

    auto moves = legal_moves(position);
    // The seeded root entry stays in place. Children append
    // their identities only for the duration of their call.
    if (ply != 0)
    {
        history_.push_back(detail::repetition_key(position,
                                                  moves));
    }
    struct RestoreHistory
    {
        std::vector<RepetitionKey> &history;
        bool appended;

        ~RestoreHistory ()
        {
            if (appended)
            {
                history.pop_back();
            }
        }
    } restore{history_, ply != 0};

    const auto clock = position.halfmove_clock();
    const auto status = detail::game_status(
        position, moves, reversible_history(clock)
    );
    if (status.outcome == Outcome::checkmate)
    {
        return Line{-mate_score + ply, {}};
    }
    if (status.outcome != Outcome::ongoing ||
        status.claims.threefold ||
        status.claims.fifty_moves)
    {
        return Line{0, {}};
    }

    const bool in_check =
        is_in_check(position, position.side_to_move());
    if (depth > 0 && in_check && extension_available)
    {
        ++depth;
        extension_available = false;
    }

    Line best{-infinity, {}};
    std::optional<Move> previous;
    const int lower = alpha;
    std::size_t slot = 0;
    if (depth == 0)
    {
        // The cap bounds long forcing lines. Resolve mate
        // and draws above before using the emergency score.
        if (quiet_left == 0)
        {
            return Line{
                evaluate(evaluator_, position, moves), {}};
        }
        if (!in_check)
        {
            best.score =
                evaluate(evaluator_, position, moves);
            if (best.score >= beta)
            {
                return best;
            }
            alpha = std::max(alpha, best.score);
            std::erase_if(
                moves,
                [&] (Move move)
                { return !tactical(position, move); }
            );
        }
    }
    else
    {
        const auto &key = history_.back();
        const std::string_view bytes{
            reinterpret_cast<const char *>(key.data()),
            key.size()};
        slot = std::hash<std::string_view>{}(bytes) %
               table_.size();
        const auto &entry = table_[slot];
        if (entry && entry->clock == clock &&
            entry->ply == ply &&
            entry->extension_available ==
                extension_available &&
            std::ranges::equal(entry->history,
                               reversible_history(clock)))
        {
            if (!entry->line.moves.empty())
            {
                previous = entry->line.moves.front();
            }
            // Use a different-depth entry for ordering
            // only. Its score may reflect a different
            // horizon.
            if (entry->depth == depth &&
                (entry->bound == Bound::exact ||
                 (entry->bound == Bound::lower &&
                  entry->line.score >= beta) ||
                 (entry->bound == Bound::upper &&
                  entry->line.score <= alpha)))
            {
                return entry->line;
            }
        }
    }

    std::optional<PolicyLogits> policy;
    if (depth > 0 && evaluator_.model &&
        evaluator_.use_policy)
    {
        std::vector<Move> quiet;
        for (Move move : moves)
        {
            if (move != previous &&
                !tactical(position, move))
            {
                quiet.push_back(move);
            }
        }
        if (quiet.size() > 1)
        {
            policy = policy_logits(
                evaluator_, position, moves, quiet
            );
        }
    }
    std::ranges::stable_sort(
        moves,
        [&] (Move left, Move right)
        {
            const int left_priority =
                ordering_score(position, left, previous);
            const int right_priority =
                ordering_score(position, right, previous);
            if (left_priority != right_priority)
            {
                return left_priority > right_priority;
            }
            // Policy is only a tie-break among legal quiet
            // moves.
            return policy && left_priority == 0 &&
                   policy_score(*policy,
                                left,
                                position.side_to_move()) >
                       policy_score(
                           *policy,
                           right,
                           position.side_to_move()
                       );
        }
    );
    for (Move move : moves)
    {
        const auto child =
            detail::search_child(position, move);
        // The child scores from the opposite side's view.
        // Negate both its search window and its eventual
        // score.
        auto reply = negamax(child,
                             std::max(depth - 1, 0),
                             -beta,
                             -alpha,
                             ply + 1,
                             extension_available,
                             quiet_left - (depth == 0));
        if (!reply)
        {
            // An incomplete result must never enter the
            // table or replace the previously completed
            // iteration.
            return std::nullopt;
        }
        const int score = -reply->score;
        if (score > best.score)
        {
            best.score = score;
            best.moves = std::move(reply->moves);
            best.moves.insert(best.moves.begin(), move);
        }
        alpha = std::max(alpha, score);
        if (alpha >= beta)
        {
            break;
        }
    }

    if (depth > 0)
    {
        const auto context = reversible_history(clock);
        const Bound bound =
            best.score <= lower  ? Bound::upper
            : best.score >= beta ? Bound::lower
                                 : Bound::exact;
        table_[slot] =
            Entry{{context.begin(), context.end()},
                  clock,
                  depth,
                  ply,
                  extension_available,
                  bound,
                  best};
    }
    return best;
}

void Search::finish (
    SearchResult &result
) const
{
    const auto elapsed = Clock::now() - started_;
    result.nodes = nodes_;
    result.elapsed = std::chrono::duration_cast<
        std::chrono::milliseconds>(elapsed);
    const long double seconds =
        std::chrono::duration<long double>(elapsed).count();
    if (seconds > 0)
    {
        const long double rate = nodes_ / seconds;
        constexpr auto maximum =
            std::numeric_limits<std::uint64_t>::max();
        result.nodes_per_second =
            rate >= static_cast<long double>(maximum)
                ? maximum
                : static_cast<std::uint64_t>(rate);
    }
}

SearchResult Search::run (
    const Position &position
)
{
    SearchResult result;
    const auto moves = legal_moves(position);
    const auto status =
        detail::game_status(position, moves, history_);
    if (status.outcome != Outcome::ongoing)
    {
        result.termination = SearchEnd::terminal;
        result.score =
            status.outcome == Outcome::checkmate
                ? Score{ScoreKind::mate_plies, 0}
                : Score{ScoreKind::centipawns, 0};
        finish(result);
        return result;
    }

    result.best_move = moves.front();
    result.principal_variation = {*result.best_move};
    if (status.claims.threefold ||
        status.claims.fifty_moves)
    {
        result.termination = SearchEnd::claimable_draw;
        result.score = Score{ScoreKind::centipawns, 0};
        finish(result);
        return result;
    }

    const unsigned fallback_depth =
        limits_.nodes || limits_.time
            ? max_search_depth
            : default_search_depth;
    const unsigned limit =
        std::clamp(limits_.depth.value_or(fallback_depth),
                   1U,
                   max_search_depth);
    for (unsigned depth = 1; depth <= limit; ++depth)
    {
        auto line = negamax(position,
                            static_cast<int>(depth),
                            -infinity,
                            infinity,
                            0,
                            true,
                            quiescence_limit);
        if (!line)
        {
            result.termination = stop_reason_;
            break;
        }
        result.score = decode_score(line->score);
        result.depth = depth;
        result.principal_variation = std::move(line->moves);
        result.best_move =
            result.principal_variation.front();
        if (result.score->kind == ScoreKind::mate_plies &&
            static_cast<unsigned>(
                std::abs(result.score->value)
            ) <= depth)
        {
            result.termination = SearchEnd::mate_found;
            break;
        }
    }
    finish(result);
    return result;
}
} // namespace

SearchResult search (
    const GameState &game,
    const SearchLimits &limits,
    std::stop_token stop,
    const Evaluator &evaluator
)
{
    return Search(limits, stop, game.history(), evaluator)
        .run(game.position());
}
} // namespace kci
