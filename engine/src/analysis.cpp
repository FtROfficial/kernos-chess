#include "kci/analysis.hpp"
#include "kci/evaluation.hpp"

namespace kci
{
AnalysisResult analyse (
    const GameState &game,
    const SearchLimits &limits,
    std::stop_token stop
)
{
    return {search(game, limits, stop),
            engine_version,
            conventional_evaluator_version,
            std::nullopt};
}
} // namespace kci
