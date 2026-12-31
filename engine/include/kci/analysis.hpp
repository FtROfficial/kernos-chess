#pragma once

#include "kci/search.hpp"

namespace kci
{
inline constexpr unsigned analysis_schema_version = 1;
inline constexpr std::string_view engine_version =
    "0.0.1-D";

struct AnalysisResult
{
    SearchResult search;
    std::string_view engine_version;
    std::string_view evaluator_version;
    std::optional<std::string_view> model_version;
};

// Stable analysis result for native callers. Protocol
// adapters serialise the same units and termination reason.
[[nodiscard]] AnalysisResult
analyse (const GameState &game,
         const SearchLimits &limits = {},
         std::stop_token stop = {});
} // namespace kci
