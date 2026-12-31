#include "analysis_cli.hpp"

#include "kci/analysis.hpp"
#include "protocol.hpp"

#include <ostream>

namespace kci::detail
{
namespace
{
struct Request
{
    std::string_view fen;
    std::vector<std::string_view> moves;
    SearchLimits limits;
};

std::optional<Request> read_request (
    std::span<char *> arguments
)
{
    Request request;
    for (std::size_t index = 0; index < arguments.size();)
    {
        const std::string_view flag = arguments[index++];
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

    if (request.fen.empty())
    {
        return std::nullopt;
    }
    return request;
}

void json_string (
    std::ostream &output, std::string_view value
)
{
    constexpr std::string_view digits = "0123456789abcdef";
    output << '"';
    for (unsigned char character : value)
    {
        if (character == '"' || character == '\\')
        {
            output << '\\' << static_cast<char>(character);
        }
        else if (character < 0x20)
        {
            output << "\\u00" << digits[character >> 4]
                   << digits[character & 0x0f];
        }
        else
        {
            output << static_cast<char>(character);
        }
    }
    output << '"';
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
} // namespace

int run_analysis_cli (
    std::span<char *> arguments,
    std::ostream &output,
    std::ostream &errors
)
{
    const auto request = read_request(arguments);
    if (!request)
    {
        write_error(
            errors,
            "invalid_arguments",
            "Usage: kci analyse --fen '<FEN>' [--depth N] "
            "[--nodes N] [--movetime MS] [--moves MOVE ...]"
        );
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

    write_result(output,
                 analyse(std::get<GameState>(game),
                         request->limits));
    return 0;
}
} // namespace kci::detail
