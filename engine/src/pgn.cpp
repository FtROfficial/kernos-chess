#include "pgn.hpp"

#include "json_text.hpp"
#include "kci/fen.hpp"
#include "pgn_san.hpp"
#include "protocol.hpp"

#include <array>
#include <cctype>
#include <istream>
#include <map>
#include <utility>

namespace kci::detail
{
namespace
{
constexpr std::size_t input_limit = 16 * 1024 * 1024;
constexpr unsigned variation_limit = 64;
constexpr unsigned schema_version = 1;

struct Location
{
    unsigned line = 1;
    unsigned column = 1;
};

enum class Kind
{
    end,
    left_tag,
    right_tag,
    quoted,
    move_number,
    word,
    comment,
    nag,
    left_line,
    right_line,
    invalid
};

struct Token
{
    Kind kind;
    std::string text;
    Location location;
};

bool space (
    char character
)
{
    return std::isspace(
               static_cast<unsigned char>(character)
           ) != 0;
}

bool digit (
    char character
)
{
    return character >= '0' && character <= '9';
}

bool valid_utf8 (
    std::string_view input
)
{
    while (!input.empty())
    {
        const auto first =
            static_cast<unsigned char>(input.front());
        input.remove_prefix(1);
        if (first < 0x80)
        {
            continue;
        }
        const unsigned length = first < 0xe0   ? 1
                                : first < 0xf0 ? 2
                                               : 3;
        if (first < 0xc2 || first > 0xf4 ||
            input.size() < length)
        {
            return false;
        }
        unsigned point = first & (0x7fU >> (length + 1));
        for (unsigned index = 0; index < length; ++index)
        {
            const auto byte =
                static_cast<unsigned char>(input[index]);
            if ((byte & 0xc0) != 0x80)
            {
                return false;
            }
            point = (point << 6) | (byte & 0x3f);
        }
        constexpr std::array minimum{
            0U, 0x80U, 0x800U, 0x10000U};
        if (point < minimum[length] || point > 0x10ffff ||
            (point >= 0xd800 && point <= 0xdfff))
        {
            return false;
        }
        input.remove_prefix(length);
    }
    return true;
}

std::string latin1_to_utf8 (
    std::string_view input
)
{
    std::string result;
    result.reserve(input.size());
    for (unsigned char character : input)
    {
        if (character >= 0x80)
        {
            result +=
                static_cast<char>(0xc0 | (character >> 6));
            character = 0x80 | (character & 0x3f);
        }
        result += static_cast<char>(character);
    }
    return result;
}

class Lexer
{
  public:
    explicit Lexer (
        std::string_view input
    )
        : input_(input)
    {
    }
    Token next ();

  private:
    char peek () const
    {
        return input_.empty() ? '\0' : input_.front();
    }
    char take ();
    Token comment (Location start, char terminator);
    Token quoted (Location start);
    std::string_view input_;
    Location location_;
};

char Lexer::take ()
{
    const char character = input_.front();
    input_.remove_prefix(1);
    if (character == '\n')
    {
        ++location_.line;
        location_.column = 1;
    }
    else
    {
        ++location_.column;
    }
    return character;
}

Token Lexer::comment (
    Location start, char terminator
)
{
    const bool unfinished_brace =
        terminator == '}' &&
        input_.find('}') == std::string_view::npos;
    std::string text;
    while (!input_.empty() && peek() != terminator)
    {
        // A header at a blank-line boundary is a recovery
        // point for a missing brace. A balanced comment can
        // otherwise contain brackets and movetext freely.
        if (unfinished_brace && location_.column == 1 &&
            input_.starts_with("[Event ") &&
            (text.ends_with("\n\n") ||
             text.ends_with("\r\n\r\n")))
        {
            return {Kind::invalid,
                    "Unterminated brace comment",
                    start};
        }
        text += take();
    }
    if (terminator == '}' && input_.empty())
    {
        return {Kind::invalid,
                "Unterminated brace comment",
                start};
    }
    if (!input_.empty() && terminator == '}')
    {
        take();
    }
    return {Kind::comment, std::move(text), start};
}

Token Lexer::quoted (
    Location start
)
{
    std::string text;
    while (!input_.empty() && peek() != '\n')
    {
        const char character = take();
        if (character == '"')
        {
            return {Kind::quoted, std::move(text), start};
        }
        if (character == '\\')
        {
            if (peek() != '"' && peek() != '\\')
            {
                return {Kind::invalid,
                        "Invalid tag escape",
                        start};
            }
            text += take();
        }
        else
        {
            text += character;
        }
    }
    return {Kind::invalid, "Unterminated tag value", start};
}

Token Lexer::next ()
{
    for (;;)
    {
        while (!input_.empty() && space(peek()))
        {
            take();
        }
        if (input_.empty())
        {
            return {Kind::end, {}, location_};
        }
        // The PGN escape mechanism applies in column one.
        if (peek() != '%' || location_.column != 1)
        {
            break;
        }
        comment(location_, '\n');
    }

    const auto start = location_;
    const char first = take();
    switch (first)
    {
    case '[':
        return {Kind::left_tag, {}, start};
    case ']':
        return {Kind::right_tag, {}, start};
    case '(':
        return {Kind::left_line, {}, start};
    case ')':
        return {Kind::right_line, {}, start};
    case '{':
        return comment(start, '}');
    case ';':
        return comment(start, '\n');
    case '"':
        return quoted(start);
    case '$':
    {
        std::string number;
        while (digit(peek()))
        {
            number += take();
        }
        return {Kind::nag, std::move(number), start};
    }
    default:
        break;
    }
    if (first == '.')
    {
        while (peek() == '.')
        {
            take();
        }
        return {Kind::move_number, {}, start};
    }
    std::string text(1, first);
    if (digit(first))
    {
        while (digit(peek()))
        {
            text += take();
        }
        if (peek() == '.')
        {
            do
            {
                take();
            } while (peek() == '.');
            return {
                Kind::move_number, std::move(text), start};
        }
    }
    if (digit(first) && (input_.empty() || space(peek())))
    {
        return {Kind::move_number, std::move(text), start};
    }
    constexpr std::string_view delimiters = "[](){};$\"";
    while (!input_.empty() && !space(peek()) &&
           delimiters.find(peek()) ==
               std::string_view::npos)
    {
        text += take();
    }
    return {Kind::word, std::move(text), start};
}

struct Node
{
    std::string san;
    std::string move;
    std::string fen;
    RepetitionKey key;
    std::vector<std::string> comments;
    std::vector<unsigned> nags;
    std::vector<std::string> clocks;
    std::vector<std::vector<Node>> variations;
};

struct Game
{
    std::map<std::string, std::string> tags;
    std::string result;
    std::string initial_fen;
    RepetitionKey initial_key;
    std::vector<std::string> comments;
    std::vector<Node> line;
};

struct Failure
{
    Location location;
    std::string reason;
    bool at_boundary = false;
};

bool result_marker (
    std::string_view value
)
{
    return value == "1-0" || value == "0-1" ||
           value == "1/2-1/2" || value == "*";
}

void preserve_comment (
    Node &node, const std::string &comment
)
{
    node.comments.push_back(comment);
    constexpr std::string_view prefix = "[%clk ";
    for (std::size_t offset = 0;
         (offset = comment.find(prefix, offset)) !=
         std::string::npos;)
    {
        offset += prefix.size();
        const auto end = comment.find(']', offset);
        if (end == std::string::npos)
        {
            break;
        }
        node.clocks.push_back(comment.substr(offset,
                                             end - offset));
        offset = end + 1;
    }
}

class Parser
{
  public:
    explicit Parser (
        std::string_view input
    )
        : lexer_(input), token_(lexer_.next())
    {
    }
    bool finished () const
    {
        return token_.kind == Kind::end;
    }
    Game read_game ();
    void recover ();

  private:
    Token pop ()
    {
        return std::exchange(token_, lexer_.next());
    }
    [[noreturn]] void fail (
        std::string reason
    ) const
    {
        throw Failure{token_.location, std::move(reason)};
    }
    std::vector<Node> read_line (GameState game,
                                 Game &record,
                                 unsigned depth);
    Lexer lexer_;
    Token token_;
};

Game Parser::read_game ()
{
    Game record;
    while (token_.kind == Kind::comment)
    {
        record.comments.push_back(pop().text);
    }
    while (token_.kind == Kind::left_tag)
    {
        pop();
        if (token_.kind != Kind::word)
        {
            fail("Expected a tag name");
        }
        auto name = pop().text;
        if (token_.kind != Kind::quoted)
        {
            fail(token_.kind == Kind::invalid
                     ? token_.text
                     : "Expected a quoted tag value");
        }
        if (!record.tags
                 .emplace(std::move(name), pop().text)
                 .second)
        {
            fail("Duplicate tag");
        }
        if (token_.kind != Kind::right_tag)
        {
            fail("Expected the closing tag bracket");
        }
        pop();
        while (token_.kind == Kind::comment)
        {
            record.comments.push_back(pop().text);
        }
    }

    const auto setup = record.tags.find("SetUp");
    const auto fen = record.tags.find("FEN");
    const bool custom =
        setup != record.tags.end() && setup->second == "1";
    if ((setup != record.tags.end() &&
         setup->second != "0" && !custom) ||
        custom != (fen != record.tags.end()))
    {
        fail("A custom position requires SetUp 1 and a FEN "
             "tag");
    }
    auto parsed =
        parse_fen(custom ? std::string_view(fen->second)
                         : starting_fen);
    if (const auto *error = std::get_if<FenError>(&parsed))
    {
        fail("Invalid starting FEN (" +
             std::string(error->field) +
             "): " + std::string(error->message));
    }

    GameState game(std::get<Position>(std::move(parsed)));
    record.initial_fen = serialise_fen(game.position());
    record.initial_key = game.history().front();
    record.line = read_line(std::move(game), record, 0);
    const auto result = record.tags.find("Result");
    if (result != record.tags.end() &&
        result->second != record.result)
    {
        throw Failure{token_.location,
                      "Result tag disagrees with movetext",
                      true};
    }
    // A game result can be followed by a trailing comment.
    while (token_.kind == Kind::comment)
    {
        record.comments.push_back(pop().text);
    }
    return record;
}

std::vector<Node> Parser::read_line (
    GameState game, Game &record, unsigned depth
)
{
    if (depth > variation_limit)
    {
        fail("Variation nesting exceeds 64 levels");
    }
    std::vector<Node> line;
    std::optional<GameState> before_move;
    std::vector<std::string> leading;
    for (;;)
    {
        switch (token_.kind)
        {
        case Kind::right_line:
            if (depth == 0 || line.empty())
            {
                fail("Unexpected closing variation or "
                     "empty variation");
            }
            pop();
            return line;
        case Kind::left_line:
        {
            if (!before_move)
            {
                fail(
                    "A variation requires a preceding move"
                );
            }
            pop();
            // RAV replaces the preceding move. Copy the
            // state before it, including repetition
            // history.
            auto alternative =
                read_line(*before_move, record, depth + 1);
            line.back().variations.push_back(
                std::move(alternative)
            );
            break;
        }
        case Kind::move_number:
            pop();
            break;
        case Kind::comment:
            if (line.empty())
            {
                leading.push_back(pop().text);
            }
            else
            {
                preserve_comment(line.back(), pop().text);
            }
            break;
        case Kind::nag:
        {
            const auto number =
                read_number<unsigned>(token_.text);
            if (line.empty() || !number || *number > 255)
            {
                fail("Invalid numeric annotation glyph");
            }
            line.back().nags.push_back(*number);
            pop();
            break;
        }
        case Kind::word:
        {
            if (result_marker(token_.text))
            {
                if (depth != 0)
                {
                    fail("Game result inside a variation");
                }
                record.result = pop().text;
                if (line.empty())
                {
                    for (auto &comment : leading)
                    {
                        record.comments.push_back(
                            std::move(comment)
                        );
                    }
                }
                return line;
            }
            std::string_view san = token_.text;
            std::optional<unsigned> annotation;
            constexpr std::array<std::string_view, 6>
                glyphs{"!!", "??", "!?", "?!", "!", "?"};
            constexpr std::array<unsigned, 6> values{
                3, 4, 5, 6, 1, 2};
            for (std::size_t index = 0;
                 index < glyphs.size();
                 ++index)
            {
                if (san.ends_with(glyphs[index]))
                {
                    san.remove_suffix(glyphs[index].size());
                    annotation = values[index];
                    break;
                }
            }
            const auto move =
                resolve_san(game.position(), san);
            if (!move)
            {
                fail("Illegal or ambiguous SAN: " +
                     token_.text);
            }
            if (line.size() >= 4096)
            {
                fail("The line exceeds the 4,096-ply "
                     "import limit");
            }
            before_move = game;
            if (!game.play(*move))
            {
                fail("Move counters are out of range");
            }
            Node node{std::string(san),
                      coordinate_move(*move),
                      serialise_fen(game.position()),
                      game.history().back(),
                      {},
                      {},
                      {},
                      {}};
            for (const auto &comment : leading)
            {
                preserve_comment(node, comment);
            }
            leading.clear();
            if (annotation)
            {
                node.nags.push_back(*annotation);
            }
            line.push_back(std::move(node));
            pop();
            break;
        }
        case Kind::invalid:
            fail(token_.text);
        default:
            fail(depth == 0
                     ? "Missing game termination marker"
                     : "Unterminated variation");
        }
    }
}

void Parser::recover ()
{
    // After an error, a column-one tag or the next result
    // gives a predictable boundary for the next game.
    while (!finished())
    {
        if (token_.kind == Kind::left_tag &&
            token_.location.column == 1)
        {
            return;
        }
        const auto token = pop();
        if (token.kind == Kind::word &&
            result_marker(token.text))
        {
            return;
        }
    }
}

void write_key (
    std::ostream &out, const RepetitionKey &key
)
{
    constexpr std::string_view digits = "0123456789abcdef";
    out << '"';
    for (const auto value : key)
    {
        out << digits[value >> 4] << digits[value & 15];
    }
    out << '"';
}

template <typename Range, typename Writer>
void write_array (
    std::ostream &out, const Range &values, Writer write
)
{
    out << '[';
    std::string_view delimiter;
    for (const auto &value : values)
    {
        out << delimiter;
        write(out, value);
        delimiter = ",";
    }
    out << ']';
}

void write_node (
    std::ostream &out, const Node &node
)
{
    out << "{\"san\":";
    json_string(out, node.san);
    out << ",\"move\":";
    json_string(out, node.move);
    out << ",\"fen\":";
    json_string(out, node.fen);
    out << ",\"position_key\":";
    write_key(out, node.key);
    out << ",\"comments\":";
    write_array(out, node.comments, json_string);
    out << ",\"nags\":";
    write_array(out,
                node.nags,
                [] (auto &output, auto number)
                { output << number; });
    out << ",\"clocks\":";
    write_array(out, node.clocks, json_string);
    out << ",\"variations\":";
    write_array(out,
                node.variations,
                [] (auto &output, const auto &line)
                { write_array(output, line, write_node); });
    out << '}';
}

void write_game (
    std::ostream &out, const Game &game, unsigned index
)
{
    out << "{\"schema_version\":" << schema_version
        << ",\"type\":\"game\",\"game_index\":" << index
        << ",\"result\":";
    json_string(out, game.result);
    out << ",\"initial_fen\":";
    json_string(out, game.initial_fen);
    out << ",\"initial_key\":";
    write_key(out, game.initial_key);
    out << ",\"tags\":{";
    std::string_view delimiter;
    for (const auto &[name, value] : game.tags)
    {
        out << delimiter;
        json_string(out, name);
        out << ':';
        json_string(out, value);
        delimiter = ",";
    }
    out << "},\"comments\":";
    write_array(out, game.comments, json_string);
    out << ",\"mainline\":";
    write_array(out, game.line, write_node);
    out << "}\n";
}
} // namespace

int import_pgn (
    std::istream &input,
    std::ostream &output,
    std::ostream &errors
)
{
    // Bound the in-memory buffer for files and pipe
    // callers.
    std::string text;
    std::array<char, 8192> buffer{};
    while (input.read(buffer.data(), buffer.size()) ||
           input.gcount() != 0)
    {
        const auto size =
            static_cast<std::size_t>(input.gcount());
        if (text.size() + size > input_limit)
        {
            errors
                << "PGN exceeds the 16 MiB input limit\n";
            return 1;
        }
        text.append(buffer.data(), size);
    }
    if (!input.eof())
    {
        errors << "Could not read PGN input\n";
        return 1;
    }
    std::string_view content = text;
    if (content.starts_with("\xef\xbb\xbf"))
    {
        content.remove_prefix(3);
    }

    // Standard PGN archives can contain Latin-1 tag
    // values and comments. The process boundary is UTF-8.
    const auto converted = valid_utf8(content)
                               ? std::string{}
                               : latin1_to_utf8(content);
    if (!converted.empty())
    {
        content = converted;
    }
    Parser parser(content);
    unsigned index = 0;
    unsigned accepted = 0;
    while (!parser.finished())
    {
        ++index;
        try
        {
            write_game(output, parser.read_game(), index);
            ++accepted;
        }
        catch (const Failure &failure)
        {
            output << "{\"schema_version\":"
                   << schema_version
                   << ",\"type\":\"error\",\"game_index\":"
                   << index
                   << ",\"line\":" << failure.location.line
                   << ",\"column\":"
                   << failure.location.column
                   << ",\"reason\":";
            json_string(output, failure.reason);
            output << "}\n";
            if (!failure.at_boundary)
            {
                parser.recover();
            }
        }
    }
    output << "{\"schema_version\":" << schema_version
           << ",\"type\":\"summary\",\"detected\":" << index
           << ",\"accepted\":" << accepted
           << ",\"rejected\":" << index - accepted << "}\n";
    return output ? 0 : 1;
}
} // namespace kci::detail
