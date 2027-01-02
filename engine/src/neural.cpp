#include "kci/neural.hpp"

#include "geometry.hpp"
#include "kci/evaluation.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <utility>
#include <vector>

namespace kci
{
namespace
{
constexpr std::string_view magic = "KCIHM001";
constexpr std::size_t id_size = 64;
constexpr std::size_t offset_checksum = magic.size();
constexpr std::size_t offset_id = offset_checksum + 4;
constexpr std::size_t offset_weights = offset_id + id_size;
constexpr std::size_t weights_count =
    neural_features * neural_hidden + neural_hidden +
    neural_hidden + 1 + neural_actions * neural_hidden +
    neural_actions;
constexpr std::size_t file_size =
    offset_weights + weights_count * 4;
constexpr float maximum_weight = 32.0F;
constexpr unsigned side_feature = 768;
constexpr unsigned en_passant_feature = 772;
constexpr unsigned halfmove_feature = 780;
using Hidden = std::array<float, neural_hidden>;

std::uint32_t read_u32 (
    const unsigned char *bytes
)
{
    std::uint32_t value = 0;
    for (unsigned index = 0; index < 4; ++index)
    {
        value |= static_cast<std::uint32_t>(bytes[index])
                 << (index * 8);
    }
    return value;
}

// IEEE CRC-32 detects incomplete or damaged local exports.
// The registry records a separate SHA-256 content identity.
std::uint32_t crc32 (
    std::span<const unsigned char> bytes
)
{
    std::uint32_t crc = 0xffffffffU;
    for (auto byte : bytes)
    {
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit)
        {
            const auto mask = 0U - (crc & 1U);
            crc = (crc >> 1) ^ (0xedb88320U & mask);
        }
    }
    return ~crc;
}

unsigned oriented (
    Square square, Colour active
)
{
    return static_cast<unsigned>(active == Colour::white
                                     ? square
                                     : square ^ 56);
}

std::array<unsigned, 3> action_indices (
    Move move, Colour active
)
{
    const unsigned promotion =
        move.promotion == PieceType::empty
            ? 0
            : static_cast<unsigned>(move.promotion) - 1;
    return {oriented(move.from, active),
            64 + oriented(move.to, active),
            128 + promotion};
}

template <class Consume>
void for_features (
    const Position &position,
    std::span<const Move> legal,
    Consume consume
)
{
    const auto active = position.side_to_move();
    for (Square square = 0; square < 64; ++square)
    {
        const auto piece = position.piece_at(square);
        if (piece.type != PieceType::empty)
        {
            const auto plane =
                static_cast<unsigned>(piece.type) - 1 +
                (piece.colour == active ? 0 : 6);
            consume(plane * 64 + oriented(square, active),
                    1.0F);
        }
    }
    for (auto colour : {active, opposite(active)})
    {
        const unsigned offset = colour == active ? 0 : 2;
        if (position.can_castle(colour,
                                CastleSide::kingside))
        {
            consume(side_feature + offset, 1.0F);
        }
        if (position.can_castle(colour,
                                CastleSide::queenside))
        {
            consume(side_feature + offset + 1, 1.0F);
        }
    }
    const auto target = position.en_passant_target();
    if (target &&
        std::ranges::any_of(
            legal,
            [&] (Move move)
            {
                return move.to == *target &&
                       position.piece_at(move.from).type ==
                           PieceType::pawn &&
                       detail::file_of(move.from) !=
                           detail::file_of(move.to);
            }
        ))
    {
        // Match repetition identity. A pinned pawn or an
        // uncapturable FEN target contributes no feature.
        consume(en_passant_feature +
                    detail::file_of(*target),
                1.0F);
    }
    const auto clock =
        std::min<std::uint64_t>(position.halfmove_clock(),
                                100);
    if (clock)
    {
        consume(halfmove_feature,
                static_cast<float>(clock) / 100.0F);
    }
}

float dot (
    const Hidden &hidden, const float *weights, float bias
)
{
    float result = bias;
    for (std::size_t index = 0; index < hidden.size();
         ++index)
    {
        result += hidden[index] * weights[index];
    }
    return result;
}
} // namespace

class NeuralModel
{
  public:
    std::string id;
    std::array<float, weights_count> weights{};

    Hidden activate (
        const Position &position,
        std::span<const Move> legal
    ) const
    {
        const auto *bias = weights.data() +
                           neural_features * neural_hidden;
        Hidden hidden{};
        std::copy_n(bias, hidden.size(), hidden.begin());
        // Feature-major weights make each active row
        // contiguous.
        for_features(position,
                     legal,
                     [&] (unsigned feature, float value)
                     {
                         const auto *row =
                             weights.data() +
                             feature * neural_hidden;
                         for (std::size_t column = 0;
                              column < hidden.size();
                              ++column)
                         {
                             hidden[column] +=
                                 row[column] * value;
                         }
                     });
        for (auto &item : hidden)
        {
            item = std::max(item, 0.0F);
        }
        return hidden;
    }

    float value (
        const Hidden &hidden
    ) const
    {
        const auto *row =
            weights.data() +
            (neural_features + 1) * neural_hidden;
        return dot(hidden, row, row[neural_hidden]);
    }

    float policy (
        const Hidden &hidden, unsigned action
    ) const
    {
        const auto *rows =
            weights.data() +
            (neural_features + 2) * neural_hidden + 1;
        const auto *bias =
            rows + neural_actions * neural_hidden;
        return dot(hidden,
                   rows + action * neural_hidden,
                   bias[action]);
    }
};

std::string_view Evaluator::version () const
{
    if (!model)
    {
        return conventional_evaluator_version;
    }
    if (!use_value)
    {
        return "hybrid-policy-1";
    }
    return use_policy ? "hybrid-value-policy-1"
                      : "hybrid-value-1";
}

std::optional<std::string_view>
Evaluator::model_version () const
{
    if (model)
    {
        return model->id;
    }
    return std::nullopt;
}

std::variant<Evaluator, ModelError> load_evaluator (
    const std::string &path, bool use_policy
)
{
    static_assert(sizeof(float) == 4 &&
                  std::numeric_limits<float>::is_iec559);
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return ModelError{"Could not open model file"};
    }
    // Read at most one model. Reject oversized inputs
    // without allocating based on untrusted dimensions.
    std::vector<unsigned char> bytes(file_size);
    if (!input.read(reinterpret_cast<char *>(bytes.data()),
                    bytes.size()) ||
        input.peek() != std::char_traits<char>::eof() ||
        input.bad())
    {
        return ModelError{"Invalid model file length"};
    }
    if (!std::equal(magic.begin(),
                    magic.end(),
                    bytes.begin()) ||
        crc32(std::span{bytes}.subspan(offset_id)) !=
            read_u32(bytes.data() + offset_checksum))
    {
        return ModelError{
            "Invalid model format or checksum"};
    }
    auto model = std::make_shared<NeuralModel>();
    model->id.assign(reinterpret_cast<const char *>(
                         bytes.data() + offset_id
                     ),
                     id_size);
    if (model->id.find_first_not_of("0123456789abcdef") !=
        std::string::npos)
    {
        return ModelError{"Invalid model identity"};
    }
    for (std::size_t index = 0; index < weights_count;
         ++index)
    {
        const auto bits =
            read_u32(bytes.data() + offset_weights +
                     index * 4);
        const float weight = std::bit_cast<float>(bits);
        if (!std::isfinite(weight) ||
            std::abs(weight) > maximum_weight)
        {
            return ModelError{"Model weight is outside its "
                              "supported finite range"};
        }
        model->weights[index] = weight;
    }
    return Evaluator{std::move(model), use_policy};
}

NeuralFeatures encode_neural (
    const Position &position, std::span<const Move> legal
)
{
    NeuralFeatures features{};
    for_features(position,
                 legal,
                 [&] (unsigned index, float value)
                 { features[index] = value; });
    return features;
}

float neural_residual (
    const Evaluator &evaluator,
    const Position &position,
    std::span<const Move> legal
)
{
    return evaluator.model && evaluator.use_value
               ? evaluator.model->value(
                     evaluator.model->activate(position,
                                               legal)
                 )
               : 0.0F;
}

int evaluate (
    const Evaluator &evaluator,
    const Position &position,
    std::span<const Move> legal
)
{
    const int baseline = evaluate_conventional(position);
    if (!evaluator.model || !evaluator.use_value)
    {
        return baseline;
    }
    const auto residual = std::clamp(
        neural_residual(evaluator, position, legal),
        -1.0F,
        1.0F
    );
    return baseline + static_cast<int>(
                          std::lround(residual * 1000.0F)
                      );
}

PolicyLogits policy_logits (
    const Evaluator &evaluator,
    const Position &position,
    std::span<const Move> legal,
    std::span<const Move> ranked
)
{
    PolicyLogits result{};
    if (!evaluator.model || !evaluator.use_policy ||
        ranked.empty())
    {
        return result;
    }
    const auto hidden =
        evaluator.model->activate(position, legal);
    std::array<bool, neural_actions> computed{};
    for (Move move : ranked)
    {
        for (unsigned action :
             action_indices(move, position.side_to_move()))
        {
            if (!computed[action])
            {
                result[action] =
                    evaluator.model->policy(hidden, action);
                computed[action] = true;
            }
        }
    }
    return result;
}

float policy_score (
    const PolicyLogits &logits, Move move, Colour active
)
{
    const auto indices = action_indices(move, active);
    return logits[indices[0]] + logits[indices[1]] +
           logits[indices[2]];
}
} // namespace kci
