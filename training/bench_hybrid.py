"""Run controlled Stage I comparisons against the frozen model and hold-out data."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import fcntl
import json
import os
from pathlib import Path
from shutil import which
from statistics import mean, median
from subprocess import run
from tempfile import TemporaryFile
from time import monotonic_ns

from dataset import atomic_write, binary_digest, check, digest, encode, validate
from teacher import HASH_MIB, MULTIPV, VERSION, Teacher


ENGINE = "./build/kci"
BENCH = "./build/kci-hybrid-bench"
MODES = ("conventional", "value", "hybrid")
START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
MATCH_TIME_MS = 50
MATCH_MAX_PLIES = 160
TEACHER_DEPTH = 12
NODE_MAX = 6000


def options(mode, model):
    if mode == "conventional":
        return []
    return ["--model", model] + (["--value-only"] if mode == "value" else [])


def tactical(row):
    best = row["candidates"][0]
    if best["score"]["kind"] == "mate_moves" or len(best["move"]) == 5:
        return True
    placement, _, _, ep, *_ = row["fen"].split()

    def piece(square):
        row = placement.split("/")[8 - int(square[1])]
        squares = "".join(" " * int(item) if item.isdigit() else item for item in row)
        return squares[ord(square[0]) - ord("a")]

    source, target = best["move"][:2], best["move"][2:4]
    return bool(piece(target).strip()) or (
        ep == target and source[0] != target[0] and piece(source).lower() == "p"
    )


def fixture_identity(args):
    exported = json.loads(args.model.with_name("manifest.json").read_bytes())
    # A benchmark consumes the exact artefact selected by H.
    actual = binary_digest(args.model)
    check(exported["weights_sha256"] == actual, "Model artefact differs from its published manifest")
    data = validate(args.dataset)
    check(exported["training"]["dataset_hash"] == digest(encode(data)), "Hold-out dataset differs from training manifest")
    return {"schema_version": 1, "model_version": exported["model_version"],
            "model_sha256": actual, "dataset_sha256": binary_digest(args.dataset / "manifest.json"),
            "engine_sha256": binary_digest(ENGINE), "harness_sha256": binary_digest(BENCH)}


def suite(args):
    identity = fixture_identity(args)
    rows = [json.loads(line) for line in (args.dataset / "test.jsonl").read_bytes().splitlines()]
    # Decode a stable draw order independent of physical shard ordering.
    rows.sort(key=lambda row: digest(encode([42, row["id"], "stage-i"])))
    buckets = {"quiet": [], "tactical": [], "endgame": []}
    openings = []
    used = set()
    for row in rows:
        category = "endgame" if row["game_phase"] == "endgame" else ("tactical" if tactical(row) else "quiet")
        if len(buckets[category]) < 12:
            buckets[category].append(row)
        history = tuple(row["history_moves"])
        if (len(openings) < 24 and row["initial_fen"] == START and
            6 <= len(history) <= 20 and history not in used):
            openings.append({"id": row["id"], "source_group": row["source_group"],
                             "initial_fen": row["initial_fen"], "history_moves": list(history)})
            used.add(history)
    check(all(len(values) == 12 for values in buckets.values()) and len(openings) == 24, "Insufficient held-out coverage")
    frozen = {"identity": identity, "positions": buckets, "openings": openings,
              "limits": {"nodes": NODE_MAX, "time_ms": MATCH_TIME_MS, "match_plies": MATCH_MAX_PLIES,
                         "teacher_depth": TEACHER_DEPTH}}
    args.output.mkdir(parents=True, exist_ok=True)
    with (args.output / "suite.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        path = args.output / "suite.json"
        if path.exists():
            check(json.loads(path.read_bytes()) == frozen, "Existing benchmark suite differs")
        else:
            atomic_write(path, encode(frozen))
    return frozen


def native_response(row, budget, mode, model):
    limit = ("--nodes", str(NODE_MAX)) if budget == "nodes" else ("--movetime", str(MATCH_TIME_MS))
    root = [ENGINE, "analyse", "--fen", row["initial_fen"]]
    history = row["history_moves"]
    argv = [*root, *limit, *options(mode, model), *(["--moves", *history] if history else [])]
    # wait4 attributes CPU time and memory to this process,
    # rather than mixing the measurements with the teacher.
    with TemporaryFile() as output, TemporaryFile() as errors:
        started = monotonic_ns()
        child = os.posix_spawn(ENGINE, argv, os.environ,
                               file_actions=[(os.POSIX_SPAWN_DUP2, output.fileno(), 1),
                                             (os.POSIX_SPAWN_DUP2, errors.fileno(), 2)])
        _, status, usage = os.wait4(child, 0)
        elapsed = (monotonic_ns() - started) / 1_000_000
        if os.waitstatus_to_exitcode(status) != 0:
            errors.seek(0)
            raise RuntimeError(errors.read().decode())
        output.seek(0)
        result = json.load(output)
    check(result["best_move"] in row["legal_moves"], "KCI returned an illegal root move")
    pv = result["principal_variation"]
    check(pv and pv[0] == result["best_move"], "Principal variation disagrees with KCI move")
    run([*root, "--nodes", "0", "--moves", *history, *pv],
        check=True, capture_output=True, timeout=10)
    if budget == "nodes":
        check(result["nodes"] <= NODE_MAX, "KCI exceeded the node budget")
    else:
        check(result["elapsed_ms"] <= MATCH_TIME_MS + 250, "KCI exceeded the elapsed-time tolerance")
    return result | {"wall_ms": elapsed, "cpu_ms": (usage.ru_utime + usage.ru_stime) * 1000,
                     "peak_rss_kib": usage.ru_maxrss}


def deeper_chosen(teacher, row, move):
    # Compare a choice outside the top three with a fresh
    # fixed-depth root search restricted to that exact move.
    teacher._send("ucinewgame")
    teacher._send("setoption name Clear Hash")
    teacher._send("setoption name MultiPV value 1")
    teacher._send("isready")
    teacher._until("readyok", 10)
    history = row["history_moves"]
    suffix = " moves " + " ".join(history) if history else ""
    teacher._send("position fen " + row["initial_fen"] + suffix)
    try:
        teacher._send(f"go depth {TEACHER_DEPTH} searchmoves {move}")
        lines, best = teacher._until("bestmove", 30)
        check(best.split()[1] == move, "Restricted teacher returned a different move")
        for response in reversed(lines):
            parts = response.split()
            if (not response.startswith("info depth ") or "pv" not in parts or
                "score" not in parts or "lowerbound" in parts or "upperbound" in parts):
                continue
            unit, value = parts[parts.index("score") + 1:parts.index("score") + 3]
            if unit not in ("cp", "mate") or parts[parts.index("pv") + 1] != move:
                continue
            return {"kind": "centipawns" if unit == "cp" else "mate_moves", "value": int(value),
                    "depth": int(parts[parts.index("depth") + 1]), "source": "restricted"}
        raise RuntimeError("No exact restricted teacher score")
    finally:
        teacher._send(f"setoption name MultiPV value {MULTIPV}")


def compare_positions(args, frozen):
    teacher_path = which(args.stockfish)
    check(teacher_path, "Stockfish 17.1 is required for the position comparison")
    raw = []
    # Finish the timed KCI trials without a teacher process
    # in the background. Then label the selected continuations.
    for category, rows in frozen["positions"].items():
        for row in rows:
            trials = []
            for budget in ("nodes", "time"):
                for mode in MODES:
                    result = native_response(row, budget, mode, args.model)
                    trials.append({"budget": budget, "mode": mode, "result": result})
            raw.append((category, row, trials))

    output = []
    with Teacher(teacher_path) as teacher:
        for category, row, trials in raw:
            best, candidates = teacher.label(row["initial_fen"], row["history_moves"],
                                             row["legal_moves"], TEACHER_DEPTH)
            teacher_scores = {item["move"]: item["score"] | {"source": "multipv", "depth": item["depth"]}
                              for item in candidates}
            reference = teacher_scores[best]
            for trial in trials:
                move = trial["result"]["best_move"]
                if move not in teacher_scores:
                    teacher_scores[move] = deeper_chosen(teacher, row, move)
                chosen = teacher_scores[move]
                loss = max(0, reference["value"] - chosen["value"]) if (
                    reference["kind"] == chosen["kind"] == "centipawns") else None
                output.append(trial | {"category": category, "id": row["id"], "fen": row["fen"],
                                       "teacher_move": best, "teacher_score": reference,
                                       "chosen_teacher_score": chosen, "cp_loss": loss})
    atomic_write(args.output / "positions.jsonl", b"".join(map(encode, output)))
    summary = []
    for budget in ("nodes", "time"):
        for mode in MODES:
            for category in ("all", "quiet", "tactical", "endgame"):
                group = [row for row in output if row["budget"] == budget and row["mode"] == mode
                         and (category == "all" or row["category"] == category)]
                losses = [row["cp_loss"] for row in group if row["cp_loss"] is not None]
                mates = Counter(
                    f'{row["teacher_score"]["kind"]}:{mate_sign(row["teacher_score"])}'
                    f'/{row["chosen_teacher_score"]["kind"]}:{mate_sign(row["chosen_teacher_score"])}'
                    for row in group if row["cp_loss"] is None)
                summary.append({"mode": mode, "budget": budget, "category": category, "count": len(group),
                                "cp_count": len(losses), "mean_cp_loss": mean(losses) if losses else None,
                                "teacher_pick_matches": sum(row["teacher_move"] == row["result"]["best_move"]
                                                            for row in group),
                                "mate_transitions": mates,
                                "median_nps": median(row["result"]["nps"] for row in group),
                                "median_depth": median(row["result"]["depth"] for row in group),
                                "median_wall_ms": median(row["result"]["wall_ms"] for row in group),
                                "median_cpu_ms": median(row["result"]["cpu_ms"] for row in group),
                                "peak_rss_kib": max(row["result"]["peak_rss_kib"] for row in group)})
    native = run([BENCH, "inference", args.model], check=True, capture_output=True, timeout=10)
    atomic_write(args.output / "inference.json", native.stdout)
    atomic_write(args.output / "position-summary.json",
                 encode({"identity": frozen["identity"], "teacher_version": VERSION,
                         "teacher_hash_mib": HASH_MIB, "teacher_sha256": binary_digest(teacher_path),
                         "teacher_depth": TEACHER_DEPTH, "groups": summary}))
    print(f"Compared {len(frozen['positions']) * 12} held-out positions across two budgets and three modes")


def mate_sign(value):
    return ("win" if value["value"] > 0 else "loss") if value["kind"] == "mate_moves" else "-"


def play_pair(args, directory, index, opening):
    reports = []
    for colour in ("w", "b") if index % 2 else ("b", "w"):
        stem = f"pair-{index:02}-{colour}"
        record = directory / (stem + ".json")
        pgn = directory / (stem + ".pgn")
        if record.exists():
            stored = json.loads(record.read_bytes())
            check(stored["pgn_sha256"] == binary_digest(pgn), "Existing match PGN differs")
            reports.append(stored)
            continue
        reply = run([BENCH, "match", args.model, str(MATCH_TIME_MS), str(MATCH_MAX_PLIES),
                     colour, opening["initial_fen"], *opening["history_moves"]],
                    check=True, capture_output=True, timeout=90)
        report = json.loads(reply.stderr) | {"pair": index, "hybrid_colour": colour,
                                              "opening_id": opening["id"],
                                              "pgn_sha256": digest(reply.stdout)}
        imported = run([ENGINE, "import-pgn"], input=reply.stdout, check=True, capture_output=True, timeout=10)
        verification = [json.loads(line) for line in imported.stdout.splitlines()]
        check(verification[-1]["accepted"] == 1 and
              verification[0]["result"] == report["result"] and
              len(verification[0]["mainline"]) == report["plies"],
              "Match PGN failed independent native replay")
        atomic_write(pgn, reply.stdout)
        atomic_write(record, encode(report))
        reports.append(report)
        print(f"Pair {index:02} hybrid {colour} {report['result']} ({report['plies']} plies)", flush=True)
    return reports


def play_matches(args, frozen):
    directory = args.output / "games"
    directory.mkdir(exist_ok=True)
    settings = {"suite_sha256": digest(encode(frozen)), "jobs": args.jobs}
    with (directory / "match.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        path = directory / "settings.json"
        if path.exists():
            check(json.loads(path.read_bytes()) == settings, "Different match configuration")
        else:
            atomic_write(path, encode(settings))
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            pairs = [pool.submit(play_pair, args, directory, index, root)
                     for index, root in enumerate(frozen["openings"], 1)]
            reports = [game for pair in pairs for game in pair.result()]
    counts = Counter()
    for game in reports:
        if game["result"] == "1/2-1/2":
            counts["draw"] += 1
        elif game["result"] == ("1-0" if game["hybrid_colour"] == "w" else "0-1"):
            counts["hybrid_win"] += 1
        else:
            counts["conventional_win"] += 1
        counts["capped"] += game["capped"]
    summary = {"settings": settings, "time_ms_per_move": MATCH_TIME_MS, "max_plies": MATCH_MAX_PLIES,
               "games": len(reports), "totals": dict(counts),
               "hybrid_score": (counts["hybrid_win"] + counts["draw"] / 2) / len(reports)}
    atomic_write(args.output / "match-summary.json", encode(summary))
    print(json.dumps(summary, sort_keys=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("match", "positions"))
    parser.add_argument("--dataset", required=True, type=Path)
    parser.add_argument("--model", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--stockfish", default="stockfish")
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    check(1 <= args.jobs <= 8, "Invalid match concurrency")
    frozen = suite(args)
    (play_matches if args.mode == "match" else compare_positions)(args, frozen)


if __name__ == "__main__":
    main()
