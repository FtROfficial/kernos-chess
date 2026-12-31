#pragma once
#include "kci/movegen.hpp"

namespace kci::detail
{
// Use only with a move already generated for this exact
// position. Search needs the halfmove clock for draws. The
// fullmove number is presentation metadata, so it is kept.
Position search_child (const Position &position, Move move);
} // namespace kci::detail
