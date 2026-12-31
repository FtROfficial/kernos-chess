#include "kci/analysis.hpp"
#include "kci/evaluation.hpp"
#include "kci/fen.hpp"
#include "kci/game.hpp"
#include "kci/movegen.hpp"
#include "kci/rules.hpp"
#include "kci/search.hpp"

#include <algorithm>
#include <future>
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

void game_rules_tests ()
{
    const auto game = [] (std::string_view fen)
    { return GameState(position(fen)); };
    const auto status = [&] (std::string_view fen)
    { return game(fen).status(); };

    expect(
        status("7k/6Q1/6K1/8/8/8/8/8 b - - 150 80")
                .outcome == Outcome::checkmate,
        "checkmate takes precedence over the automatic draw"
    );
    expect(
        status("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1").outcome ==
            Outcome::stalemate,
        "stalemate is terminal"
    );
    for (const auto fen :
         {"4k3/8/8/8/8/8/8/4K3 w - - 0 1",
          "4k3/8/8/8/8/8/8/2B1K3 w - - 0 1",
          "4k3/8/8/8/8/8/8/2N1K3 w - - 0 1",
          "4k3/8/8/4b3/8/8/8/2B1K3 w - - 0 1"})
    {
        expect(status(fen).outcome ==
                   Outcome::insufficient_material,
               fen);
    }
    for (const auto fen :
         {"4k3/8/8/5b2/8/8/8/2B1K3 w - - 0 1",
          "4k3/8/8/8/8/8/8/1NN1K3 w - - 0 1",
          "4k3/8/8/8/8/8/3P4/4K3 w - - 0 1"})
    {
        expect(status(fen).outcome == Outcome::ongoing,
               fen);
    }

    const auto at_99 =
        game("4k3/8/8/8/8/8/4P3/R3K3 w - - 99 70");
    expect(!at_99.status().claims.fifty_moves,
           "99 halfmoves are insufficient");
    expect(at_99.claims_after(move("a1a2"))->fifty_moves,
           "quiet proposed move can enable claim");
    expect(!at_99.claims_after(move("e2e3"))->fifty_moves,
           "pawn moves reset the clock");
    expect(!at_99.claims_after(move("e2e5")),
           "illegal proposals are rejected");
    expect(status("4k3/8/8/8/8/8/8/R3K3 w - - 100 70")
               .claims.fifty_moves,
           "claim at 100 halfmoves");
    expect(status("4k3/8/8/8/8/8/8/R3K3 w - - 149 80")
                   .outcome == Outcome::ongoing,
           "149 halfmoves are still claimable");
    expect(status("4k3/8/8/8/8/8/8/R3K3 w - - 150 80")
                   .outcome == Outcome::seventy_five_moves,
           "automatic draw at 150 halfmoves");
}

void repetition_tests ()
{
    GameState game(position(start));
    expect(!game.play(move("e2e5")) &&
               game.history().size() == 1,
           "illegal replay leaves history unchanged");
    for (int cycle = 1; cycle <= 4; ++cycle)
    {
        for (const auto reply : {"g1f3", "g8f6", "f3g1"})
        {
            expect(game.play(move(reply)), reply);
        }
        if (cycle == 2)
        {
            expect(
                game.claims_after(move("f6g8"))->threefold,
                "Black can claim a third occurrence with "
                "the proposed move"
            );
        }
        expect(game.play(move("f6g8")),
               "complete the knight cycle");
        if (cycle < 4)
        {
            expect(game.status().outcome ==
                           Outcome::ongoing &&
                       game.status().claims.threefold ==
                           (cycle >= 2),
                   "claim threshold");
        }
    }
    expect(game.status().outcome ==
               Outcome::fivefold_repetition,
           "automatic draw on fifth occurrence");

    const auto key = [] (std::string_view fen)
    { return GameState(position(fen)).history().front(); };
    expect(key("4k3/8/8/8/8/8/8/4K2R w K - 0 1") !=
               key("4k3/8/8/8/8/8/8/4K2R w - - 4 3"),
           "castling rights affect identity");
    expect(key("4k3/8/8/8/8/8/8/4K2R w K - 0 1") ==
               key("4k3/8/8/8/8/8/8/4K2R w K - 4 3"),
           "counters do not affect repetition identity");
    expect(key("k7/8/8/r4pPK/8/8/8/8 w - f6 0 2") ==
               key("k7/8/8/r4pPK/8/8/8/8 w - - 0 2"),
           "a pinned en passant pawn cannot distinguish "
           "two positions");
    expect(
        key("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2") !=
            key("4k3/8/8/3pP3/8/8/8/4K3 w - - 0 2"),
        "legal en passant changes the position identity"
    );
    expect(
        perft(
            position(
                "4k3/8/8/8/8/8/8/R3K3 b - - "
                "18446744073709551615 18446744073709551615"
            ),
            2
        ) ==
            perft(
                position("4k3/8/8/8/8/8/8/R3K3 b - - 0 1"),
                2
            ),
        "perft ignores draw thresholds and unrepresentable "
        "counter updates"
    );
}

void verify_line (
    const GameState &root, const SearchResult &result
)
{
    if (result.best_move)
    {
        expect(!result.principal_variation.empty() &&
                   result.principal_variation.front() ==
                       result.best_move,
               "the principal variation starts with the "
               "best move");
    }

    auto game = root;
    for (const auto move : result.principal_variation)
    {
        expect(
            game.play(move),
            "every principal variation move must replay"
        );
    }
}

void search_tests ()
{
    SearchLimits fixed;
    fixed.depth = 3;
    const GameState root(position(start));
    const auto found = search(root, fixed);
    expect(found.depth == 3 && found.best_move &&
               found.score,
           "fixed depth completes");
    verify_line(root, found);

    const GameState mate(
        position("7k/8/5KQ1/8/8/8/8/8 w - - 0 1")
    );
    const auto forced = search(mate, fixed);
    expect(forced.score ==
                   Score{ScoreKind::mate_plies, 1} &&
               forced.termination == SearchEnd::mate_found,
           "find mate in one");
    verify_line(mate, forced);
    auto mated = mate;
    expect(mated.play(*forced.best_move) &&
               mated.status().outcome == Outcome::checkmate,
           "reported mate ends the game");
    const auto terminal = search(mated, fixed);
    expect(!terminal.best_move &&
               terminal.score ==
                   Score{ScoreKind::mate_plies, 0} &&
               terminal.termination == SearchEnd::terminal,
           "checkmated root");

    const GameState tactic(
        position("4k3/8/8/8/8/8/q7/R3K3 w - - 0 1")
    );
    const auto shot = search(tactic, fixed);
    expect(shot.best_move == move("a1a2") && shot.score &&
               shot.score->value >= 500,
           "capture the hanging queen");
    verify_line(tactic, shot);

    SearchLimits limited;
    limited.nodes = 1;
    const auto fallback = search(root, limited);
    expect(fallback.nodes == 1 && fallback.best_move &&
               !fallback.score && fallback.depth == 0 &&
               fallback.termination ==
                   SearchEnd::node_limit,
           "exact node cap and unscored legal fallback");
    verify_line(root, fallback);

    limited.nodes = 30;
    const auto bounded = search(root, limited);
    expect(
        bounded.nodes == 30 && bounded.depth == 1 &&
            bounded.termination == SearchEnd::node_limit,
        "last completed iteration survives a node limit"
    );
    verify_line(root, bounded);

    SearchLimits expired;
    expired.time = std::chrono::milliseconds(0);
    const auto timed = search(root, expired);
    expect(timed.nodes == 0 &&
               timed.termination == SearchEnd::time_limit,
           "known elapsed-time budget");
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled =
        search(root, fixed, stop.get_token());
    expect(cancelled.nodes == 0 && cancelled.best_move &&
               cancelled.termination ==
                   SearchEnd::cancelled,
           "cancelled search");
}

void search_isolation_tests ()
{
    GameState repeated(position(start));
    for (int repeat = 0; repeat < 2; ++repeat)
    {
        for (const auto text :
             {"g1f3", "g8f6", "f3g1", "f6g8"})
        {
            expect(repeated.play(move(text)), text);
        }
    }
    const GameState fresh(repeated.position());
    SearchLimits depth;
    depth.depth = 2;

    auto draw_job =
        std::async(std::launch::async,
                   [&] { return search(repeated, depth); });
    auto fresh_job =
        std::async(std::launch::async,
                   [&] { return search(fresh, depth); });
    const auto drawn = draw_job.get();
    const auto searched = fresh_job.get();
    expect(drawn.termination == SearchEnd::claimable_draw &&
               drawn.score ==
                   Score{ScoreKind::centipawns, 0} &&
               searched.termination ==
                   SearchEnd::depth_limit &&
               searched.depth == 2,
           "identical FENs with different history have "
           "separate search results");
    verify_line(fresh, searched);

    const GameState near_rule(
        position("4k3/8/8/8/8/8/8/R3K3 w - - 99 70")
    );
    const GameState early(
        position("4k3/8/8/8/8/8/8/R3K3 w - - 0 70")
    );
    const auto late_score = search(near_rule, depth);
    const auto early_score = search(early, depth);
    expect(late_score.score ==
                   Score{ScoreKind::centipawns, 0} &&
               early_score.score &&
               early_score.score->value >= 500,
           "draw-sensitive evaluations respect different "
           "halfmove clocks");
}

void evaluation_tests ()
{
    const auto white =
        position("4k3/8/8/8/3N4/4P3/8/4K3 w - - 0 1");
    const auto black =
        position("4k3/8/8/8/3N4/4P3/8/4K3 b - - 0 1");
    const auto mirrored =
        position("4k3/8/4p3/3n4/8/8/8/4K3 b - - 0 1");
    expect(evaluate_conventional(position(start)) == 0,
           "symmetric starting evaluation");
    expect(evaluate_conventional(white) == 440,
           "material and placement weights");
    expect(evaluate_conventional(black) == -440,
           "score follows the active colour");
    expect(evaluate_conventional(mirrored) == 440,
           "rank and colour reflection");
    expect(
        evaluate_conventional(
            position("4k3/8/8/8/8/8/8/N3K3 w - - 0 1")
        ) == 320,
        "knight on the edge gets no centralisation bonus"
    );

    const GameState game(white);
    SearchLimits limits;
    limits.depth = 2;
    const auto report = analyse(game, limits);
    expect(report.engine_version == engine_version &&
               report.evaluator_version ==
                   conventional_evaluator_version &&
               !report.model_version,
           "typed analysis records its actual evaluator");
    expect(report.search.score &&
               report.search.score->value > 0 &&
               report.search.depth == 2,
           "typed analysis preserves the search result");
    verify_line(game, report.search);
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
        {"Game outcomes and draw eligibility",
         game_rules_tests},
        {"Repetition identity and history",
         repetition_tests},
        {"Reference perft counts", reference_counts},
        {"Search tactics, bounds and cancellation",
         search_tests},
        {"Concurrent search and draw context",
         search_isolation_tests},
        {"Conventional evaluator and typed analysis",
         evaluation_tests}};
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
