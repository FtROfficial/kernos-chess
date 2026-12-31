#include "kci/fen.hpp"
#include "kci/movegen.hpp"
#include "kci/rules.hpp"

#include <algorithm>
#include <iostream>
#include <source_location>
#include <stdexcept>

namespace
{
using namespace kci;

constexpr std::string_view start =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - "
    "0 1";
constexpr std::string_view kiwipete =
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/"
    "R3K2R w KQkq - 0 1";
constexpr std::string_view open_castles =
    "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 17 19";

void expect (
    bool accepted,
    std::string_view description,
    std::source_location where =
        std::source_location::current()
)
{
    if (!accepted)
    {
        throw std::runtime_error(
            std::string(where.file_name()) + ":" +
            std::to_string(where.line()) + ": " +
            std::string(description)
        );
    }
}

Position position (
    std::string_view fen
)
{
    auto parsed = parse_fen(fen);
    if (const auto *error = std::get_if<FenError>(&parsed))
    {
        throw std::runtime_error(
            std::string(fen) + " (" +
            std::string(error->field) +
            "): " + std::string(error->message)
        );
    }
    return std::get<Position>(parsed);
}

Square square (
    std::string_view name
)
{
    return (name[1] - '1') * 8 + (name[0] - 'a');
}

Move move (
    std::string_view name,
    PieceType promotion = PieceType::empty
)
{
    return {square(name.substr(0, 2)),
            square(name.substr(2, 2)),
            promotion};
}

bool contains (
    const Position &board, Move candidate
)
{
    const auto moves = legal_moves(board);
    return std::ranges::find(moves, candidate) !=
           moves.end();
}

Position play (
    const Position &board, Move candidate
)
{
    const auto next = apply_move(board, candidate);
    expect(next.has_value(),
           square_name(candidate.from) +
               square_name(candidate.to));
    return *next;
}

void expect_bad_fen (
    std::string_view fen, std::string_view field
)
{
    const auto parsed = parse_fen(fen);
    const auto *error = std::get_if<FenError>(&parsed);
    expect(error && error->field == field, fen);
}

void fen_tests ()
{
    for (const auto fen :
         {start,
          kiwipete,
          open_castles,
          std::string_view{
              "4k3/8/8/8/4P3/8/8/4K3 b - e3 0 1"}})
    {
        expect(serialise_fen(position(fen)) == fen, fen);
    }
    expect(serialise_fen(position(
               " r3k2r/8/8/8/8/8/8/R3K2R\tw qKkQ - 017 019 "
           )) == open_castles,
           "canonical FEN");
    expect_bad_fen("4k3/8/8/8/8/8/8/3K4/8 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/44/8/8/8/8/8/4K3 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K2 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/8/8/8/8/8/8/4X3 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/8/8/8/8/8/8/8 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/8/8/8/8/8/8/4KK2 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/8/8/8/8/8/8/P3K3 w - - 0 1",
                   "placement");
    expect_bad_fen("8/8/8/8/8/8/4k3/4K3 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/8/8/8/8/8/4R3/4K3 w - - 0 1",
                   "placement");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K3 x - - 0 1",
                   "active colour");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K3 w K - 0 1",
                   "castling");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K2R w KK - 0 1",
                   "castling");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K3 w - e6 0 1",
                   "en passant");
    expect_bad_fen("4k3/8/8/8/4P3/8/8/4K3 b - e6 0 1",
                   "en passant");
    expect_bad_fen("4k3/8/8/8/4P3/8/4N3/4K3 b - e3 0 1",
                   "en passant");
    expect_bad_fen("4k3/8/8/8/4P3/8/8/4K3 b - e3 1 1",
                   "halfmove clock");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K3 w - - -1 1",
                   "halfmove clock");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 0",
                   "fullmove number");
    expect_bad_fen("4k3/8/8/8/8/8/8/4K3 w - - 0",
                   "fullmove number");
    expect_bad_fen(
        "4k3/8/8/8/8/8/8/4K3 w - - 0 18446744073709551616",
        "fullmove number"
    );
    expect_bad_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1 extra",
                   "FEN");
}

void move_application_tests ()
{
    const auto initial = position(start);
    expect(!apply_move(initial, move("e2e5")),
           "reject illegal pawn advance");
    expect(!apply_move(initial, move("e7e5")),
           "reject wrong side");
    expect(!apply_move(initial, {-1, 64}),
           "reject out-of-range squares");
    expect(serialise_fen(initial) == start,
           "source position preserved");
    const auto white = play(initial, move("e2e4"));
    expect(serialise_fen(white) ==
               "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/"
               "RNBQKBNR b KQkq e3 0 1",
           "White's double advance");
    const auto black = play(white, move("c7c5"));
    expect(serialise_fen(black) ==
               "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/"
               "RNBQKBNR w KQkq c6 0 2",
           "Black's double advance");
    expect(serialise_fen(play(black, move("g1f3"))) ==
               "rnbqkbnr/pp1ppppp/8/2p5/4P3/5N2/PPPP1PPP/"
               "RNBQKB1R b KQkq - 1 2",
           "quiet move clears the previous target");

    const auto halfmove_limit = position(
        "4k3/8/8/8/8/8/3P4/4K3 w - - 18446744073709551615 2"
    );
    expect(contains(halfmove_limit, move("e1d1")) &&
               !apply_move(halfmove_limit, move("e1d1")),
           "counter bounds do not affect chess legality");
    expect(play(halfmove_limit, move("d2d3"))
                   .halfmove_clock() == 0,
           "pawn move resets a maximum halfmove clock");
    const auto fullmove_limit = position(
        "4k3/8/8/8/8/8/8/4K3 b - - 0 18446744073709551615"
    );
    expect(!apply_move(fullmove_limit, move("e8d8")),
           "reject fullmove overflow");
}

void castling_tests ()
{
    const auto white = position(open_castles);
    expect(serialise_fen(play(white, move("e1g1"))) ==
               "r3k2r/8/8/8/8/8/8/R4RK1 b kq - 18 19",
           "White castles kingside");
    expect(serialise_fen(play(white, move("e1c1"))) ==
               "r3k2r/8/8/8/8/8/8/2KR3R b kq - 18 19",
           "White castles queenside");
    const auto black =
        position("r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 17 19");
    expect(serialise_fen(play(black, move("e8c8"))) ==
               "2kr3r/8/8/8/8/8/8/R3K2R w KQ - 18 20",
           "Black castles queenside");

    const auto captured = play(white, move("a1a8"));
    expect(
        serialise_fen(captured) ==
            "R3k2r/8/8/8/8/8/8/4K2R b Kk - 0 19",
        "rook move and capture remove both affected rights"
    );
    const auto king_moved = play(white, move("e1d1"));
    expect(!king_moved.can_castle(Colour::white,
                                  CastleSide::kingside) &&
               !king_moved.can_castle(
                   Colour::white, CastleSide::queenside
               ),
           "ordinary king move removes both rights");

    expect(!contains(position(start), move("e1g1")),
           "blocked kingside castle");
    expect(!contains(
               position("4k3/8/8/8/8/8/8/RN2K3 w Q - 0 1"),
               move("e1c1")
           ),
           "queenside rook path must also be empty");
    expect(!contains(
               position("k3r3/8/8/8/8/8/8/4K2R w K - 0 1"),
               move("e1g1")
           ),
           "king starts in check");
    expect(!contains(
               position("4kr2/8/8/8/8/8/8/4K2R w K - 0 1"),
               move("e1g1")
           ),
           "king's transit square is attacked");
    expect(!contains(
               position("4k1r1/8/8/8/8/8/8/4K2R w K - 0 1"),
               move("e1g1")
           ),
           "king's destination is attacked");
}

void special_pawn_tests ()
{
    const auto white_ep =
        position("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2");
    expect(serialise_fen(play(white_ep, move("e5d6"))) ==
               "4k3/8/3P4/8/8/8/8/4K3 b - - 0 2",
           "White captures en passant");
    const auto black_ep =
        position("4k3/8/8/8/3pP3/8/8/4K3 b - e3 0 1");
    expect(serialise_fen(play(black_ep, move("d4e3"))) ==
               "4k3/8/8/8/8/4p3/8/4K3 w - - 0 2",
           "Black captures en passant");
    const auto pinned =
        position("k7/8/8/r4pPK/8/8/8/8 w - f6 0 2");
    expect(!contains(pinned, move("g5f6")),
           "en passant would expose the king");

    const auto white =
        position("r3k3/1P6/8/8/8/8/8/4K3 w q - 0 1");
    const auto black =
        position("4k3/8/8/8/8/8/1p6/R3K3 b Q - 0 1");
    for (const PieceType promotion : {PieceType::queen,
                                      PieceType::rook,
                                      PieceType::bishop,
                                      PieceType::knight})
    {
        expect(play(white, move("b7b8", promotion))
                       .piece_at(square("b8")) ==
                   Piece{promotion, Colour::white},
               "White promotes");
        expect(play(black, move("b2b1", promotion))
                       .piece_at(square("b1")) ==
                   Piece{promotion, Colour::black},
               "Black promotes");
        const auto capture =
            play(white, move("b7a8", promotion));
        expect(capture.piece_at(square("a8")) ==
                       Piece{promotion, Colour::white} &&
                   !capture.can_castle(
                       Colour::black, CastleSide::queenside
                   ),
               "capture promotion removes the rook's "
               "castling right");
        expect(play(black, move("b2a1", promotion))
                       .piece_at(square("a1")) ==
                   Piece{promotion, Colour::black},
               "Black promotes with capture");
    }
    expect(!contains(white, move("b7b8")),
           "promotion choice required");
    expect(!contains(black, move("b2b1", PieceType::king)),
           "king promotion rejected");
}

void check_tests ()
{
    const auto double_check =
        position("k3r3/8/8/8/1b6/8/8/4K2R w - - 0 1");
    const auto replies = legal_moves(double_check);
    expect(is_in_check(double_check, Colour::white) &&
               !replies.empty() &&
               std::ranges::all_of(replies,
                                   [] (Move reply)
                                   {
                                       return reply.from ==
                                              square("e1");
                                   }),
           "double check allows only king moves");
    const auto pin =
        position("k3r3/8/8/8/8/8/4R3/4K3 w - - 0 1");
    expect(!contains(pin, move("e2d2")) &&
               contains(pin, move("e2e8")),
           "pinned rook can stay on the pin ray");
    const auto pinned_attacker =
        position("4k3/4n3/8/2K5/4R3/8/8/8 w - - 0 1");
    expect(!contains(pinned_attacker, move("c5c6")),
           "pinned enemy knight still attacks c6");
    const auto mate =
        position("7k/6Q1/6K1/8/8/8/8/8 b - - 0 1");
    const auto stalemate =
        position("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1");
    expect(legal_moves(mate).empty() &&
               is_in_check(mate, Colour::black),
           "no legal replies in check");
    expect(legal_moves(stalemate).empty() &&
               !is_in_check(stalemate, Colour::black),
           "no legal replies outside check");
}

std::uint64_t perft (
    const Position &board, int depth
)
{
    if (depth == 0)
    {
        return 1;
    }
    const auto moves = legal_moves(board);
    if (depth == 1)
    {
        return moves.size();
    }
    std::uint64_t count = 0;
    for (const Move candidate : moves)
    {
        count += perft(play(board, candidate), depth - 1);
    }
    return count;
}

void reference_counts ()
{
    const auto check_counts = [] (std::string_view name,
                                  std::string_view fen,
                                  std::uint64_t first,
                                  std::uint64_t second)
    {
        const auto board = position(fen);
        const auto depth_one = perft(board, 1);
        const auto depth_two = perft(board, 2);
        std::cout << name << " depth 1 = " << depth_one
                  << ", depth 2 = " << depth_two << '\n';
        expect(depth_one == first && depth_two == second,
               name);
    };
    check_counts("Starting position", start, 20, 400);
    check_counts("Kiwipete", kiwipete, 48, 2039);
}
} // namespace

int main ()
{
    struct Test
    {
        std::string_view name;
        void (*run)();
    };
    const Test tests[] = {
        {"FEN parsing and serialisation", fen_tests},
        {"Move application and clocks",
         move_application_tests},
        {"Castling and rights", castling_tests},
        {"En passant and promotions", special_pawn_tests},
        {"Check and king safety", check_tests},
        {"Reference perft counts", reference_counts}};
    bool passed = true;
    for (const auto &test : tests)
    {
        try
        {
            test.run();
            std::cout << "PASS " << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            std::cerr << "FAIL " << test.name << " - "
                      << error.what() << '\n';
            passed = false;
        }
    }
    return passed ? 0 : 1;
}
