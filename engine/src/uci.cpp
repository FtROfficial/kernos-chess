#include "uci.hpp"

#include "kci/analysis.hpp"
#include "protocol.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace kci::detail
{
namespace
{
ReplayResult read_position (
    std::span<const std::string_view> arguments
)
{
    std::string fen;
    std::size_t fields = 1;
    if (!arguments.empty() &&
        arguments.front() == "startpos")
    {
        fen = starting_fen;
    }
    else if (arguments.size() >= 7 &&
             arguments.front() == "fen")
    {
        fields = 7;
        for (auto field : arguments.subspan(1, 6))
        {
            if (!fen.empty())
            {
                fen += ' ';
            }
            fen += field;
        }
    }
    else
    {
        return ReplayError{
            "Expected startpos or a six-field FEN"};
    }

    auto rest = arguments.subspan(fields);
    if (!rest.empty())
    {
        if (rest.front() != "moves")
        {
            return ReplayError{
                "Expected moves after the position"};
        }
        rest = rest.subspan(1);
    }
    return replay(fen, rest);
}

struct Go
{
    SearchLimits limits;
    bool infinite = false;
};

std::optional<Go> read_go (
    std::span<const std::string_view> arguments
)
{
    Go request;
    if (arguments.size() == 1 &&
        arguments.front() == "infinite")
    {
        request.infinite = true;
        request.limits.depth = max_search_depth;
        return request;
    }
    if (arguments.size() % 2 != 0)
    {
        return std::nullopt;
    }
    for (std::size_t index = 0; index < arguments.size();
         index += 2)
    {
        const auto flag = arguments[index];
        const auto value = read_number<std::uint64_t>(
            arguments[index + 1]
        );
        if (!value)
        {
            return std::nullopt;
        }
        if (flag == "depth" && !request.limits.depth &&
            *value >= 1 && *value <= max_search_depth)
        {
            request.limits.depth =
                static_cast<unsigned>(*value);
        }
        else if (flag == "nodes" && !request.limits.nodes)
        {
            request.limits.nodes = *value;
        }
        else if (flag == "movetime" &&
                 !request.limits.time &&
                 *value <=
                     static_cast<std::uint64_t>(
                         std::chrono::milliseconds::max()
                             .count()
                     ))
        {
            request.limits.time =
                std::chrono::milliseconds(*value);
        }
        else
        {
            return std::nullopt;
        }
    }
    return request;
}

std::string info_line (
    const SearchResult &result
)
{
    std::ostringstream line;
    line << "info depth " << result.depth;
    if (result.score)
    {
        const auto score = *result.score;
        if (score.kind == ScoreKind::centipawns)
        {
            line << " score cp " << score.value;
        }
        else
        {
            // UCI uses signed moves. The search uses plies.
            const int sign = score.value < 0 ? -1 : 1;
            line << " score mate "
                 << sign *
                        ((std::abs(score.value) + 1) / 2);
        }
    }
    line << " nodes " << result.nodes << " nps "
         << result.nodes_per_second << " time "
         << result.elapsed.count();
    if (!result.principal_variation.empty())
    {
        line << " pv";
        for (Move move : result.principal_variation)
        {
            line << ' ' << coordinate_move(move);
        }
    }
    return line.str();
}

class Uci
{
  public:
    explicit Uci (
        std::ostream &output
    )
        : output_(output),
          game_(std::get<GameState>(replay(starting_fen,
                                           {})))
    {
    }

    void run (std::istream &input);

  private:
    void send (std::string_view line);
    void begin (Go request);
    void set_option (
        std::span<const std::string_view> arguments
    );
    void stop ();

    std::ostream &output_;
    GameState game_;
    Evaluator evaluator_;
    std::mutex output_mutex_;
    std::atomic<bool> active_{false};
    // Declared last so the worker joins before its state is
    // destroyed.
    std::jthread worker_;
};

void Uci::send (
    std::string_view line
)
{
    const std::scoped_lock lock(output_mutex_);
    output_ << line << std::endl;
}

void Uci::begin (
    Go request
)
{
    if (active_)
    {
        send("info string A search is already running");
        return;
    }
    if (worker_.joinable())
    {
        worker_.join();
    }
    active_ = true;
    // Give the worker its own immutable root snapshot. The
    // reader stays available for isready, stop and quit.
    worker_ = std::jthread(
        [this,
         game = game_,
         evaluator = evaluator_,
         request] (std::stop_token token)
        {
            const auto result = search(
                game, request.limits, token, evaluator
            );
            if (request.infinite && !token.stop_requested())
            {
                // A mate, terminal root or safety depth cap
                // can finish computation before the GUI
                // sends stop.
                std::mutex wait_mutex;
                std::condition_variable_any stopped;
                std::unique_lock lock(wait_mutex);
                stopped.wait(lock,
                             token,
                             [] { return false; });
            }
            const std::scoped_lock lock(output_mutex_);
            active_ = false;
            output_
                << info_line(result) << '\n'
                << "bestmove "
                << (result.best_move
                        ? coordinate_move(*result.best_move)
                        : "0000")
                << std::endl;
        }
    );
}

void Uci::stop ()
{
    if (worker_.joinable())
    {
        worker_.request_stop();
        worker_.join();
    }
}

void Uci::set_option (
    std::span<const std::string_view> arguments
)
{
    if (arguments.size() < 3 || arguments[0] != "name" ||
        arguments[2] != "value")
    {
        send("info string Invalid engine option");
        return;
    }
    if (arguments[1] == "EvalFile")
    {
        Evaluator replacement{nullptr,
                              evaluator_.use_policy};
        if (arguments.size() > 3 &&
            arguments[3] != "<empty>")
        {
            // Keep the original spacing within a path.
            const auto *begin = arguments[3].data();
            const auto *end = arguments.back().data() +
                              arguments.back().size();
            auto loaded =
                load_evaluator(std::string(begin, end),
                               evaluator_.use_policy);
            if (const auto *error =
                    std::get_if<ModelError>(&loaded))
            {
                send("info string Model rejected: " +
                     error->message);
                return;
            }
            replacement =
                std::get<Evaluator>(std::move(loaded));
        }
        stop();
        evaluator_ = std::move(replacement);
    }
    else if (arguments[1] == "UsePolicy" &&
             arguments.size() == 4 &&
             (arguments[3] == "true" ||
              arguments[3] == "false"))
    {
        stop();
        evaluator_.use_policy = arguments[3] == "true";
    }
    else
    {
        send("info string Invalid engine option");
        return;
    }
    std::string report = "info string Evaluator ";
    report += evaluator_.version();
    if (const auto model = evaluator_.model_version())
    {
        report += " model ";
        report += *model;
    }
    send(report);
}

void Uci::run (
    std::istream &input
)
{
    std::string line;
    while (std::getline(input, line))
    {
        const auto tokens = words(line);
        if (tokens.empty())
        {
            continue;
        }
        const auto arguments = std::span{tokens}.subspan(1);
        const auto command = tokens.front();
        if (command == "uci")
        {
            send("id name Kernos Chess Intelligence " +
                 std::string(engine_version) +
                 "\nid author O: MD\n"
                 "option name EvalFile type string default "
                 "<empty>\n"
                 "option name UsePolicy type check default "
                 "true\nuciok");
        }
        else if (command == "isready")
        {
            send("readyok");
        }
        else if (command == "setoption")
        {
            set_option(arguments);
        }
        else if (command == "position")
        {
            auto replacement = read_position(arguments);
            if (const auto *error =
                    std::get_if<ReplayError>(&replacement))
            {
                send("info string " + error->message);
                continue;
            }
            stop();
            game_ =
                std::get<GameState>(std::move(replacement));
        }
        else if (command == "ucinewgame")
        {
            stop();
            game_ = std::get<GameState>(replay(starting_fen,
                                               {}));
        }
        else if (command == "go")
        {
            if (const auto request = read_go(arguments))
            {
                begin(*request);
            }
            else
            {
                send("info string Invalid or unsupported "
                     "go limits");
            }
        }
        else if (command == "stop")
        {
            stop();
        }
        else if (command == "quit")
        {
            break;
        }
    }
    stop();
}
} // namespace

void run_uci (
    std::istream &input, std::ostream &output
)
{
    Uci(output).run(input);
}
} // namespace kci::detail
