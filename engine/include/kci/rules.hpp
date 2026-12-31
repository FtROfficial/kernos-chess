#pragma once

#include "kci/board.hpp"

namespace kci
{
[[nodiscard]] bool is_in_check (const Position &position,
                                Colour colour);
}
