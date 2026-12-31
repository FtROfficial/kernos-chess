#pragma once

#include "kci/board.hpp"

#include <span>
#include <vector>

namespace kci
{
// A compact, exact identity for the rule of repetition.
// The clocks are independent of which moves are available.
using RepetitionKey = std::array<std::uint8_t, 67>;

enum class Outcome
{
    ongoing,
    checkmate,
    stalemate,
    insufficient_material,
    fivefold_repetition,
    seventy_five_moves
};

struct DrawClaims
{
    bool threefold = false;
    bool fifty_moves = false;
};

struct GameStatus
{
    Outcome outcome = Outcome::ongoing;
    DrawClaims claims;
};

class GameState
{
  public:
    explicit GameState (Position initial);

    [[nodiscard]] const Position &position () const;
    [[nodiscard]] std::span<const RepetitionKey>
    history () const;
    [[nodiscard]] GameStatus status () const;

    // Replay a checked move and retain its repetition
    // identity. Callers may inspect status separately from
    // move legality.
    bool play (Move move);
    [[nodiscard]] std::optional<DrawClaims>
    claims_after (Move move) const;

  private:
    Position position_;
    std::vector<RepetitionKey> history_;
};
} // namespace kci
