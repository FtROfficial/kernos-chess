#include "kci/analysis.hpp"

namespace kci
{
AnalysisResult analyse (
    const GameState &game,
    const SearchLimits &limits,
    std::stop_token stop,
    const Evaluator &evaluator
)
{
    const auto model = evaluator.model_version();
    return {search(game, limits, stop, evaluator),
            engine_version,
            evaluator.version(),
            model ? std::optional{std::string(*model)}
                  : std::nullopt};
}
} // namespace kci
