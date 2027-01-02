"""Build, resume and verify a versioned supervised position dataset."""

import argparse
from collections import Counter, defaultdict, deque
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import fcntl
from hashlib import file_digest, sha256
import json
import os
from pathlib import Path
import random
from shutil import which
from subprocess import run

from teacher import HASH_MIB, MULTIPV, THREADS, VERSION, Teacher


SPLITS = ("train", "validation", "test")
SCHEMA = 1


def encode(value):
    return (json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":")) + "\n").encode()


def digest(value):
    return sha256(value).hexdigest()


def binary_digest(path):
    with open(path, "rb") as executable:
        return file_digest(executable, "sha256").hexdigest()


def atomic_write(path, data):
    scratch = path.with_name(path.name + ".tmp")
    with scratch.open("wb") as file:
        file.write(data)
        file.flush()
        os.fsync(file.fileno())
    scratch.replace(path)
    # Persist the rename as well as the checkpoint contents.
    sync_directory(path.parent)


def sync_directory(path):
    descriptor = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def check(condition, message):
    if not condition:
        raise ValueError(message)


def invoke(engine, *arguments, source=None):
    result = run([engine, *arguments], input=source, capture_output=True,
                 timeout=30, check=True)
    return result.stdout


def import_games(engine, source):
    records = [json.loads(line) for line in invoke(engine, "import-pgn", source=source).splitlines()]
    check(records and records[-1]["type"] == "summary", "Missing PGN import summary")
    return records


def split_for(group, seed):
    bucket = int(digest(encode([seed, group]))[:16], 16) % 100
    return "train" if bucket < 80 else "validation" if bucket < 90 else "test"


@dataclass(frozen=True)
class Position:
    fen: str
    initial: str
    moves: tuple
    history: tuple
    group: str
    source: dict
    outcome: str | None
    tactical: bool = False

    @property
    def key(self):
        return self.history[-1]

    @property
    def context(self):
        fields = self.fen.split()
        reversible = int(fields[4]) + 1
        return digest(encode([self.key, fields[4], self.history[-reversible:]]))


def from_game(game, file_hash):
    start = game["initial_fen"]
    mainline = game["mainline"]
    moves = tuple(node["move"] for node in mainline)
    group = "game:" + digest(encode([start, moves]))
    positions = [(start, game["initial_key"])]
    positions.extend((node["fen"], node["position_key"]) for node in mainline)
    keys = tuple(key for _, key in positions)
    for ply, (fen, _) in enumerate(positions):
        yield Position(fen, start, moves[:ply], keys[:ply+1], group,
                       {"kind": "pgn", "input_sha256": file_hash,
                        "game_index": game["game_index"], "ply": ply},
                       None if game["result"] == "*" else game["result"],
                       ply > 0 and any(mark in mainline[ply-1]["san"] for mark in "x+#="))


def from_fen_set(engine, data, file_hash):
    for line in data.splitlines():
        if not line.strip():
            continue
        item = json.loads(line)
        check(isinstance(item, dict) and isinstance(item.get("fen"), str) and isinstance(item.get("source_group"), str)
              and item["source_group"].strip(), "A generated position needs fen and source_group")
        # Reuse the importer so PGN and generated inputs use
        # exactly the same canonical position identity.
        tag = json.dumps(item["fen"], ensure_ascii=True)
        records = import_games(engine, f'[SetUp "1"]\n[FEN {tag}]\n\n*\n'.encode())
        check(records[-1]["accepted"] == 1, "Generated set contains an invalid FEN")
        accepted = records[0]
        fen = accepted["initial_fen"]
        group = "generated:" + item["source_group"]
        yield Position(fen, fen, (), (accepted["initial_key"],), group,
                       {"kind": "generated", "input_sha256": file_hash,
                        "source_group": item["source_group"]}, None)


def candidates(args):
    all_positions = []
    inputs = []
    rejected = 0
    for kind, paths in (("pgn", args.pgn), ("generated", args.positions)):
        for path in paths:
            data = Path(path).read_bytes()
            source_id = digest(data)
            inputs.append({"kind": kind, "sha256": source_id})
            if kind == "generated":
                all_positions.extend(from_fen_set(args.engine, data, source_id))
            else:
                records = import_games(args.engine, data)
                rejected += records[-1]["rejected"]
                for game in records[:-1]:
                    if game["type"] == "game":
                        all_positions.extend(from_game(game, source_id))

    split_sets = defaultdict(set)
    for position in all_positions:
        split_sets[position.key].add(split_for(position.group, args.seed))
    groups = {split: [] for split in SPLITS}
    unique = set()
    overlap = 0
    duplicates = 0
    for position in sorted(all_positions, key=lambda record: (record.context, record.group, encode(record.source))):
        split = split_for(position.group, args.seed)
        # Drop overlap for all splits rather than moving
        # positions from one source game's split to another.
        if len(split_sets[position.key]) > 1:
            overlap += 1
        elif position.context in unique:
            duplicates += 1
        else:
            unique.add(position.context)
            groups[split].append(position)

    selected = []
    if args.phase_balance:
        buckets = defaultdict(list)
        for split, positions in groups.items():
            for position in positions:
                buckets[split, phase(position.fen), args.tactical_balance and position.tactical].append(position)
        pending = {}
        for split in SPLITS:
            phases = ("opening", "middlegame", "endgame")
            choices = [buckets[split, name, tactical] for name in phases for tactical in (False, True)]
            pending[split] = deque(group[index] for index in range(max(map(len, choices)))
                                   for group in choices if index < len(group))
        # Keep the 80/10/10 group split under a corpus cap,
        # while drawing from each available phase in each split.
        while any(pending.values()):
            for split in ("train",) * 8 + ("validation", "test"):
                if pending[split]:
                    selected.append((split, pending[split].popleft()))
                    if args.sample_limit and len(selected) >= args.sample_limit:
                        break
            if args.sample_limit and len(selected) >= args.sample_limit:
                break
    else:
        # The existing smoke corpus prioritises all available splits.
        for index in range(max((len(items) for items in groups.values()), default=0)):
            for split, items in groups.items():
                if index < len(items):
                    selected.append((split, items[index]))
            if args.sample_limit and len(selected) >= args.sample_limit:
                selected = selected[:args.sample_limit]
                break
    check(selected, "No usable positions after import and split filtering")
    stats = {"input_positions": len(all_positions), "rejected_games": rejected,
             "cross_split_positions_removed": overlap, "duplicates_removed": duplicates}
    return selected, sorted(inputs, key=encode), stats


def phase(fen):
    weights = {"q": 4, "r": 2, "b": 1, "n": 1}
    material = sum(weights.get(piece, 0) for piece in fen.split()[0].lower())
    return "opening" if material >= 18 else "middlegame" if material >= 7 else "endgame"


def labelled(engine, teacher, split, position, depth):
    lines = invoke(engine, "moves", position.fen).decode().splitlines()
    check(lines and lines[0] == position.fen, "KCI returned a different canonical FEN")
    legal = lines[1:]
    if not legal:
        return None
    best, variations = teacher.label(position.initial, position.moves, legal, depth)
    for variation in variations:
        # A zero-node analysis reuses checked replay without
        # asking KCI to replace the teacher's evaluation.
        invoke(engine, "analyse", "--fen", position.initial, "--nodes", "0",
               "--moves", *position.moves, *variation["pv"])
    return {"schema_version": SCHEMA, "id": position.context, "split": split,
            "fen": position.fen, "position_key": position.key,
            "initial_fen": position.initial, "history_moves": list(position.moves),
            "source_group": position.group, "source": position.source,
            "side_to_move": position.fen.split()[1], "game_phase": phase(position.fen),
            "game_outcome": position.outcome, "legal_moves": legal,
            "teacher_best_move": best, "candidates": variations}


def validate(directory, engine=None):
    manifest = json.loads((directory / "manifest.json").read_bytes())
    check(manifest["schema_version"] == SCHEMA, "Unsupported dataset schema")
    groups = {}
    positions = {}
    ids = set()
    for split in SPLITS:
        info = manifest["splits"][split]
        data = (directory / (split + ".jsonl")).read_bytes()
        check(digest(data) == info["sha256"], "Shard checksum mismatch")
        lines = data.splitlines()
        check(len(lines) == info["records"], "Shard count mismatch")
        previous = ""
        for line in lines:
            row = json.loads(line)
            check(row["schema_version"] == SCHEMA and row["split"] == split, "Wrong row schema or split")
            check(row["id"] > previous and row["id"] not in ids, "Unsorted or duplicate record")
            previous = row["id"]
            ids.add(previous)
            check(groups.setdefault(row["source_group"], split) == split, "Source group leaked across splits")
            check(positions.setdefault(row["position_key"], split) == split, "Position leaked across splits")
            check(split_for(row["source_group"], manifest["split_seed"]) == split, "Incorrect group split")
            legal = row["legal_moves"]
            alternatives = row["candidates"]
            check(len(alternatives) == min(MULTIPV, len(legal)) and alternatives, "Incomplete candidate set")
            check(row["teacher_best_move"] == alternatives[0]["move"], "Best move disagrees with ranked candidates")
            check(len({item["move"] for item in alternatives}) == len(alternatives), "Duplicate candidate")
            if engine:
                check(invoke(engine, "moves", row["fen"]).decode().splitlines() == [row["fen"], *legal],
                      "Legal moves differ from native replay")
            for item in alternatives:
                check(item["pv"] and item["pv"][0] == item["move"] and item["move"] in legal,
                      "Invalid legal move or principal variation")
                check(item["score"]["kind"] in ("centipawns", "mate_moves") and
                      item["score"]["perspective"] == "side_to_move" and
                      type(item["score"]["value"]) is int and item["depth"] >= 1 and item["nodes"] >= 1,
                      "Invalid teacher score or search metadata")
                if engine:
                    invoke(engine, "analyse", "--fen", row["initial_fen"], "--nodes", "0",
                           "--moves", *row["history_moves"], *item["pv"])
    check(ids, "Dataset has no labelled positions")
    return manifest


def label_chunk(engine, stockfish, version, depth, checkpoint, items):
    with Teacher(stockfish, expected=version) as teacher:
        for split, position in items:
            target = checkpoint / (position.context + ".json")
            row = labelled(engine, teacher, split, position, depth)
            atomic_write(target, encode(row))


def generate(args):
    check(args.version.strip() and 1 <= args.depth <= 30 and args.seed >= 0
          and args.sample_limit >= 0 and args.max_new_labels >= 0 and 1 <= args.workers <= 8,
          "Invalid dataset limits or seed")
    check(args.pgn or args.positions, "Supply at least one PGN or generated FEN set")
    teacher_path = which(args.stockfish)
    engine_path = which(args.engine)
    check(teacher_path and engine_path, "Both Stockfish and KCI must be executable")
    args.stockfish, args.engine = teacher_path, engine_path
    output = Path(args.output)
    staging = output.with_name(output.name + ".partial")
    staging.mkdir(parents=True, exist_ok=True)
    with (staging / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        selected, inputs, stats = candidates(args)
        package = Path(__file__).resolve().parent
        pipeline = digest(encode([binary_digest(package / name) for name in ("dataset.py", "teacher.py")]))
        settings = {"schema_version": SCHEMA, "dataset_version": args.version, "inputs": inputs,
                    "pipeline_sha256": pipeline,
                    "split_seed": args.seed, "sample_limit": args.sample_limit,
                    "phase_balance": args.phase_balance, "tactical_balance": args.tactical_balance,
                    "teacher": {"version": args.teacher_version, "binary_sha256": binary_digest(args.stockfish),
                                "threads": THREADS, "hash_mib": HASH_MIB, "multipv": MULTIPV, "depth": args.depth},
                    "kci_binary_sha256": binary_digest(args.engine)}
        frozen = staging / "settings.json"
        if frozen.exists():
            check(json.loads(frozen.read_bytes()) == settings, "Checkpoint configuration differs")
        else:
            atomic_write(frozen, encode(settings))
        if output.exists():
            current = validate(output)
            check(all(current.get(key) == value for key, value in settings.items()),
                  "Published dataset configuration differs")
            print(f"Dataset {args.version} is already published")
            return

        checkpoint = staging / "labels"
        checkpoint.mkdir(exist_ok=True)
        shards = {split: [] for split in SPLITS}
        todo = [(split, position) for split, position in selected
                if not (checkpoint / (position.context + ".json")).exists()]
        paused = bool(args.max_new_labels and len(todo) > args.max_new_labels)
        if paused:
            todo = todo[:args.max_new_labels]
        if todo:
            workers = min(args.workers, len(todo))
            with ThreadPoolExecutor(max_workers=workers) as pool:
                jobs = [pool.submit(label_chunk, args.engine, args.stockfish, args.teacher_version, args.depth,
                                    checkpoint, todo[index::workers])
                        for index in range(workers)]
                for job in jobs:
                    job.result()
        if paused:
            print(f"Checkpointed {len(todo)} new positions")
            return
        terminals = 0
        for split, position in selected:
            row = json.loads((checkpoint / (position.context + ".json")).read_bytes())
            if row is None:
                terminals += 1
            else:
                shards[split].append(row)
        publish = staging / "publish"
        publish.mkdir(exist_ok=True)
        manifest = settings | {"counts": stats | {"terminal_positions_skipped": terminals}, "splits": {}}
        for split in SPLITS:
            rows = sorted(shards[split], key=lambda row: row["id"])
            data = b"".join(map(encode, rows))
            atomic_write(publish / (split + ".jsonl"), data)
            manifest["splits"][split] = {"records": len(rows), "sha256": digest(data)}
        atomic_write(publish / "manifest.json", encode(manifest))
        validate(publish, args.engine)
        publish.rename(output)
        sync_directory(output.parent)
        print(f"Published {args.version} with {sum(map(len, shards.values()))} labelled positions")


def fixtures(path, seed, count):
    # Distinct, legal king-and-pawn positions with the kings
    # far apart and pawns clear of both promotion ranks.
    generator = random.Random(seed)
    options = [(white, black) for white in range(8, 48)
               for black in range(16, 56) if white != black]
    check(1 <= count <= len(options), "Invalid fixture count")
    data = []
    for index, (white, black) in enumerate(generator.sample(options, count)):
        squares = {4: "K", 63: "k", white: "P", black: "p"}
        ranks = []
        for rank in range(7, -1, -1):
            fields = ""
            empty = 0
            for file in range(8):
                piece = squares.get(rank * 8 + file)
                if piece:
                    fields += (str(empty) if empty else "") + piece
                    empty = 0
                else:
                    empty += 1
            ranks.append(fields + (str(empty) if empty else ""))
        data.append({"source_group": f"fixture-{seed}-{index}",
                     "fen": "/".join(ranks) + " w - - 0 1"})
    path.parent.mkdir(parents=True, exist_ok=True)
    atomic_write(path, b"".join(map(encode, data)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    build = modes.add_parser("generate")
    build.add_argument("--engine", default="./build/kci")
    build.add_argument("--stockfish", required=True)
    build.add_argument("--pgn", action="append", default=[])
    build.add_argument("--positions", action="append", default=[])
    build.add_argument("--version", required=True)
    build.add_argument("--output", required=True)
    build.add_argument("--depth", type=int, default=6)
    build.add_argument("--seed", type=int, default=42)
    build.add_argument("--sample-limit", type=int, default=0)
    build.add_argument("--max-new-labels", type=int, default=0)
    build.add_argument("--workers", type=int, default=1)
    build.add_argument("--phase-balance", action="store_true")
    build.add_argument("--tactical-balance", action="store_true")
    build.add_argument("--teacher-version", default=VERSION)
    verify = modes.add_parser("validate")
    verify.add_argument("--dataset", type=Path, required=True)
    verify.add_argument("--engine", default="./build/kci")
    fixture = modes.add_parser("fixtures")
    fixture.add_argument("--output", type=Path, required=True)
    fixture.add_argument("--seed", type=int, default=42)
    fixture.add_argument("--count", type=int, default=48)
    args = parser.parse_args()
    if args.mode == "generate":
        generate(args)
    elif args.mode == "validate":
        manifest = validate(args.dataset, args.engine)
        print(f"Verified dataset {manifest['dataset_version']}")
    else:
        fixtures(args.output, args.seed, args.count)


if __name__ == "__main__":
    main()
