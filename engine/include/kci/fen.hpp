#pragma once

#include "kci/board.hpp"

namespace kci
{
// Read the six standard FEN fields and check local
// consistency. An error identifies the invalid field.
[[nodiscard]] std::variant<Position, FenError>
parse_fen (std::string_view fen);

// Write a canonical six-field FEN.
[[nodiscard]] std::string
serialise_fen (const Position &position);
} // namespace kci
