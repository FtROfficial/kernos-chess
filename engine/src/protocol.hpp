#pragma once

#include "kci/game.hpp"

#include <charconv>
#include <string>

namespace kci::detail
{
inline constexpr std::string_view starting_fen =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - "
    "0 1";

enum class ReplayErrorKind
{
    invalid_position,
    invalid_fen,
    invalid_move
};

struct ReplayError
{
    std::string message;
    ReplayErrorKind kind =
        ReplayErrorKind::invalid_position;
};

using ReplayResult = std::variant<GameState, ReplayError>;

std::vector<std::string_view> words (std::string_view line);
ReplayResult
replay (std::string_view fen,
        std::span<const std::string_view> moves);
std::string coordinate_move (Move move);

template <typename Integer>
std::optional<Integer> read_number (
    std::string_view text
)
{
    if (text.empty())
    {
        return std::nullopt;
    }
    Integer value{};
    const auto end = text.data() + text.size();
    const auto parsed =
        std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
    {
        return std::nullopt;
    }
    return value;
}
} // namespace kci::detail
