#pragma once

#include "kci/board.hpp"

#include <memory>
#include <span>

namespace kci
{
inline constexpr std::size_t neural_features = 781;
inline constexpr std::size_t neural_hidden = 64;
inline constexpr std::size_t neural_actions = 133;

using NeuralFeatures = std::array<float, neural_features>;
using PolicyLogits = std::array<float, neural_actions>;

class NeuralModel;

// The instance is immutable and can be shared by search
// workers. An empty model selects the conventional
// evaluator.
struct Evaluator
{
    std::shared_ptr<const NeuralModel> model;
    bool use_policy = true;
    bool use_value = true;

    [[nodiscard]] std::string_view version () const;
    [[nodiscard]] std::optional<std::string_view>
    model_version () const;
};

struct ModelError
{
    std::string message;
};

[[nodiscard]] std::variant<Evaluator, ModelError>
load_evaluator (const std::string &path,
                bool use_policy = true);

// Diagnostic representation. The runtime accumulates the
// same active features without materialising this array.
[[nodiscard]] NeuralFeatures
encode_neural (const Position &position,
               std::span<const Move> legal);

[[nodiscard]] float
neural_residual (const Evaluator &evaluator,
                 const Position &position,
                 std::span<const Move> legal);

[[nodiscard]] int evaluate (const Evaluator &evaluator,
                            const Position &position,
                            std::span<const Move> legal);

// Fill only the policy entries needed by the requested
// legal moves. Supply the entire legal span for feature
// encoding.
[[nodiscard]] PolicyLogits
policy_logits (const Evaluator &evaluator,
               const Position &position,
               std::span<const Move> legal,
               std::span<const Move> ranked);

[[nodiscard]] float
policy_score (const PolicyLogits &logits,
              Move move,
              Colour active);
} // namespace kci
