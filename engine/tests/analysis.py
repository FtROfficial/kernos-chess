"""Check the analysis process contract or measure fixed-depth local samples."""

import csv
import json
from statistics import median
from subprocess import run
import sys
from time import monotonic_ns

from uci import Engine


START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
KIWIPETE = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"
MATE_IN_ONE = "7k/8/5KQ1/8/8/8/8/8 w - - 0 1"
MATED_IN_ONE = "7k/8/5K2/6Q1/8/8/8/8 b - - 0 1"
CHECKMATE = "7k/6Q1/6K1/8/8/8/8/8 b - - 0 1"


def analyse(executable, fen, *flags):
    result = run(
        [executable, "analyse", "--fen", fen, *flags],
        capture_output=True, text=True, timeout=10, check=True,
    )
    assert not result.stderr and len(result.stdout.splitlines()) == 1
    record = json.loads(result.stdout)
    assert record["schema_version"] == 1 and record["engine_version"] == "0.0.1-D"
    assert record["evaluator_version"] == "conventional-1" and record["model_version"] is None
    for field in ("depth", "nodes", "nps", "elapsed_ms"):
        assert type(record[field]) is int and record[field] >= 0, record
    if record["score"] is not None:
        assert record["score"]["perspective"] == "root_side_to_move", record
    return record


def check_error(executable, argv, code, status):
    result = run([executable, "analyse", *argv], capture_output=True, text=True, timeout=3)
    assert result.returncode == status and not result.stdout, result
    message = json.loads(result.stderr)
    assert message["schema_version"] == 1 and message["error"]["code"] == code, message


def check_against_uci(executable, engine, fen, depth, moves=()):
    flags = ("--moves", *moves) if moves else ()
    record = analyse(executable, fen, "--depth", str(depth), *flags)
    position = f"position fen {fen}"
    suffix = f" moves {' '.join(moves)}" if moves else ""
    engine.send(position + suffix)
    info, best = engine.search(f"go depth {depth}")
    assert record["best_move"] == best
    score = record["score"]
    index = info.index("score")
    if score["kind"] == "centipawns":
        assert info[index + 1:index + 3] == ["cp", str(score["value"])]
    else:
        plies = score["value"]
        moves_to_mate = ((abs(plies) + 1) // 2) * (-1 if plies < 0 else 1)
        assert info[index + 1:index + 3] == ["mate", str(moves_to_mate)]
    pv = record["principal_variation"]
    assert best == pv[0] and pv == info[info.index("pv") + 1:]
    engine.send(position + " moves " + " ".join((*moves, *pv)))
    engine.send("isready")
    # The engine emits an error before readyok for an illegal line.
    engine.receive("readyok")
    return record


def test(executable):
    engine = Engine(executable)
    try:
        check_against_uci(executable, engine, START, 3, ("e2e4", "e7e5"))
        check_against_uci(executable, engine, KIWIPETE, 2)
        mate = check_against_uci(executable, engine, MATE_IN_ONE, 3)
        assert mate["score"]["value"] == 1 and mate["termination_reason"] == "mate_found"
        loss = check_against_uci(executable, engine, MATED_IN_ONE, 3)
        assert loss["score"]["value"] == -2, loss
        engine.send("quit")
        assert engine.process.wait(timeout=3) == 0
    finally:
        engine.close()

    terminal = analyse(executable, CHECKMATE)
    assert terminal["best_move"] is None and terminal["principal_variation"] == []
    assert terminal["score"]["kind"] == "mate_plies" and terminal["score"]["value"] == 0
    assert terminal["termination_reason"] == "terminal"

    fallback = analyse(executable, START, "--nodes", "1")
    assert fallback["nodes"] == 1 and fallback["depth"] == 0 and fallback["score"] is None
    assert fallback["best_move"] and fallback["termination_reason"] == "node_limit"
    bounded = analyse(executable, START, "--nodes", "30")
    assert bounded["nodes"] == 30 and bounded["depth"] == 1 and bounded["score"]
    timed = analyse(executable, START, "--movetime", "0")
    assert timed["nodes"] == 0 and timed["termination_reason"] == "time_limit"

    cycle = ("g1f3", "g8f6", "f3g1", "f6g8")
    drawn = analyse(executable, START, "--moves", *cycle, *cycle)
    assert drawn["score"]["value"] == 0 and drawn["termination_reason"] == "claimable_draw"
    check_error(executable, ("--fen", "invalid"), "invalid_fen", 1)
    check_error(executable, ("--fen", START, "--moves", "e2e5"), "invalid_move", 1)
    check_error(executable, ("--fen", START, "--depth", "0"), "invalid_arguments", 2)
    check_error(executable, ("--fen", START, "--nodes", "2", "--nodes", "3"), "invalid_arguments", 2)
    check_error(executable, ("--fen", START, "--moves"), "invalid_arguments", 2)
    print("PASS JSON schema, UCI parity, legal PVs, draw history, budgets and errors")


def benchmark(executable):
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(("position", "sample", "depth", "nodes", "nps",
                     "engine_ms", "process_ms", "engine_version", "evaluator_version"))
    for name, fen in (("start", START), ("kiwipete", KIWIPETE)):
        times = []
        for sample in range(1, 6):
            started = monotonic_ns()
            record = analyse(executable, fen, "--depth", "4")
            duration = (monotonic_ns() - started) / 1_000_000
            times.append(duration)
            assert record["depth"] == 4 and record["termination_reason"] == "depth_limit"
            writer.writerow((name, sample, record["depth"], record["nodes"], record["nps"],
                             record["elapsed_ms"], f"{duration:.3f}",
                             record["engine_version"], record["evaluator_version"]))
        print(f"{name} median process latency {median(times):.3f} ms", file=sys.stderr)


if __name__ == "__main__":
    command = benchmark if sys.argv[2:] == ["--benchmark"] else test
    command(sys.argv[1])
