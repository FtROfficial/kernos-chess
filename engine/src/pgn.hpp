#pragma once

#include <iosfwd>

namespace kci::detail
{
// One JSON record per detected game, followed by totals.
int import_pgn (std::istream &input,
                std::ostream &output,
                std::ostream &errors);
} // namespace kci::detail
