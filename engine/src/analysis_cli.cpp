#include "analysis_cli.hpp"
#include "json_text.hpp"

#include "kci/analysis.hpp"
#include "kci/evaluation.hpp"
#include "kci/fen.hpp"
#include "kci/movegen.hpp"
#include "protocol.hpp"

#include <iomanip>
#include <ostream>
#include <utility>

namespace kci::detail
{
namespace
{
struct Request
{
    std::string_view fen;
    std::vector<std::string_view> moves;
    SearchLimits limits;
    std::string_view model;
    bool value_only = false;
    bool policy_only = false;
};

std::optional<Request> read_request (
    std::span<char *> arguments
)
{
    Request request;
    for (std::size_t index = 0; index < arguments.size();)
    {
        const std::string_view flag = arguments[index++];
        if (flag == "--value-only" && !request.value_only)
        {
            request.value_only = true;
            continue;
        }
        if (flag == "--policy-only" && !request.policy_only)
        {
            request.policy_only = true;
            continue;
        }
        if (index == arguments.size())
        {
            return std::nullopt;
        }
        if (flag == "--moves")
        {
            // Moves are the final arguments, as in UCI's
            // position command. Replay validates each
            // token.
            for (auto *move : arguments.subspan(index))
            {
                request.moves.emplace_back(move);
            }
            break;
        }

        const std::string_view value = arguments[index++];
        if (flag == "--fen" && request.fen.empty() &&
            !value.empty())
        {
            request.fen = value;
            continue;
        }
        if (flag == "--model" && request.model.empty() &&
            !value.empty())
        {
            request.model = value;
            continue;
        }
        const auto number =
            read_number<std::uint64_t>(value);
        if (!number)
        {
            return std::nullopt;
        }
        if (flag == "--depth" && !request.limits.depth &&
            *number >= 1 && *number <= max_search_depth)
        {
            request.limits.depth =
                static_cast<unsigned>(*number);
        }
        else if (flag == "--nodes" && !request.limits.nodes)
        {
            request.limits.nodes = *number;
        }
        else if (flag == "--movetime" &&
                 !request.limits.time &&
                 *number <=
                     static_cast<std::uint64_t>(
                         std::chrono::milliseconds::max()
                             .count()
                     ))
        {
            request.limits.time =
                std::chrono::milliseconds(*number);
        }
        else
        {
            return std::nullopt;
        }
    }

    if (request.fen.empty() ||
        ((request.value_only || request.policy_only) &&
         request.model.empty()) ||
        (request.value_only && request.policy_only))
    {
        return std::nullopt;
    }
    return request;
}

std::string_view reason_name (
    SearchEnd reason
)
{
    switch (reason)
    {
    case SearchEnd::depth_limit:
        return "depth_limit";
    case SearchEnd::node_limit:
        return "node_limit";
    case SearchEnd::time_limit:
        return "time_limit";
    case SearchEnd::cancelled:
        return "cancelled";
    case SearchEnd::terminal:
        return "terminal";
    case SearchEnd::claimable_draw:
        return "claimable_draw";
    case SearchEnd::mate_found:
        return "mate_found";
    }
    return "unknown";
}

std::string_view error_name (
    ReplayErrorKind kind
)
{
    switch (kind)
    {
    case ReplayErrorKind::invalid_fen:
        return "invalid_fen";
    case ReplayErrorKind::invalid_move:
        return "invalid_move";
    case ReplayErrorKind::invalid_position:
        return "invalid_position";
    }
    return "invalid_position";
}

void write_error (
    std::ostream &errors,
    std::string_view code,
    std::string_view message
)
{
    errors << "{\"schema_version\":"
           << analysis_schema_version
           << ",\"error\":{\"code\":";
    json_string(errors, code);
    errors << ",\"message\":";
    json_string(errors, message);
    errors << "}}\n";
}

void write_result (
    std::ostream &output, const AnalysisResult &analysis
)
{
    const auto &search = analysis.search;
    output << "{\"schema_version\":"
           << analysis_schema_version
           << ",\"engine_version\":";
    json_string(output, analysis.engine_version);
    output << ",\"evaluator_version\":";
    json_string(output, analysis.evaluator_version);
    output << ",\"model_version\":";
    if (analysis.model_version)
    {
        json_string(output, *analysis.model_version);
    }
    else
    {
        output << "null";
    }

    output << ",\"best_move\":";
    if (search.best_move)
    {
        json_string(output,
                    coordinate_move(*search.best_move));
    }
    else
    {
        output << "null";
    }

    output << ",\"principal_variation\":[";
    std::string_view separator;
    for (Move move : search.principal_variation)
    {
        output << separator;
        json_string(output, coordinate_move(move));
        separator = ",";
    }
    output << "],\"score\":";
    if (search.score)
    {
        const auto score = *search.score;
        output << "{\"perspective\":\"root_side_to_move\","
                  "\"kind\":";
        json_string(output,
                    score.kind == ScoreKind::centipawns
                        ? "centipawns"
                        : "mate_plies");
        output << ",\"value\":" << score.value << '}';
    }
    else
    {
        output << "null";
    }
    output << ",\"depth\":" << search.depth
           << ",\"nodes\":" << search.nodes
           << ",\"nps\":" << search.nodes_per_second
           << ",\"elapsed_ms\":" << search.elapsed.count()
           << ",\"termination_reason\":";
    json_string(output, reason_name(search.termination));
    output << "}\n";
}
void write_evaluation (
    std::ostream &output,
    const GameState &game,
    const Evaluator &evaluator
)
{
    const auto &position = game.position();
    const auto legal = legal_moves(position);
    const auto features = encode_neural(position, legal);
    const auto policy =
        policy_logits(evaluator, position, legal, legal);
    output << std::setprecision(
        std::numeric_limits<float>::max_digits10
    );
    output << "{\"schema_version\":1,\"fen\":";
    json_string(output, serialise_fen(position));
    const auto status = game.status();
    const char *result = "*";
    if (status.outcome == Outcome::checkmate)
    {
        result = position.side_to_move() == Colour::white
                     ? "0-1"
                     : "1-0";
    }
    else if (status.outcome != Outcome::ongoing ||
             status.claims.threefold ||
             status.claims.fifty_moves)
    {
        result = "1/2-1/2";
    }
    output << ",\"game_result\":";
    json_string(output, result);
    output << ",\"evaluator_version\":";
    json_string(output, evaluator.version());
    output << ",\"model_version\":";
    if (const auto model = evaluator.model_version())
    {
        json_string(output, *model);
    }
    else
    {
        output << "null";
    }
    output << ",\"centipawns\":"
           << evaluate(evaluator, position, legal)
           << ",\"conventional_cp\":"
           << evaluate_conventional(position)
           << ",\"residual\":"
           << neural_residual(evaluator, position, legal)
           << ",\"features\":[";
    std::string_view separator;
    for (std::size_t index = 0; index < features.size();
         ++index)
    {
        if (features[index] != 0)
        {
            output << separator << '[' << index << ','
                   << features[index] << ']';
            separator = ",";
        }
    }
    output << "],\"moves\":{";
    separator = {};
    for (Move move : legal)
    {
        output << separator;
        json_string(output, coordinate_move(move));
        output << ':'
               << policy_score(policy,
                               move,
                               position.side_to_move());
        separator = ",";
    }
    output << "}}\n";
}
} // namespace

int run_analysis_cli (
    std::span<char *> arguments,
    std::ostream &output,
    std::ostream &errors,
    bool evaluation_only
)
{
    const auto request = read_request(arguments);
    if (!request ||
        (evaluation_only &&
         (request->limits.depth || request->limits.nodes ||
          request->limits.time)))
    {
        write_error(errors,
                    "invalid_arguments",
                    "Usage: kci analyse|evaluate --fen "
                    "'<FEN>' [--model PATH] "
                    "[--value-only|--policy-only] "
                    "[--moves MOVE ...]. "
                    "Analyse also accepts search limits.");
        return 2;
    }

    const auto game = replay(request->fen, request->moves);
    if (const auto *error = std::get_if<ReplayError>(&game))
    {
        write_error(errors,
                    error_name(error->kind),
                    error->message);
        return 1;
    }

    Evaluator evaluator;
    if (!request->model.empty())
    {
        auto loaded =
            load_evaluator(std::string(request->model),
                           !request->value_only);
        if (const auto *error =
                std::get_if<ModelError>(&loaded))
        {
            write_error(errors,
                        "invalid_model",
                        error->message);
            return 1;
        }
        evaluator = std::get<Evaluator>(std::move(loaded));
        evaluator.use_value = !request->policy_only;
    }
    const auto &root = std::get<GameState>(game);
    if (evaluation_only)
    {
        write_evaluation(output, root, evaluator);
    }
    else
    {
        write_result(
            output,
            analyse(root, request->limits, {}, evaluator)
        );
    }
    return 0;
}
} // namespace kci::detail
