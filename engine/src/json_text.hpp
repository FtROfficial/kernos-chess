#pragma once
#include <ostream>
#include <string_view>

namespace kci::detail
{
inline void json_string (
    std::ostream &output, std::string_view value
)
{
    constexpr std::string_view digits = "0123456789abcdef";
    output << '"';
    for (unsigned char character : value)
    {
        if (character == '"' || character == '\\')
        {
            output << '\\' << static_cast<char>(character);
        }
        else if (character < 0x20)
        {
            output << "\\u00" << digits[character >> 4]
                   << digits[character & 0x0f];
        }
        else
        {
            output << static_cast<char>(character);
        }
    }
    output << '"';
}
} // namespace kci::detail
