#pragma once

#include <iosfwd>
#include <span>

namespace kci::detail
{
int run_analysis_cli (std::span<char *> arguments,
                      std::ostream &output,
                      std::ostream &errors,
                      bool evaluation_only = false);
}
