#pragma once

#include "kci/board.hpp"

namespace kci
{
inline constexpr std::string_view
    conventional_evaluator_version = "conventional-1";

// Static centipawns from the active colour's point of view.
// Search handles game outcomes and mate distance
// separately.
[[nodiscard]] int
evaluate_conventional (const Position &position);
} // namespace kci
