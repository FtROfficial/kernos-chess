"""Verify real teacher labels, deterministic files and checkpoint recovery."""

import json
from pathlib import Path
from subprocess import CalledProcessError, run
import sys
from tempfile import TemporaryDirectory


PGN = """[Event "Source A"]
1.e4 e5 2.Nf3 Nc6 *

[Event "Source A duplicate"]
1.e4 e5 2.Nf3 Nc6 *

[Event "Damaged"]
1.e5 *

[Event "Source B"]
1.d4 d5 2.c4 e6 *

[Event "Cross-split source"]
1.f3 *
"""


def cli(*arguments):
    return run([sys.executable, "-B", "training/dataset.py", *map(str, arguments)],
               check=True, capture_output=True, text=True, timeout=120)


def run_test(stockfish):
    with TemporaryDirectory() as name:
        root = Path(name)
        pgn = root / "fixture.pgn"
        positions = root / "positions.jsonl"
        again = root / "same-positions.jsonl"
        pgn.write_text(PGN)
        cli("fixtures", "--output", positions)
        cli("fixtures", "--output", again)
        assert positions.read_bytes() == again.read_bytes()
        common = ("generate", "--stockfish", stockfish,
                  "--pgn", pgn, "--positions", positions, "--version", "teacher-test",
                  "--depth", "3", "--sample-limit", "15")
        resumed, fresh = root / "resumed", root / "fresh"
        paused = cli(*common, "--output", resumed, "--max-new-labels", "3")
        assert "Checkpointed 3" in paused.stdout
        assert not resumed.exists()
        labelled = resumed.with_suffix(".partial") / "labels"
        assert len(list(labelled.glob("*.json"))) == 3
        try:
            cli(*common, "--output", resumed, "--seed", "7")
        except CalledProcessError as error:
            assert "Checkpoint configuration differs" in error.stderr, error.stderr
        else:
            raise AssertionError("Changed settings were accepted on resume")

        for target in (resumed, fresh):
            print(cli(*common, "--output", target).stdout.strip())
            print(cli("validate", "--dataset", target).stdout.strip())
        for part in ("manifest.json", "train.jsonl", "validation.jsonl", "test.jsonl"):
            assert (resumed / part).read_bytes() == (fresh / part).read_bytes(), part
        manifest = json.loads((fresh / "manifest.json").read_bytes())
        assert manifest["counts"]["rejected_games"] == 1
        assert manifest["counts"]["duplicates_removed"] > 0
        assert manifest["counts"]["cross_split_positions_removed"] > 0
        assert all(section["records"] > 0 for section in manifest["splits"].values()), manifest
        rows = [json.loads(line) for part in fresh.glob("*.jsonl")
                for line in part.read_bytes().splitlines()]
        assert any(len(row["candidates"]) == 3 for row in rows)
        assert len({row["id"] for row in rows}) == len(rows)
        print(json.dumps({"split_counts": {key: item["records"]
                                          for key, item in manifest["splits"].items()},
                          "filters": manifest["counts"]}, sort_keys=True))
        with (fresh / "train.jsonl").open("ab") as shard:
            shard.write(b"{}\n")
        try:
            cli("validate", "--dataset", fresh)
        except CalledProcessError as error:
            assert "Shard checksum mismatch" in error.stderr, error.stderr
        else:
            raise AssertionError("Tampered data passed validation")


if __name__ == "__main__":
    run_test(sys.argv[1])
    print("PASS real Stockfish MultiPV, split isolation, reproducibility and resume")
